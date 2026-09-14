# item catalog ingestion

**Status: CURRENT** for offline catalog ingestion, indexed browser UI, and
direct STEP insertion. Live prices, current-sale verification, and native
Solid Edge conversion remain **TARGET** Rechner System work.

This document covers Carbon's local importer for user-supplied official item
exports. It extends [RECHNERSYSTEM.md](RECHNERSYSTEM.md) and
[ALUFRAME.md](ALUFRAME.md); it does not add catalog behavior to Photon Geometry.

## Truth and access boundary

`tools/item24_catalog_import.py` is offline by construction. It scans local
files and ZIP central directories. It does not log in to item, scrape a page,
call `/engineering-api/`, bypass a WAF, or bulk-extract an archive.

- `.par`, `.asm`, and `.dft` records retain the exact official filename,
  source archive/member, release, CRC32, sizes, and optional SHA-256.
- `.stp` and `.step` records are immediately importable vendor CAD.
- `.par` and `.asm` are `conversion_required`: Carbon on Linux cannot read
  native Solid Edge geometry. They are never mislabeled as STEP or proxy CAD.
- PartManager `.bak` and Solid Edge `.mtl` files are registered as opaque
  database metadata. This importer does not pretend to decode SQL Server
  backups or proprietary Solid Edge compound files.
- A seven/eight-digit token in an official filename is an *article candidate*.
  A file with exactly one candidate groups under `item24:<candidate>`, but it
  remains unverified and not purchasable until supplier metadata confirms it.
  Multiple or missing candidates get `item24:asset:<digest>` identities and
  remain visibly ambiguous.
- Current-sale state, product URL, price, stock, descriptions, assembly
  relationships, dimensions, and units are never inferred beyond explicitly
  labeled filename heuristics.

## Observed 2025_10 package

The supplied package under
`/home/alex/Downloads/item_kitbash_assets/` contains an outer release ZIP plus
already separated nested archives. Central-directory inspection found:

| Archive | Inventory |
|---|---:|
| `Data_Master_files.zip` | 6,498 `.par`, 1,311 `.asm`, 16 `.dft`, 30 PDF, 10 XLSX, 7 JPG, 1 DB |
| `Data_Work_files_EN.zip` | 355 `.par`, 120 `.asm`, 1 DB |
| `Data_SQL_bak.zip` | 2 SQL Server `.bak`, 1 Solid Edge `.mtl` |

The importer scans the outer release bundle as package provenance and scans the
separated nested archives directly. It never decompresses the 1.8 GB master
library merely to discover filenames. The independent STEP downloads beside
the package are indexed as ready geometry; identical direct/archived copies
retain both provenance locations.

## Build or resume the local catalog

From the Carbon checkout:

```sh
python3 -B tools/item24_catalog_import.py \
  /home/alex/Downloads/item_kitbash_assets \
  --output-dir data/item24/generated
```

Source containers are SHA-256 hashed by default. A repeated run skips a source
whose path, size, modification time, requested hash level, and completed scan
state still match. Parser changes advance the recorded importer version and
invalidate otherwise resumable sources. Each source replacement is one SQLite
transaction, so an interruption preserves the last complete version.

Useful options:

- `--hash-members` also streams every archived CAD member for a true per-asset
  SHA-256. This reads the full Solid Edge payload once and is resumable.
- `--no-hash-sources` makes a fast stat-fingerprint index. A later normal run
  automatically upgrades those sources to cryptographic provenance.
- `--force` rescans unchanged sources.

Generated data is local and ignored by Git:

```text
data/item24/generated/catalog.sqlite3
data/item24/generated/catalog.jsonl
data/item24/generated/manifest.json
```

`manifest.json` carries schema `carbon.item24-catalog-manifest/v1`, source and
release summaries, counts, importability meanings, and limitations.
`catalog.jsonl` carries path-independent definition/asset records using schema
`carbon.item24-definition/v1`. Absolute resolver paths exist only in SQLite's
local `sources` table.

## Runtime query surface

The stable read-only browser surface is:

```text
catalog_search(
  definition_id, supplier, part_number, name, category, searchable_text,
  asset_count, importable_asset_count, ambiguous
)

asset_search(
  asset_id, definition_id, format, archive, member, path, sha256, uri,
  source_local_path, importable, exact_cad
)
```

The richer provenance tables are `definitions`, `assets`,
`article_candidates`, `sources`, `source_locations`, and
`package_artifacts`. When SQLite has FTS5, the importer also rebuilds
`catalog_fts(definition_id, searchable_text)`.

Importability is stable:

| Value | Meaning |
|---|---|
| `ready` | STEP can be materialized/imported now |
| `conversion_required` | Solid Edge `.par`/`.asm`; convert externally to STEP |
| `metadata_only` | drawing, database, document, or other provenance payload |
| `unsupported` | not usable as catalog geometry |

## Materialize one selected STEP

Browser placement must not explode a supplier archive. Resolve a selected
definition or asset into the local cache with:

```sh
python3 -B tools/item24_catalog_import.py \
  --materialize item24:9400216 \
  --database data/item24/generated/catalog.sqlite3 \
  --cache-dir data/item24/cache
```

Only the selected member is streamed. Size, ZIP CRC32, and any recorded
SHA-256 are verified before an atomic rename to
`cache/sha256/<prefix>/<digest>.step`. A `conversion_required` selection fails
with an explicit one-part Solid Edge-to-STEP instruction.

## Verification

The focused headless suite creates miniature master/work/database/STEP archives
and exercises unique/ambiguous identities, unsafe ZIP paths, SQLite/JSONL
schemas, FTS fallback, resumable scans, stat-to-SHA upgrades, source resolution,
single-member materialization, CRC/SHA paths, and the Solid Edge refusal:

```sh
python3 -B tools/test_item24_catalog_import.py
```

No GUI or renderer is required.
