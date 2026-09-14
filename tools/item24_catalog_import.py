#!/usr/bin/env python3
"""Build Carbon's local item catalog from user-supplied official exports.

This tool is intentionally offline.  It inventories ZIP central directories and
local CAD files; it never logs in to item, calls a protected endpoint, or
extracts an archive.  The generated SQLite database is resumable and keeps raw
filename/article ambiguity so downstream code never invents an orderable SKU.
"""

from __future__ import annotations

import argparse
import binascii
import collections
import dataclasses
import datetime as dt
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import sqlite3
import sys
import tempfile
import unicodedata
from urllib.parse import quote
import zipfile


SCHEMA_VERSION = 2
IMPORTER_VERSION = 2
MANIFEST_SCHEMA = "carbon.item24-catalog-manifest/v1"
DEFINITION_SCHEMA = "carbon.item24-definition/v1"
SUPPLIER = "item24"

CAD_EXTENSIONS = {".par", ".asm", ".stp", ".step", ".dft"}
METADATA_EXTENSIONS = {
    ".bak", ".mtl", ".pdf", ".xlsx", ".xls", ".jpg", ".jpeg", ".png", ".db",
}
INPUT_EXTENSIONS = CAD_EXTENSIONS | METADATA_EXTENSIONS | {".zip"}

ARTICLE_RE = re.compile(r"(?<!\d)(\d{7,8})(?!\d)")
THREAD_RE = re.compile(r"(?<![A-Z0-9])M\s*(\d+(?:[.,]\d+)?)(?:\s*[xX×]\s*(\d+(?:[.,]\d+)?))?", re.I)
DIMENSION_RE = re.compile(r"(?<!\d)(\d+(?:[.,]\d+)?)\s*(?:mm\s*)?[xX×]\s*(\d+(?:[.,]\d+)?)(?!\d)", re.I)
RELEASE_RE = re.compile(r"item_product_update_(\d{4}_\d{2})", re.I)

IMPORTABILITY_READY = "ready"
IMPORTABILITY_CONVERSION = "conversion_required"
IMPORTABILITY_METADATA = "metadata_only"
IMPORTABILITY_UNSUPPORTED = "unsupported"


SCHEMA_SQL = r"""
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS catalog_meta (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS sources (
    source_id TEXT PRIMARY KEY,
    source_kind TEXT NOT NULL,
    local_path TEXT NOT NULL,
    relative_path TEXT NOT NULL,
    source_sha256 TEXT,
    fingerprint TEXT NOT NULL,
    size_bytes INTEGER NOT NULL,
    mtime_ns INTEGER NOT NULL,
    release TEXT,
    locale TEXT,
    scan_version INTEGER NOT NULL DEFAULT 0,
    member_hashes INTEGER NOT NULL DEFAULT 0,
    state TEXT NOT NULL,
    available INTEGER NOT NULL DEFAULT 1,
    scanned_utc TEXT NOT NULL,
    error TEXT
);

CREATE TABLE IF NOT EXISTS source_locations (
    local_path TEXT PRIMARY KEY,
    source_id TEXT NOT NULL REFERENCES sources(source_id) ON DELETE CASCADE,
    relative_path TEXT NOT NULL,
    size_bytes INTEGER NOT NULL,
    mtime_ns INTEGER NOT NULL,
    available INTEGER NOT NULL DEFAULT 1,
    last_seen_utc TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS definitions (
    definition_id TEXT PRIMARY KEY,
    supplier TEXT NOT NULL,
    part_number TEXT,
    name TEXT NOT NULL,
    kind TEXT NOT NULL,
    category TEXT NOT NULL,
    category_path_json TEXT NOT NULL,
    tags_json TEXT NOT NULL,
    searchable_text TEXT NOT NULL,
    identity_state TEXT NOT NULL,
    ambiguous INTEGER NOT NULL,
    purchasable INTEGER NOT NULL,
    catalog_revision TEXT,
    preferred_asset_id TEXT,
    parameters_json TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS assets (
    asset_id TEXT PRIMARY KEY,
    definition_id TEXT NOT NULL REFERENCES definitions(definition_id) ON DELETE CASCADE,
    source_id TEXT NOT NULL REFERENCES sources(source_id) ON DELETE CASCADE,
    uri TEXT NOT NULL,
    format TEXT NOT NULL,
    archive TEXT,
    member TEXT,
    path TEXT,
    sha256 TEXT,
    source_sha256 TEXT,
    importability TEXT NOT NULL,
    exact_cad INTEGER NOT NULL,
    asset_kind TEXT NOT NULL,
    is_assembly INTEGER NOT NULL,
    size_bytes INTEGER,
    compressed_bytes INTEGER,
    crc32 TEXT,
    modified_utc TEXT,
    library TEXT,
    locale TEXT,
    release TEXT,
    display_name TEXT NOT NULL,
    normalized_name TEXT NOT NULL,
    category TEXT NOT NULL,
    identity_state TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS article_candidates (
    asset_id TEXT NOT NULL REFERENCES assets(asset_id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL,
    article_no TEXT NOT NULL,
    char_offset INTEGER NOT NULL,
    PRIMARY KEY (asset_id, ordinal)
);

CREATE TABLE IF NOT EXISTS package_artifacts (
    artifact_id TEXT PRIMARY KEY,
    source_id TEXT NOT NULL REFERENCES sources(source_id) ON DELETE CASCADE,
    archive TEXT,
    member TEXT,
    path TEXT,
    artifact_kind TEXT NOT NULL,
    format TEXT NOT NULL,
    size_bytes INTEGER,
    compressed_bytes INTEGER,
    crc32 TEXT,
    modified_utc TEXT,
    sha256 TEXT,
    importability TEXT NOT NULL,
    note TEXT
);

CREATE TABLE IF NOT EXISTS catalog_search (
    definition_id TEXT PRIMARY KEY,
    supplier TEXT NOT NULL,
    part_number TEXT,
    name TEXT NOT NULL,
    category TEXT NOT NULL,
    searchable_text TEXT NOT NULL,
    asset_count INTEGER NOT NULL,
    importable_asset_count INTEGER NOT NULL,
    ambiguous INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_catalog_search_part ON catalog_search(part_number);
CREATE INDEX IF NOT EXISTS idx_catalog_search_category ON catalog_search(category);
CREATE INDEX IF NOT EXISTS idx_catalog_search_name ON catalog_search(name);
CREATE INDEX IF NOT EXISTS idx_assets_definition ON assets(definition_id);
CREATE INDEX IF NOT EXISTS idx_assets_source ON assets(source_id);
CREATE INDEX IF NOT EXISTS idx_assets_format ON assets(format);
CREATE INDEX IF NOT EXISTS idx_candidates_article ON article_candidates(article_no);
CREATE INDEX IF NOT EXISTS idx_artifacts_source ON package_artifacts(source_id);

DROP VIEW IF EXISTS asset_search;
CREATE VIEW asset_search AS
SELECT a.asset_id,
       a.definition_id,
       a.format,
       a.archive,
       a.member,
       a.path,
       a.sha256,
       a.uri,
       s.local_path AS source_local_path,
       CASE WHEN a.importability = 'ready' THEN 1 ELSE 0 END AS importable,
       a.exact_cad
FROM assets a JOIN sources s ON s.source_id = a.source_id;
"""


@dataclasses.dataclass(frozen=True)
class CandidatePath:
    path: Path
    relative_path: str


