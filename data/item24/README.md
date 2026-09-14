# Local item catalog data

Run `tools/item24_catalog_import.py` against a user-supplied official item
export. Generated databases, manifests, and materialized STEP cache entries
stay local under `generated/` and `cache/`; see
[ITEM24_CATALOG.md](../../ITEM24_CATALOG.md).

No vendor CAD or supplier database payload is committed in this directory.
