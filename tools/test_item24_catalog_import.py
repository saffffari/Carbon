#!/usr/bin/env python3
"""Focused headless tests for the offline item catalog importer."""

from __future__ import annotations

import json
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import item24_catalog_import as catalog  # noqa: E402


STEP_BYTES = (
    b"ISO-10303-21;\r\nHEADER;\r\nFILE_DESCRIPTION(('fixture'),'2;1');\r\n"
    b"ENDSEC;\r\nDATA;\r\nENDSEC;\r\nEND-ISO-10303-21;\r\n"
)


def write_zip(path: Path, members: dict[str, bytes]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, content in members.items():
            archive.writestr(name, content)


class FilenameParsingTest(unittest.TestCase):
    def test_article_candidates_preserve_ambiguity(self) -> None:
        self.assertEqual(
            catalog.article_candidates("Profile 8 40x40 _ 0066677.par"),
            [("0066677", 18)],
        )
        candidates = catalog.article_candidates(
            "Zylinderschraube M5x16 8000414 _ 0061246.par"
        )
        self.assertEqual([value for value, _offset in candidates], ["8000414", "0061246"])
        self.assertEqual(catalog.identity_state(candidates), "ambiguous_filename_candidates")
        self.assertEqual(catalog.article_candidates("Profile 8 40x40 - 100 mm.par"), [])

    def test_category_and_parameter_heuristics_are_labeled(self) -> None:
        self.assertEqual(catalog.classify_category("RGB Signalleuchte IO-Link"), "lighting")
        self.assertEqual(catalog.classify_category("Angle Bracket Set 8"), "connectors")
        self.assertEqual(catalog.classify_category("Profile 8 40x40"), "profiles")
        self.assertEqual(
            catalog.classify_category("Clamp Profile 8 40x40 M6"), "profiles"
        )
        parameters = catalog.extract_parameters("Socket Screw M6x20")
        self.assertEqual(parameters["thread"], "M6")
        self.assertEqual(parameters["length_mm"], 20.0)
        self.assertEqual(parameters["source"], "filename_heuristic")


class CatalogFixtureTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="carbon-item24-test-")
        self.root = Path(self.temporary.name) / "item_kitbash_assets"
        self.output = Path(self.temporary.name) / "generated"
        package = self.root / "item_product_update_2025_10_data"
        write_zip(
            package / "Data_Master_files.zip",
            {
                "Data_Master_Files/Profile 8 40x40 natural _ 0066677.par": b"profile-master",
                "Data_Master_Files/Angle Bracket Set 8 80x80x80 _ 0071927.asm": b"angle-asm",
                "Data_Master_Files/Angle Bracket Set 8 80x80x80 _ 0071927.par": b"angle-par",
                "Data_Master_Files/Screw M5x16 8000414 _ 0061246.par": b"ambiguous",
                "Data_Master_Files/Loose helper.par": b"missing-id",
                "Data_Master_Files/Angle Bracket drawing _ 0071927.dft": b"drawing",
                "Data_Master_Files/specification.pdf": b"%PDF-fixture",
                "../unsafe _ 0999999.step": STEP_BYTES,
            },
        )
        extracted = package / "Data_Master_Files/Profile 8 40x40 natural _ 0066677.par"
        extracted.parent.mkdir(parents=True, exist_ok=True)
        extracted.write_bytes(b"profile-master")

        write_zip(
            package / "Data_Work_files_EN.zip",
            {
                "Data_Work_Files_EN/Profile 8 40x40 natural _ 0066677 - 100 mm.par": b"profile-work",
                "Data_Work_Files_EN/3-Segment RGB Signal Light IO-Link _ 0072108.asm": b"light",
            },
        )
        write_zip(
            package / "Data_SQL_bak.zip",
            {
                "Data_SQL_bak/partmanager.bak": b"opaque-sql-server-backup",
                "Data_SQL_bak/Material.mtl": b"opaque-solid-edge-materials",
            },
        )
        write_zip(
            self.root / "DOK_AWB_9400216-3D-step_#SALL_#AIN_#V1.zip",
            {"DOK_AWB_9400216-3D-step_#SALL_#AIN_#V1.stp": STEP_BYTES},
        )
        (self.root / "DOK_AWB_9400216-3D-step_#SALL_#AIN_#V1.stp").write_bytes(STEP_BYTES)

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def build(self) -> tuple[dict[str, object], catalog.ScanResult]:
        return catalog.build_catalog(
            [self.root],
            self.output,
            hash_sources=True,
            hash_members=True,
        )

    def test_catalog_schema_truth_and_jsonl(self) -> None:
        manifest, stats = self.build()
        self.assertEqual(stats.discovered_sources, 5)
        self.assertEqual(stats.covered_sources, 1)
        self.assertEqual(stats.scanned_sources, 5)
        self.assertEqual(stats.failed_sources, 0)
        self.assertEqual(manifest["schema"], catalog.MANIFEST_SCHEMA)
        self.assertEqual(manifest["releases"], ["2025_10"])
        self.assertEqual(manifest["counts"]["solid_edge_parts"], 5)
        self.assertEqual(manifest["counts"]["solid_edge_assemblies"], 2)
        self.assertEqual(manifest["counts"]["solid_edge_drawings"], 1)
        self.assertEqual(manifest["counts"]["step_assets"], 2)
        self.assertEqual(manifest["counts"]["database_artifacts"], 2)

        database = sqlite3.connect(self.output / "catalog.sqlite3")
        database.row_factory = sqlite3.Row
        try:
            self.assertEqual(database.execute("PRAGMA integrity_check").fetchone()[0], "ok")
            profile = database.execute(
                "SELECT * FROM catalog_search WHERE definition_id='item24:0066677'"
            ).fetchone()
            self.assertIsNotNone(profile)
            self.assertEqual(profile["asset_count"], 2)
            self.assertEqual(profile["importable_asset_count"], 0)
            self.assertEqual(profile["ambiguous"], 0)

            sample = database.execute(
                "SELECT * FROM catalog_search WHERE definition_id='item24:9400216'"
            ).fetchone()
            self.assertEqual(sample["asset_count"], 2)
            self.assertEqual(sample["importable_asset_count"], 2)

            asset_view = database.execute(
                "SELECT * FROM asset_search WHERE definition_id='item24:9400216' LIMIT 1"
            ).fetchone()
            self.assertEqual(asset_view["importable"], 1)
            self.assertTrue(Path(asset_view["source_local_path"]).is_file())

            ambiguous = database.execute(
                """
                SELECT d.definition_id,d.part_number,d.ambiguous,COUNT(c.article_no) AS candidates
                  FROM definitions d JOIN assets a ON a.definition_id=d.definition_id
                  JOIN article_candidates c ON c.asset_id=a.asset_id
                 WHERE a.display_name LIKE 'Screw M5x16%'
                 GROUP BY d.definition_id
                """
            ).fetchone()
            self.assertTrue(ambiguous["definition_id"].startswith("item24:asset:"))
            self.assertIsNone(ambiguous["part_number"])
            self.assertEqual(ambiguous["ambiguous"], 1)
            self.assertEqual(ambiguous["candidates"], 2)

            unsafe = database.execute(
                "SELECT note FROM package_artifacts WHERE format='unsafe-member-path'"
            ).fetchone()
            self.assertIn("ignored", unsafe["note"])
        finally:
            database.close()

        records = [
            json.loads(line)
            for line in (self.output / "catalog.jsonl").read_text(encoding="utf-8").splitlines()
        ]
        sample_record = next(row for row in records if row["definition_id"] == "item24:9400216")
        self.assertEqual(sample_record["schema"], catalog.DEFINITION_SCHEMA)
        self.assertFalse(sample_record["purchasable"])
        self.assertEqual(sample_record["identity"]["current_sale_state"], "unknown")
        self.assertTrue(sample_record["geometry"]["exact_cad"])
        self.assertEqual(sample_record["geometry"]["importability"], "ready")
        serialized = json.dumps(sample_record)
        self.assertNotIn(str(self.root.resolve()), serialized)

    def test_stat_fingerprints_upgrade_to_cryptographic_provenance(self) -> None:
        output = Path(self.temporary.name) / "stat-generated"
        _manifest, first = catalog.build_catalog(
            [self.root], output, hash_sources=False, hash_members=False
        )
        self.assertEqual(first.scanned_sources, 5)
        database = sqlite3.connect(output / "catalog.sqlite3")
        try:
            self.assertEqual(
                database.execute(
                    "SELECT COUNT(*) FROM sources WHERE source_sha256 IS NOT NULL"
                ).fetchone()[0],
                0,
            )
        finally:
            database.close()

        _manifest, upgraded = catalog.build_catalog(
            [self.root], output, hash_sources=True, hash_members=False
        )
        self.assertEqual(upgraded.scanned_sources, 5)
        database = sqlite3.connect(output / "catalog.sqlite3")
        try:
            total, hashed = database.execute(
                "SELECT COUNT(*),COUNT(source_sha256) FROM sources"
            ).fetchone()
            self.assertEqual(total, hashed)
        finally:
            database.close()

    def test_resume_and_one_asset_materialization(self) -> None:
        _manifest, first = self.build()
        self.assertEqual(first.scanned_sources, 5)
        _manifest, second = self.build()
        self.assertEqual(second.scanned_sources, 0)
        self.assertEqual(second.skipped_sources, 5)

        database = sqlite3.connect(self.output / "catalog.sqlite3")
        try:
            database.execute(
                "UPDATE sources SET scan_version=?", (catalog.IMPORTER_VERSION - 1,)
            )
            database.commit()
        finally:
            database.close()
        _manifest, invalidated = self.build()
        self.assertEqual(invalidated.scanned_sources, 5)

        cache = Path(self.temporary.name) / "cache"
        materialized = catalog.materialize_asset(
            self.output / "catalog.sqlite3", "item24:9400216", cache
        )
        self.assertEqual(materialized.read_bytes(), STEP_BYTES)
        self.assertEqual(materialized.suffix, ".step")
        self.assertIn("sha256", materialized.parts)
        self.assertEqual(
            catalog.materialize_asset(
                self.output / "catalog.sqlite3", "item24:9400216", cache
            ),
            materialized,
        )

        with self.assertRaisesRegex(ValueError, "convert this one .par/.asm asset to STEP"):
            catalog.materialize_asset(
                self.output / "catalog.sqlite3", "item24:0066677", cache
            )


if __name__ == "__main__":
    unittest.main()