@dataclasses.dataclass
class RawAsset:
    source_id: str
    source_sha256: str | None
    archive: str | None
    member: str | None
    path: str | None
    format: str
    asset_kind: str
    importability: str
    exact_cad: bool
    is_assembly: bool
    size_bytes: int
    compressed_bytes: int | None
    crc32: str | None
    modified_utc: str | None
    sha256: str | None
    library: str
    locale: str | None
    release: str | None
    display_name: str
    normalized_name: str
    category: str
    article_candidates: list[tuple[str, int]]
    identity_state: str
    asset_id: str
    uri: str


@dataclasses.dataclass
class RawArtifact:
    source_id: str
    archive: str | None
    member: str | None
    path: str | None
    artifact_kind: str
    format: str
    size_bytes: int
    compressed_bytes: int | None
    crc32: str | None
    modified_utc: str | None
    sha256: str | None
    importability: str
    note: str | None = None


@dataclasses.dataclass
class ScanResult:
    discovered_sources: int = 0
    covered_sources: int = 0
    scanned_sources: int = 0
    skipped_sources: int = 0
    failed_sources: int = 0
    raw_assets: int = 0
    artifacts: int = 0


def utc_now() -> str:
    return dt.datetime.now(dt.UTC).replace(microsecond=0).isoformat().replace("+00:00", "Z")


def sha256_file(path: Path, chunk_bytes: int = 8 * 1024 * 1024) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while block := handle.read(chunk_bytes):
            digest.update(block)
    return digest.hexdigest()


def sha256_stream(handle, chunk_bytes: int = 1024 * 1024) -> str:
    digest = hashlib.sha256()
    while block := handle.read(chunk_bytes):
        digest.update(block)
    return digest.hexdigest()


def stable_digest(*parts: object) -> str:
    digest = hashlib.sha256()
    for part in parts:
        digest.update(str(part).encode("utf-8", errors="surrogateescape"))
        digest.update(b"\0")
    return digest.hexdigest()


def ascii_fold(value: str) -> str:
    normalized = unicodedata.normalize("NFKD", value)
    return "".join(ch for ch in normalized if not unicodedata.combining(ch))


def normalized_name(filename: str) -> str:
    stem = Path(filename).stem.replace("_", " ")
    return re.sub(r"\s+", " ", stem).strip(" -")


def article_candidates(name: str) -> list[tuple[str, int]]:
    """Return every distinct 7/8 digit filename candidate in source order."""
    seen: set[str] = set()
    result: list[tuple[str, int]] = []
    for match in ARTICLE_RE.finditer(Path(name).stem):
        value = match.group(1)
        if value not in seen:
            seen.add(value)
            result.append((value, match.start(1)))
    return result


def identity_state(candidates: list[tuple[str, int]]) -> str:
    if len(candidates) == 1:
        return "unique_filename_candidate"
    if candidates:
        return "ambiguous_filename_candidates"
    return "missing_article_identity"


def classify_category(name: str, is_assembly: bool = False, library: str = "") -> str:
    text = f" {ascii_fold(name).lower()} "
    if " clamp profile " in text:
        return "profiles"
    rules = (
        ("lighting", ("signalleuchte", "signal light", "stack light", " lamp ", " leuchte", " led ", "rgb")),
        ("electrical", ("pushbutton", "selector switch", "io-link", "sensor", "socket", "terminal", "m12 connector")),
        ("fasteners", ("schraube", "screw", "bolt", "nutenstein", "t-slot nut", "washer", "scheibe", "ferrule", "zylinderstift")),
        ("connectors", ("bracket", "winkel", "fastening", "verbinder", "coupler", "holder", "halter", "clamp", "scharnier", "hinge")),
        ("profiles", ("profil", "profile", "extrusion")),
        ("panels", ("acrylic", "glass", "panel", "sheet", "mesh", "platte", "blech", "tafel")),
        ("motion", ("telescopic rail", "linear rail", "castor", "rolle", "roller", "bearing", "lager", "slide", "schiene")),
        ("cables_rods", ("cable", "wire", "seil", "draht", "round bar", "rod", "stange")),
    )
    for category, words in rules:
        if any(word in text for word in words):
            return category
    if is_assembly or library == "sample_solution":
        return "solutions"
    return "other"


def extract_parameters(name: str) -> dict[str, object]:
    parameters: dict[str, object] = {"source": "filename_heuristic"}
    if thread := THREAD_RE.search(name):
        major = float(thread.group(1).replace(",", "."))
        parameters["thread"] = f"M{thread.group(1).replace(',', '.')}"
        parameters["thread_major_mm"] = major
        if thread.group(2):
            parameters["length_mm"] = float(thread.group(2).replace(",", "."))
    if dims := DIMENSION_RE.search(name):
        parameters["dimensions_mm"] = [
            float(dims.group(1).replace(",", ".")),
            float(dims.group(2).replace(",", ".")),
        ]
    if len(parameters) == 1:
        return {}
    return parameters


def archive_role(path: Path) -> tuple[str, str, str | None]:
    lower = path.name.lower()
    if "data_master_files" in lower:
        return "solid_edge_master_archive", "master", None
    if "data_work_files" in lower:
        locale_match = re.search(r"data_work_files_([a-z]{2})", lower)
        return "solid_edge_work_archive", "work", locale_match.group(1) if locale_match else None
    if "data_sql_bak" in lower:
        return "partmanager_database_archive", "database", None
    if "data_excel_wizards" in lower:
        locale_match = re.search(r"data_excel_wizards_([a-z]{2})", lower)
        return "wizard_archive", "wizard", locale_match.group(1) if locale_match else None
    if lower.startswith("item_product_update_"):
        return "item_release_bundle", "release_bundle", None
    if "dok_awb" in lower or lower.startswith("kl"):
        return "item_step_download", "sample_solution", None
    return "user_supplied_archive", "download", None


def release_from(*values: str | None) -> str | None:
    for value in values:
        if value and (match := RELEASE_RE.search(value)):
            return match.group(1)
    return None


def format_info(extension: str) -> tuple[str, str, str, bool, bool]:
    ext = extension.lower()
    if ext == ".par":
        return "solid-edge-part", "solid_edge_part", IMPORTABILITY_CONVERSION, True, False
    if ext == ".asm":
        return "solid-edge-assembly", "solid_edge_assembly", IMPORTABILITY_CONVERSION, True, True
    if ext in {".stp", ".step"}:
        return "step", "step_model", IMPORTABILITY_READY, True, False
    if ext == ".dft":
        return "solid-edge-drawing", "solid_edge_drawing", IMPORTABILITY_METADATA, False, False
    return ext.removeprefix(".") or "unknown", "unsupported", IMPORTABILITY_UNSUPPORTED, False, False


def safe_zip_member(name: str) -> bool:
    path = PurePosixPath(name.replace("\\", "/"))
    return not path.is_absolute() and ".." not in path.parts


def zip_modified(info: zipfile.ZipInfo) -> str | None:
    try:
        value = dt.datetime(*info.date_time, tzinfo=dt.UTC)
    except (ValueError, TypeError):
        return None
    return value.isoformat().replace("+00:00", "Z")


def discover_sources(roots: list[Path]) -> list[CandidatePath]:
    discovered: dict[Path, CandidatePath] = {}
    for original in roots:
        root = original.expanduser().resolve()
        if root.is_file():
            if root.suffix.lower() in INPUT_EXTENSIONS:
                discovered[root] = CandidatePath(root, root.name)
            continue
        if not root.is_dir():
            raise FileNotFoundError(f"source does not exist: {original}")
        for path in root.rglob("*"):
            if not path.is_file() or path.is_symlink() or path.suffix.lower() not in INPUT_EXTENSIONS:
                continue
            resolved = path.resolve()
            discovered[resolved] = CandidatePath(resolved, path.relative_to(root).as_posix())
    return sorted(discovered.values(), key=lambda item: (item.relative_path.casefold(), str(item.path)))


def collapse_extracted_mirrors(
    candidates: list[CandidatePath],
) -> tuple[list[CandidatePath], int]:
    """Prefer a canonical nested archive over byte-size-matching extractions.

    Interrupted/manual extraction can leave thousands of duplicate .par/.asm
    files next to Data_Master_files.zip. Keep an extra file when it has no
    matching archive member or its size differs, so user conversions/edits are
    never hidden merely because they live near the official package.
    """
    by_path = {candidate.path: candidate for candidate in candidates}
    covered: set[Path] = set()
    for candidate in candidates:
        lower = candidate.path.name.lower()
        if not (
            lower.startswith("data_master_files")
            or lower.startswith("data_work_files_")
            or lower.startswith("data_sql_bak")
        ) or candidate.path.suffix.lower() != ".zip":
            continue
        try:
            with zipfile.ZipFile(candidate.path) as archive_handle:
                for info in archive_handle.infolist():
                    if info.is_dir() or not safe_zip_member(info.filename):
                        continue
                    parts = PurePosixPath(info.filename.replace("\\", "/")).parts
                    if len(parts) < 2:
                        continue
                    extracted = candidate.path.parent.joinpath(*parts).resolve()
                    local = by_path.get(extracted)
                    if local and local.path.stat().st_size == info.file_size:
                        covered.add(extracted)
        except (OSError, zipfile.BadZipFile):
            # The normal source scan owns diagnostics for an unreadable ZIP.
            continue
    selected = [candidate for candidate in candidates if candidate.path not in covered]
    return selected, len(covered)


def source_fingerprint(path: Path, source_sha256: str | None) -> str:
    stat = path.stat()
    if source_sha256:
        return f"sha256:{source_sha256}"
    return "stat-v1:" + stable_digest(path.name, stat.st_size, stat.st_mtime_ns)


def content_uri(source_id: str, source_sha256: str | None, member: str | None, asset_sha256: str | None) -> str:
    if asset_sha256:
        return f"item24://sha256/{asset_sha256}"
    scheme = "sha256" if source_sha256 else "fingerprint"
    identity = source_sha256 or source_id.removeprefix("src:")
    if member:
        return f"item24-archive://{scheme}/{identity}/{quote(member, safe='/')}"
    return f"item24-source://{scheme}/{identity}"


def build_asset(
    *,
    source_id: str,
    source_sha256: str | None,
    relative_path: str,
    archive: str | None,
    member: str | None,
    filename: str,
    extension: str,
    size_bytes: int,
    compressed_bytes: int | None,
    crc32: str | None,
    modified_utc: str | None,
    asset_sha256: str | None,
    library: str,
    locale: str | None,
    release: str | None,
) -> RawAsset:
    fmt, kind, importability, exact_cad, is_assembly = format_info(extension)
    display = normalized_name(filename)
    candidates = article_candidates(filename)
    state = identity_state(candidates)
    category = classify_category(display, is_assembly, library)
    location_key = member or relative_path
    asset_id = "asset:" + stable_digest(source_id, location_key, crc32 or "", size_bytes)[:32]
    uri = content_uri(source_id, source_sha256, member, asset_sha256)
    return RawAsset(
        source_id=source_id,
        source_sha256=source_sha256,
        archive=archive,
        member=member,
        path=relative_path,
        format=fmt,
        asset_kind=kind,
        importability=importability,
        exact_cad=exact_cad,
        is_assembly=is_assembly,
        size_bytes=size_bytes,
        compressed_bytes=compressed_bytes,
        crc32=crc32,
        modified_utc=modified_utc,
        sha256=asset_sha256,
        library=library,
        locale=locale,
        release=release,
        display_name=display,
        normalized_name=ascii_fold(display).lower(),
        category=category,
        article_candidates=candidates,
        identity_state=state,
        asset_id=asset_id,
        uri=uri,
    )


def scan_archive(
    candidate: CandidatePath,
    source_id: str,
    source_sha256: str | None,
    hash_members: bool,
    max_entries: int,
    max_member_bytes: int,
) -> tuple[list[RawAsset], list[RawArtifact], str, str, str | None, str | None]:
    source_kind, library, locale = archive_role(candidate.path)
    release = release_from(str(candidate.path), candidate.relative_path)
    assets: list[RawAsset] = []
    artifacts: list[RawArtifact] = []
    with zipfile.ZipFile(candidate.path) as archive_handle:
        infos = archive_handle.infolist()
        if len(infos) > max_entries:
            raise ValueError(f"archive has {len(infos)} entries; limit is {max_entries}")
        seen_members: set[str] = set()
        for info in infos:
            if info.is_dir():
                continue
            member = info.filename
            if member in seen_members:
                artifacts.append(RawArtifact(
                    source_id, candidate.path.name, member, candidate.relative_path,
                    "archive_warning", "duplicate-member", info.file_size, info.compress_size,
                    f"{info.CRC:08x}", zip_modified(info), None, IMPORTABILITY_UNSUPPORTED,
                    "duplicate ZIP member path; entry ignored",
                ))
                continue
            seen_members.add(member)
            if not safe_zip_member(member):
                artifacts.append(RawArtifact(
                    source_id, candidate.path.name, member, candidate.relative_path,
                    "archive_warning", "unsafe-member-path", info.file_size, info.compress_size,
                    f"{info.CRC:08x}", zip_modified(info), None, IMPORTABILITY_UNSUPPORTED,
                    "absolute or parent-relative ZIP member path; entry ignored",
                ))
                continue
            extension = Path(member).suffix.lower()
            encrypted = bool(info.flag_bits & 0x1)
            if extension in CAD_EXTENSIONS:
                member_sha256 = None
                if hash_members:
                    if encrypted:
                        raise ValueError(f"encrypted CAD member cannot be hashed: {member}")
                    if info.file_size > max_member_bytes:
                        raise ValueError(
                            f"CAD member {member!r} is {info.file_size} bytes; "
                            f"limit is {max_member_bytes}"
                        )
                    with archive_handle.open(info, "r") as member_handle:
                        member_sha256 = sha256_stream(member_handle)
                assets.append(build_asset(
                    source_id=source_id,
                    source_sha256=source_sha256,
                    relative_path=candidate.relative_path,
                    archive=candidate.path.name,
                    member=member,
                    filename=PurePosixPath(member).name,
                    extension=extension,
                    size_bytes=info.file_size,
                    compressed_bytes=info.compress_size,
                    crc32=f"{info.CRC:08x}",
                    modified_utc=zip_modified(info),
                    asset_sha256=member_sha256,
                    library=library,
                    locale=locale,
                    release=release,
                ))
            elif extension in METADATA_EXTENSIONS or extension == ".zip":
                kind = "nested_archive" if extension == ".zip" else "package_metadata"
                if extension in {".bak", ".mtl"}:
                    kind = "partmanager_database"
                artifacts.append(RawArtifact(
                    source_id=source_id,
                    archive=candidate.path.name,
                    member=member,
                    path=candidate.relative_path,
                    artifact_kind=kind,
                    format=extension.removeprefix("."),
                    size_bytes=info.file_size,
                    compressed_bytes=info.compress_size,
                    crc32=f"{info.CRC:08x}",
                    modified_utc=zip_modified(info),
                    sha256=None,
                    importability=IMPORTABILITY_METADATA,
                    note=(
                        "opaque Microsoft SQL Server/Solid Edge metadata; registered, not parsed"
                        if extension in {".bak", ".mtl"}
                        else None
                    ),
                ))
    return assets, artifacts, source_kind, library, locale, release


def scan_direct_file(
    candidate: CandidatePath,
    source_id: str,
    source_sha256: str | None,
) -> tuple[list[RawAsset], list[RawArtifact], str, str, str | None, str | None]:
    path = candidate.path
    extension = path.suffix.lower()
    release = release_from(str(path), candidate.relative_path)
    stat = path.stat()
    if extension in CAD_EXTENSIONS:
        library = "sample_solution" if extension in {".stp", ".step"} else "extracted"
        asset = build_asset(
            source_id=source_id,
            source_sha256=source_sha256,
            relative_path=candidate.relative_path,
            archive=None,
            member=None,
            filename=path.name,
            extension=extension,
            size_bytes=stat.st_size,
            compressed_bytes=None,
            crc32=None,
            modified_utc=dt.datetime.fromtimestamp(stat.st_mtime, dt.UTC).isoformat().replace("+00:00", "Z"),
            asset_sha256=source_sha256,
            library=library,
            locale=None,
            release=release,
        )
        return [asset], [], "direct_cad_file", library, None, release
    artifact = RawArtifact(
        source_id=source_id,
        archive=None,
        member=None,
        path=candidate.relative_path,
        artifact_kind="package_metadata",
        format=extension.removeprefix("."),
        size_bytes=stat.st_size,
        compressed_bytes=None,
        crc32=None,
        modified_utc=dt.datetime.fromtimestamp(stat.st_mtime, dt.UTC).isoformat().replace("+00:00", "Z"),
        sha256=source_sha256,
        importability=IMPORTABILITY_METADATA,
    )
    return [], [artifact], "direct_metadata_file", "metadata", None, release


def open_database(path: Path) -> sqlite3.Connection:
    path.parent.mkdir(parents=True, exist_ok=True)
    connection = sqlite3.connect(path)
    connection.row_factory = sqlite3.Row
    connection.execute("PRAGMA journal_mode = WAL")
    connection.execute("PRAGMA synchronous = NORMAL")
    connection.executescript(SCHEMA_SQL)
    source_columns = {
        row["name"] for row in connection.execute("PRAGMA table_info(sources)")
    }
    if "scan_version" not in source_columns:
        connection.execute(
            "ALTER TABLE sources ADD COLUMN scan_version INTEGER NOT NULL DEFAULT 0"
        )
    connection.execute(f"PRAGMA user_version = {SCHEMA_VERSION}")
    return connection


def refresh_location_availability(
    connection: sqlite3.Connection,
    scan_roots: list[Path],
    selected_paths: set[str],
) -> None:
    resolved_roots = [root.expanduser().resolve() for root in scan_roots]

    def in_scan_scope(path: Path) -> bool:
        for root in resolved_roots:
            if root.is_file() and path == root:
                return True
            if root.is_dir():
                try:
                    path.relative_to(root)
                    return True
                except ValueError:
                    pass
        return False

    rows = connection.execute("SELECT local_path, source_id FROM source_locations").fetchall()
    for row in rows:
        local_path = Path(row["local_path"]).resolve()
        available = local_path.is_file()
        if available and in_scan_scope(local_path) and str(local_path) not in selected_paths:
            available = False
        connection.execute(
            "UPDATE source_locations SET available = ? WHERE local_path = ?",
            (int(available), row["local_path"]),
        )
    connection.execute(
        """
        UPDATE sources
           SET available = CASE WHEN EXISTS (
                 SELECT 1 FROM source_locations l
                  WHERE l.source_id = sources.source_id AND l.available = 1
               ) THEN 1 ELSE 0 END
        """
    )
    # Pick an actually available resolver path when duplicate archive copies exist.
    connection.execute(
        """
        UPDATE sources
           SET local_path = COALESCE((
                 SELECT MIN(l.local_path) FROM source_locations l
                  WHERE l.source_id = sources.source_id AND l.available = 1
               ), local_path)
        """
    )
    # A missing, superseded, or canonically archived mirror must not leave stale
    # browse results. Restoring a selected file causes a clean rescan next time.
    connection.execute("DELETE FROM sources WHERE available = 0")


def source_can_resume(
    connection: sqlite3.Connection,
    candidate: CandidatePath,
    hash_sources: bool,
    hash_members: bool,
) -> str | None:
    stat = candidate.path.stat()
    row = connection.execute(
        """
        SELECT l.source_id, s.state, s.member_hashes, s.source_sha256, s.scan_version
          FROM source_locations l JOIN sources s ON s.source_id = l.source_id
         WHERE l.local_path = ? AND l.size_bytes = ? AND l.mtime_ns = ?
        """,
        (str(candidate.path), stat.st_size, stat.st_mtime_ns),
    ).fetchone()
    if not row or row["state"] != "complete":
        return None
    if row["scan_version"] != IMPORTER_VERSION:
        return None
    if hash_sources and not row["source_sha256"]:
        return None
    if hash_members and not row["member_hashes"]:
        return None
    return str(row["source_id"])


def insert_scan(
    connection: sqlite3.Connection,
    candidate: CandidatePath,
    source_id: str,
    source_sha256: str | None,
    fingerprint: str,
    assets: list[RawAsset],
    artifacts: list[RawArtifact],
    source_kind: str,
    locale: str | None,
    release: str | None,
    hash_members: bool,
    scanned_utc: str,
) -> None:
    stat = candidate.path.stat()
    # Definitions are rebuilt after all sources; use temporary unresolved IDs
    # here so the FK remains valid during the source transaction.
    connection.execute("DELETE FROM assets WHERE source_id = ?", (source_id,))
    connection.execute("DELETE FROM package_artifacts WHERE source_id = ?", (source_id,))
    connection.execute(
        """
        INSERT INTO sources(source_id, source_kind, local_path, relative_path,
                            source_sha256, fingerprint, size_bytes, mtime_ns,
                            release, locale, scan_version, member_hashes, state, available,
                            scanned_utc, error)
        VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,1,?,NULL)
        ON CONFLICT(source_id) DO UPDATE SET
          source_kind=excluded.source_kind,
          local_path=excluded.local_path,
          relative_path=excluded.relative_path,
          source_sha256=excluded.source_sha256,
          fingerprint=excluded.fingerprint,
          size_bytes=excluded.size_bytes,
          mtime_ns=excluded.mtime_ns,
          release=excluded.release,
          locale=excluded.locale,
          scan_version=excluded.scan_version,
          member_hashes=MAX(sources.member_hashes, excluded.member_hashes),
          state='complete', available=1, scanned_utc=excluded.scanned_utc, error=NULL
        """,
        (
            source_id, source_kind, str(candidate.path), candidate.relative_path,
            source_sha256, fingerprint, stat.st_size, stat.st_mtime_ns,
            release, locale, IMPORTER_VERSION, int(hash_members), "complete", scanned_utc,
        ),
    )
    connection.execute(
        """
        INSERT INTO source_locations(local_path, source_id, relative_path,
                                     size_bytes, mtime_ns, available, last_seen_utc)
        VALUES(?,?,?,?,?,1,?)
        ON CONFLICT(local_path) DO UPDATE SET
          source_id=excluded.source_id, relative_path=excluded.relative_path,
          size_bytes=excluded.size_bytes, mtime_ns=excluded.mtime_ns,
          available=1, last_seen_utc=excluded.last_seen_utc
        """,
        (str(candidate.path), source_id, candidate.relative_path, stat.st_size, stat.st_mtime_ns, scanned_utc),
    )
    # Staging definitions are deterministically replaced in rebuild_definitions.
    for asset in assets:
        staging_definition = "item24:staging:" + asset.asset_id.removeprefix("asset:")
        connection.execute(
            """
            INSERT OR IGNORE INTO definitions(
              definition_id,supplier,part_number,name,kind,category,category_path_json,
              tags_json,searchable_text,identity_state,ambiguous,purchasable,
              catalog_revision,preferred_asset_id,parameters_json)
            VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
            """,
            (
                staging_definition, SUPPLIER, None, asset.display_name, asset.asset_kind,
                asset.category, json.dumps([SUPPLIER, asset.category]), "[]",
                asset.normalized_name, asset.identity_state, 1, 0,
                asset.release, asset.asset_id, "{}",
            ),
        )
        connection.execute(
            """
            INSERT INTO assets(
              asset_id,definition_id,source_id,uri,format,archive,member,path,sha256,
              source_sha256,importability,exact_cad,asset_kind,is_assembly,size_bytes,
              compressed_bytes,crc32,modified_utc,library,locale,release,display_name,
              normalized_name,category,identity_state)
            VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
            """,
            (
                asset.asset_id, staging_definition, asset.source_id, asset.uri, asset.format,
                asset.archive, asset.member, asset.path, asset.sha256, asset.source_sha256,
                asset.importability, int(asset.exact_cad), asset.asset_kind,
                int(asset.is_assembly), asset.size_bytes, asset.compressed_bytes,
                asset.crc32, asset.modified_utc, asset.library, asset.locale, asset.release,
                asset.display_name, asset.normalized_name, asset.category, asset.identity_state,
            ),
        )
        connection.executemany(
            "INSERT INTO article_candidates(asset_id,ordinal,article_no,char_offset) VALUES(?,?,?,?)",
            [
                (asset.asset_id, ordinal, article_no, offset)
                for ordinal, (article_no, offset) in enumerate(asset.article_candidates)
            ],
        )
    for artifact in artifacts:
        artifact_id = "artifact:" + stable_digest(
            artifact.source_id, artifact.member or artifact.path or "", artifact.format,
            artifact.crc32 or "", artifact.size_bytes,
        )[:32]
        connection.execute(
            """
            INSERT INTO package_artifacts(
              artifact_id,source_id,archive,member,path,artifact_kind,format,size_bytes,
              compressed_bytes,crc32,modified_utc,sha256,importability,note)
            VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)
            """,
            (
                artifact_id, artifact.source_id, artifact.archive, artifact.member,
                artifact.path, artifact.artifact_kind, artifact.format, artifact.size_bytes,
                artifact.compressed_bytes, artifact.crc32, artifact.modified_utc,
                artifact.sha256, artifact.importability, artifact.note,
            ),
        )


def clean_definition_name(name: str, part_number: str | None) -> str:
    result = name
    if part_number:
        result = re.sub(rf"(?<!\d){re.escape(part_number)}(?!\d)", " ", result)
    result = re.sub(r"\s+", " ", result.replace("_", " ")).strip(" -")
    return result or name


def preferred_asset_score(row: sqlite3.Row) -> tuple[int, int, int, int, str]:
    return (
        0 if row["importability"] == IMPORTABILITY_READY else 1,
        0 if row["locale"] == "en" else 1,
        {"sample_solution": 0, "work": 1, "master": 2}.get(row["library"], 3),
        len(row["display_name"]),
        row["asset_id"],
    )


def rebuild_definitions(connection: sqlite3.Connection) -> None:
    rows = connection.execute(
        """
        SELECT a.*, GROUP_CONCAT(c.article_no, '|') AS candidate_list,
               COUNT(c.article_no) AS candidate_count
          FROM assets a
          JOIN sources s ON s.source_id = a.source_id AND s.available = 1
          LEFT JOIN article_candidates c ON c.asset_id = a.asset_id
         GROUP BY a.asset_id
         ORDER BY a.asset_id
        """
    ).fetchall()
    groups: dict[str, list[sqlite3.Row]] = collections.defaultdict(list)
    definition_for_asset: dict[str, str] = {}
    for row in rows:
        candidates = row["candidate_list"].split("|") if row["candidate_list"] else []
        if len(candidates) == 1:
            definition_id = f"item24:{candidates[0]}"
        else:
            definition_id = "item24:asset:" + stable_digest(row["asset_id"])[:24]
        groups[definition_id].append(row)
        definition_for_asset[row["asset_id"]] = definition_id

    connection.execute("DELETE FROM catalog_search")
    for definition_id in sorted(groups):
        group = groups[definition_id]
        preferred = min(group, key=preferred_asset_score)
        unique = definition_id.startswith("item24:") and not definition_id.startswith("item24:asset:")
        part_number = definition_id.split(":", 1)[1] if unique else None
        name = clean_definition_name(preferred["display_name"], part_number)
        categories = collections.Counter(row["category"] for row in group if row["category"] != "other")
        category = categories.most_common(1)[0][0] if categories else preferred["category"]
        identity = "unique_filename_candidate" if unique else preferred["identity_state"]
        ambiguous = int(not unique)
        tags = sorted({
            tag
            for row in group
            for tag in (row["library"], row["format"], "assembly" if row["is_assembly"] else "part")
            if tag
        })
        releases = sorted({row["release"] for row in group if row["release"]})
        revision = releases[-1] if releases else None
        parameters = extract_parameters(name)
        searchable = " ".join(filter(None, [
            ascii_fold(name).lower(), part_number or "", category, " ".join(tags),
            " ".join(row["normalized_name"] for row in group),
        ]))
        kind = "assembly" if any(row["is_assembly"] for row in group) else "component"
        connection.execute(
            """
            INSERT INTO definitions(
              definition_id,supplier,part_number,name,kind,category,category_path_json,
              tags_json,searchable_text,identity_state,ambiguous,purchasable,
              catalog_revision,preferred_asset_id,parameters_json)
            VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
            ON CONFLICT(definition_id) DO UPDATE SET
              supplier=excluded.supplier,
              part_number=excluded.part_number,
              name=excluded.name,
              kind=excluded.kind,
              category=excluded.category,
              category_path_json=excluded.category_path_json,
              tags_json=excluded.tags_json,
              searchable_text=excluded.searchable_text,
              identity_state=excluded.identity_state,
              ambiguous=excluded.ambiguous,
              purchasable=excluded.purchasable,
              catalog_revision=excluded.catalog_revision,
              preferred_asset_id=excluded.preferred_asset_id,
              parameters_json=excluded.parameters_json
            """,
            (
                definition_id, SUPPLIER, part_number, name, kind, category,
                json.dumps([SUPPLIER, category], separators=(",", ":")),
                json.dumps(tags, separators=(",", ":")), searchable, identity,
                ambiguous, 0, revision, preferred["asset_id"],
                json.dumps(parameters, sort_keys=True, separators=(",", ":")),
            ),
        )
        connection.executemany(
            "UPDATE assets SET definition_id = ? WHERE asset_id = ?",
            [(definition_id, row["asset_id"]) for row in group],
        )
        importable_count = sum(row["importability"] == IMPORTABILITY_READY for row in group)
        connection.execute(
            "INSERT INTO catalog_search VALUES(?,?,?,?,?,?,?,?,?)",
            (
                definition_id, SUPPLIER, part_number, name, category, searchable,
                len(group), importable_count, ambiguous,
            ),
        )
    # Remove abandoned staging/old definitions only after all assets point to
    # their final records. Deleting definitions first would cascade assets.
    connection.execute(
        "DELETE FROM definitions WHERE NOT EXISTS "
        "(SELECT 1 FROM assets WHERE assets.definition_id = definitions.definition_id)"
    )


def rebuild_fts(connection: sqlite3.Connection) -> bool:
    try:
        connection.execute("DROP TABLE IF EXISTS catalog_fts")
        connection.execute(
            "CREATE VIRTUAL TABLE catalog_fts USING fts5(definition_id UNINDEXED, searchable_text)"
        )
        connection.execute(
            "INSERT INTO catalog_fts(definition_id,searchable_text) "
            "SELECT definition_id,searchable_text FROM catalog_search"
        )
        return True
    except sqlite3.OperationalError:
        connection.execute("DROP TABLE IF EXISTS catalog_fts")
        return False


def asset_record(row: sqlite3.Row) -> dict[str, object]:
    return {
        "asset_id": row["asset_id"],
        "uri": row["uri"],
        "format": row["format"],
        "importability": row["importability"],
        "exact_cad": bool(row["exact_cad"]),
        "assembly": bool(row["is_assembly"]),
        "sha256": row["sha256"],
        "source": {
            "archive": row["archive"],
            "member": row["member"],
            "path": row["path"],
            "archive_sha256": row["source_sha256"],
            "release": row["release"],
            "library": row["library"],
            "locale": row["locale"],
            "crc32": row["crc32"],
            "size_bytes": row["size_bytes"],
        },
    }


def definition_record(connection: sqlite3.Connection, definition: sqlite3.Row) -> dict[str, object]:
    assets = connection.execute(
        "SELECT * FROM assets WHERE definition_id = ? ORDER BY asset_id",
        (definition["definition_id"],),
    ).fetchall()
    candidates = sorted({
        row["article_no"]
        for row in connection.execute(
            """
            SELECT c.article_no FROM article_candidates c
            JOIN assets a ON a.asset_id = c.asset_id
            WHERE a.definition_id = ?
            """,
            (definition["definition_id"],),
        )
    })
    preferred = next((row for row in assets if row["asset_id"] == definition["preferred_asset_id"]), assets[0])
    part_number = definition["part_number"]
    revision = definition["catalog_revision"]
    return {
        "schema": DEFINITION_SCHEMA,
        "definition_id": definition["definition_id"],
        "key": definition["definition_id"],
        "name": definition["name"],
        "kind": definition["kind"],
        "category": definition["category"],
        "category_path": json.loads(definition["category_path_json"]),
        "tags": json.loads(definition["tags_json"]),
        "supplier": SUPPLIER,
        "part_number": part_number,
        "supplier_part": {
            "supplier": SUPPLIER,
            "sku": part_number,
            "manufacturer": "item Industrietechnik GmbH",
            "manufacturer_part_no": part_number,
            "product_url": None,
            "cad_url": None,
            "catalog_revision": revision,
            "provenance": "official_package_filename_candidate",
            "last_verified_utc": None,
            "verified": False,
        },
        "identity": {
            "state": definition["identity_state"],
            "article_candidates": candidates,
            "current_sale_state": "unknown",
            "ambiguous": bool(definition["ambiguous"]),
        },
        "geometry": {
            "uri": preferred["uri"],
            "format": preferred["format"],
            "sha256": preferred["sha256"],
            "exact_cad": bool(preferred["exact_cad"]),
            "importability": preferred["importability"],
        },
        "assets": [asset_record(row) for row in assets],
        "parameters": json.loads(definition["parameters_json"]),
        "attributes": [],
        "ports": [],
        "pins": [],
        "purchase_unit": None,
        "mass_kg": None,
        "purchasable": False,
        "prices": [],
    }


def atomic_write_text(path: Path, content_writer) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile("w", encoding="utf-8", dir=path.parent, delete=False) as handle:
        temporary = Path(handle.name)
        content_writer(handle)
        handle.flush()
        os.fsync(handle.fileno())
    temporary.replace(path)


def write_outputs(connection: sqlite3.Connection, output_dir: Path, generated_utc: str, stats: ScanResult) -> dict[str, object]:
    definitions = connection.execute("SELECT * FROM definitions ORDER BY definition_id").fetchall()
    counts = {
        "definitions": len(definitions),
        "assets": connection.execute("SELECT COUNT(*) FROM assets").fetchone()[0],
        "importable_assets": connection.execute(
            "SELECT COUNT(*) FROM assets WHERE importability = ?", (IMPORTABILITY_READY,)
        ).fetchone()[0],
        "solid_edge_parts": connection.execute(
            "SELECT COUNT(*) FROM assets WHERE format = 'solid-edge-part'"
        ).fetchone()[0],
        "solid_edge_assemblies": connection.execute(
            "SELECT COUNT(*) FROM assets WHERE format = 'solid-edge-assembly'"
        ).fetchone()[0],
        "solid_edge_drawings": connection.execute(
            "SELECT COUNT(*) FROM assets WHERE format = 'solid-edge-drawing'"
        ).fetchone()[0],
        "step_assets": connection.execute(
            "SELECT COUNT(*) FROM assets WHERE format = 'step'"
        ).fetchone()[0],
        "ambiguous_definitions": connection.execute(
            "SELECT COUNT(*) FROM definitions WHERE ambiguous = 1"
        ).fetchone()[0],
        "package_artifacts": connection.execute("SELECT COUNT(*) FROM package_artifacts").fetchone()[0],
        "database_artifacts": connection.execute(
            "SELECT COUNT(*) FROM package_artifacts WHERE artifact_kind = 'partmanager_database'"
        ).fetchone()[0],
    }
    releases = [row[0] for row in connection.execute(
        "SELECT DISTINCT release FROM sources WHERE release IS NOT NULL ORDER BY release"
    )]
    source_rows = connection.execute(
        """
        SELECT source_id,source_kind,relative_path,source_sha256,size_bytes,release,locale,
               scan_version,member_hashes,state,available,error
          FROM sources ORDER BY relative_path,source_id
        """
    ).fetchall()
    manifest = {
        "schema": MANIFEST_SCHEMA,
        "schema_version": SCHEMA_VERSION,
        "importer_version": IMPORTER_VERSION,
        "supplier": SUPPLIER,
        "generated_utc": generated_utc,
        "database": "catalog.sqlite3",
        "definitions_jsonl": "catalog.jsonl",
        "releases": releases,
        "counts": counts,
        "scan": dataclasses.asdict(stats),
        "sources": [dict(row) for row in source_rows],
        "importability": {
            "ready": "Carbon can import the STEP asset now",
            "conversion_required": "native Solid Edge .par/.asm needs an external Solid Edge conversion to STEP",
            "metadata_only": "registered for provenance; not 3D geometry",
            "unsupported": "not usable by the catalog geometry path",
        },
        "limitations": [
            "Article identities are parsed from official filenames; only a single candidate is grouped as a part number, and it is not marked current or orderable.",
            "The supplied PartManager SQL Server backups and Solid Edge material library are opaque on this Linux importer and are registered but not decoded.",
            "Solid Edge .par/.asm files are authoritative vendor CAD sources but Carbon cannot read them until they are converted to neutral STEP.",
            "No protected item endpoint was accessed; prices, stock, descriptions, assembly relationships, and current-sale status are not invented.",
        ],
    }

    jsonl_path = output_dir / "catalog.jsonl"
    atomic_write_text(
        jsonl_path,
        lambda handle: [
            handle.write(json.dumps(definition_record(connection, row), ensure_ascii=False, sort_keys=True) + "\n")
            for row in definitions
        ],
    )
    manifest_path = output_dir / "manifest.json"
    atomic_write_text(
        manifest_path,
        lambda handle: json.dump(manifest, handle, ensure_ascii=False, indent=2, sort_keys=True),
    )
    return manifest


def build_catalog(
    roots: list[Path],
    output_dir: Path,
    *,
    hash_sources: bool = True,
    hash_members: bool = False,
    force: bool = False,
    max_entries: int = 2_000_000,
    max_member_bytes: int = 2 * 1024 * 1024 * 1024,
) -> tuple[dict[str, object], ScanResult]:
    output_dir = output_dir.expanduser().resolve()
    candidates, covered_sources = collapse_extracted_mirrors(discover_sources(roots))
    stats = ScanResult(
        discovered_sources=len(candidates), covered_sources=covered_sources
    )
    generated_utc = utc_now()
    database_path = output_dir / "catalog.sqlite3"
    connection = open_database(database_path)
    try:
        for candidate in candidates:
            resumed_source = None if force else source_can_resume(
                connection, candidate, hash_sources, hash_members
            )
            if resumed_source:
                stat = candidate.path.stat()
                connection.execute(
                    """
                    UPDATE source_locations SET available=1,last_seen_utc=?
                     WHERE local_path=? AND size_bytes=? AND mtime_ns=?
                    """,
                    (generated_utc, str(candidate.path), stat.st_size, stat.st_mtime_ns),
                )
                stats.skipped_sources += 1
                continue
            try:
                source_sha256 = None
                if hash_sources and not force:
                    stat = candidate.path.stat()
                    known = connection.execute(
                        """
                        SELECT s.source_sha256
                          FROM source_locations l JOIN sources s ON s.source_id=l.source_id
                         WHERE l.local_path=? AND l.size_bytes=? AND l.mtime_ns=?
                        """,
                        (str(candidate.path), stat.st_size, stat.st_mtime_ns),
                    ).fetchone()
                    if known:
                        source_sha256 = known["source_sha256"]
                if hash_sources and not source_sha256:
                    source_sha256 = sha256_file(candidate.path)
                fingerprint = source_fingerprint(candidate.path, source_sha256)
                source_id = "src:" + stable_digest(fingerprint)[:32]
                existing = connection.execute(
                    "SELECT state,member_hashes,scan_version FROM sources WHERE source_id=?",
                    (source_id,),
                ).fetchone()
                if (existing and existing["state"] == "complete"
                        and existing["scan_version"] == IMPORTER_VERSION
                        and (not hash_members or existing["member_hashes"])):
                    stat = candidate.path.stat()
                    connection.execute(
                        """
                        INSERT INTO source_locations(local_path,source_id,relative_path,size_bytes,
                                                     mtime_ns,available,last_seen_utc)
                        VALUES(?,?,?,?,?,1,?)
                        ON CONFLICT(local_path) DO UPDATE SET
                          source_id=excluded.source_id,relative_path=excluded.relative_path,
                          size_bytes=excluded.size_bytes,mtime_ns=excluded.mtime_ns,
                          available=1,last_seen_utc=excluded.last_seen_utc
                        """,
                        (str(candidate.path), source_id, candidate.relative_path,
                         stat.st_size, stat.st_mtime_ns, generated_utc),
                    )
                    stats.skipped_sources += 1
                    continue
                if candidate.path.suffix.lower() == ".zip":
                    assets, artifacts, source_kind, _library, locale, release = scan_archive(
                        candidate, source_id, source_sha256, hash_members,
                        max_entries, max_member_bytes,
                    )
                else:
                    assets, artifacts, source_kind, _library, locale, release = scan_direct_file(
                        candidate, source_id, source_sha256,
                    )
                with connection:
                    insert_scan(
                        connection, candidate, source_id, source_sha256, fingerprint,
                        assets, artifacts, source_kind, locale, release, hash_members,
                        generated_utc,
                    )
                stats.scanned_sources += 1
                stats.raw_assets += len(assets)
                stats.artifacts += len(artifacts)
            except (OSError, ValueError, zipfile.BadZipFile, RuntimeError) as exc:
                stats.failed_sources += 1
                print(f"item24 catalog: failed {candidate.path}: {exc}", file=sys.stderr)
        with connection:
            refresh_location_availability(
                connection,
                roots,
                {str(candidate.path.resolve()) for candidate in candidates},
            )
            rebuild_definitions(connection)
            fts5 = rebuild_fts(connection)
            connection.execute(
                "INSERT OR REPLACE INTO catalog_meta(key,value) VALUES('schema',?)",
                (MANIFEST_SCHEMA,),
            )
            connection.execute(
                "INSERT OR REPLACE INTO catalog_meta(key,value) VALUES('schema_version',?)",
                (str(SCHEMA_VERSION),),
            )
            connection.execute(
                "INSERT OR REPLACE INTO catalog_meta(key,value) VALUES('fts5',?)",
                ("1" if fts5 else "0",),
            )
            connection.execute(
                "INSERT OR REPLACE INTO catalog_meta(key,value) VALUES('generated_utc',?)",
                (generated_utc,),
            )
        manifest = write_outputs(connection, output_dir, generated_utc, stats)
    finally:
        connection.close()
    return manifest, stats


def materialize_asset(
    database_path: Path,
    identifier: str,
    cache_dir: Path,
    *,
    max_bytes: int = 2 * 1024 * 1024 * 1024,
) -> Path:
    """Materialize one ready STEP asset into a content-addressed cache.

    ``identifier`` may be an asset_id or definition_id. Only the selected ZIP
    member is streamed. Native Solid Edge sources fail with an actionable
    conversion message instead of being mislabeled as directly importable.
    """
    database_path = database_path.expanduser().resolve()
    cache_dir = cache_dir.expanduser().resolve()
    if not database_path.is_file():
        raise FileNotFoundError(f"catalog database does not exist: {database_path}")
    connection = sqlite3.connect(database_path)
    connection.row_factory = sqlite3.Row
    try:
        row = connection.execute(
            """
            SELECT a.*,s.local_path,d.preferred_asset_id
              FROM assets a
              JOIN sources s ON s.source_id=a.source_id
              JOIN definitions d ON d.definition_id=a.definition_id
             WHERE a.asset_id=?
            """,
            (identifier,),
        ).fetchone()
        if row is None:
            row = connection.execute(
                """
                SELECT a.*,s.local_path,d.preferred_asset_id
                  FROM assets a
                  JOIN sources s ON s.source_id=a.source_id
                  JOIN definitions d ON d.definition_id=a.definition_id
                 WHERE a.definition_id=?
                 ORDER BY CASE WHEN a.importability='ready' THEN 0 ELSE 1 END,
                          CASE WHEN a.asset_id=d.preferred_asset_id THEN 0 ELSE 1 END,
                          a.asset_id
                 LIMIT 1
                """,
                (identifier,),
            ).fetchone()
    finally:
        connection.close()
    if row is None:
        raise KeyError(f"no catalog asset or definition named {identifier!r}")
    if row["importability"] != IMPORTABILITY_READY:
        if row["importability"] == IMPORTABILITY_CONVERSION:
            raise ValueError(
                f"{identifier}: {row['format']} is authoritative vendor CAD but Carbon "
                "cannot import it on Linux; convert this one .par/.asm asset to STEP "
                "with Solid Edge, then attach the neutral file"
            )
        raise ValueError(
            f"{identifier}: asset state is {row['importability']}; no 3D STEP can be materialized"
        )
    if row["format"] != "step":
        raise ValueError(f"{identifier}: ready asset has unexpected format {row['format']!r}")
    expected_size = int(row["size_bytes"])
    if expected_size < 0 or expected_size > max_bytes:
        raise ValueError(f"{identifier}: asset is {expected_size} bytes; materialize limit is {max_bytes}")
    expected_sha256 = row["sha256"]
    if expected_sha256:
        existing = cache_dir / "sha256" / expected_sha256[:2] / f"{expected_sha256}.step"
        if existing.is_file() and sha256_file(existing) == expected_sha256:
            return existing

    source_path = Path(row["local_path"])
    if not source_path.is_file():
        raise FileNotFoundError(f"catalog source is unavailable: {source_path}")
    cache_dir.mkdir(parents=True, exist_ok=True)
    temporary_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile("wb", dir=cache_dir, prefix=".item24-", delete=False) as output:
            temporary_path = Path(output.name)
            digest = hashlib.sha256()
            crc32 = 0
            written = 0

            def stream(source_handle) -> None:
                nonlocal crc32, written
                while block := source_handle.read(1024 * 1024):
                    written += len(block)
                    if written > max_bytes:
                        raise ValueError(f"{identifier}: streamed asset exceeds materialize limit")
                    digest.update(block)
                    crc32 = binascii.crc32(block, crc32)
                    output.write(block)

            if row["member"]:
                with zipfile.ZipFile(source_path) as archive_handle:
                    member = str(row["member"])
                    if not safe_zip_member(member):
                        raise ValueError(f"{identifier}: unsafe archived member path")
                    info = archive_handle.getinfo(member)
                    if info.file_size != expected_size:
                        raise ValueError(
                            f"{identifier}: archived size changed ({info.file_size} != {expected_size})"
                        )
                    with archive_handle.open(info, "r") as source_handle:
                        stream(source_handle)
            else:
                with source_path.open("rb") as source_handle:
                    stream(source_handle)
            output.flush()
            os.fsync(output.fileno())

        actual_sha256 = digest.hexdigest()
        actual_crc32 = f"{crc32 & 0xffffffff:08x}"
        if written != expected_size:
            raise ValueError(f"{identifier}: materialized size mismatch ({written} != {expected_size})")
        if expected_sha256 and actual_sha256 != expected_sha256:
            raise ValueError(f"{identifier}: SHA-256 mismatch; cached output rejected")
        if row["crc32"] and actual_crc32 != str(row["crc32"]).lower():
            raise ValueError(f"{identifier}: CRC32 mismatch; cached output rejected")
        destination = cache_dir / "sha256" / actual_sha256[:2] / f"{actual_sha256}.step"
        destination.parent.mkdir(parents=True, exist_ok=True)
        if destination.is_file():
            if sha256_file(destination) != actual_sha256:
                raise ValueError(f"{identifier}: content-addressed cache collision")
            temporary_path.unlink()
        else:
            temporary_path.replace(destination)
        temporary_path = None
        return destination
    finally:
        if temporary_path is not None and temporary_path.exists():
            temporary_path.unlink()


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Index user-supplied official item CAD/product-update files for Carbon (offline)."
    )
    parser.add_argument("sources", nargs="*", type=Path, help="archive, CAD file, or directory to scan")
    parser.add_argument(
        "--output-dir", type=Path, default=Path("data/item24/generated"),
        help="generated SQLite/JSONL/manifest directory (default: data/item24/generated)",
    )
    parser.add_argument(
        "--no-hash-sources", action="store_true",
        help="use stat fingerprints instead of SHA-256 for source containers (faster, weaker provenance)",
    )
    parser.add_argument(
        "--hash-members", action="store_true",
        help="stream and SHA-256 every archived CAD member (slower first run; resumable)",
    )
    parser.add_argument("--force", action="store_true", help="rescan unchanged sources")
    parser.add_argument("--max-entries", type=int, default=2_000_000)
    parser.add_argument("--max-member-bytes", type=int, default=2 * 1024 * 1024 * 1024)
    parser.add_argument(
        "--materialize", metavar="ASSET_OR_DEFINITION_ID",
        help="extract exactly one ready STEP into the content-addressed cache",
    )
    parser.add_argument(
        "--database", type=Path,
        help="catalog database for --materialize (default: OUTPUT_DIR/catalog.sqlite3)",
    )
    parser.add_argument(
        "--cache-dir", type=Path, default=Path("data/item24/cache"),
        help="content-addressed STEP cache for --materialize",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    if args.materialize:
        database_path = args.database or (args.output_dir / "catalog.sqlite3")
        try:
            materialized = materialize_asset(database_path, args.materialize, args.cache_dir)
        except (FileNotFoundError, KeyError, OSError, sqlite3.Error, ValueError, zipfile.BadZipFile) as exc:
            print(f"item24 catalog: {exc}", file=sys.stderr)
            return 2
        print(materialized)
        return 0
    if not args.sources:
        print("item24 catalog: at least one source is required unless --materialize is used", file=sys.stderr)
        return 2
    try:
        manifest, stats = build_catalog(
            args.sources,
            args.output_dir,
            hash_sources=not args.no_hash_sources,
            hash_members=args.hash_members,
            force=args.force,
            max_entries=args.max_entries,
            max_member_bytes=args.max_member_bytes,
        )
    except (FileNotFoundError, OSError, sqlite3.Error, ValueError) as exc:
        print(f"item24 catalog: {exc}", file=sys.stderr)
        return 2
    counts = manifest["counts"]
    print(
        "item24 catalog: "
        f"{counts['definitions']} definitions, {counts['assets']} CAD assets, "
        f"{counts['importable_assets']} immediately importable; "
        f"{stats.scanned_sources} sources scanned, {stats.skipped_sources} resumed, "
        f"{stats.failed_sources} failed"
    )
    print(f"item24 catalog: {args.output_dir / 'catalog.sqlite3'}")
    return 1 if stats.failed_sources else 0


if __name__ == "__main__":
    raise SystemExit(main())
