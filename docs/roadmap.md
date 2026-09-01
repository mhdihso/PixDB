# Roadmap

## Stage 0 — extension scaffold

- [x] Base the project on DuckDB's official extension template
- [x] Pin DuckDB and extension CI tooling as submodules
- [x] Add a minimal extension entry point
- [x] Establish image, ingestion, function, and vector module boundaries
- [x] Add a load smoke test and distribution CI

## Stage 2 — ASCII image rendering

- [x] Add `pixdb_ascii(path)` backed by `ascii-image-converter`
- [x] Add `pixdb_ascii_lines(path)` for terminal-friendly output
- [x] Store converter options as native DuckDB session settings
- [x] Support width, height, map, color, grayscale, negative, complex, braille,
      dither, threshold, and flip options
- [x] Validate settings and surface converter failures as SQL errors
- [x] Add SQL settings tests and a real converter smoke test

## Next design inputs

The following items are intentionally open until the project requirements are
provided:

- the first ingestion table-function API
- supported image formats and storage model (paths, blobs, or both)
- eager versus lazy feature extraction
- initial metadata and visual features
- embedding model and inference boundary
- vector type and index strategy
- required platforms and whether DuckDB-Wasm is a target

## Possible implementation sequence

This sequence is a placeholder, not a committed feature plan:

1. Define the image ingestion and storage contract.
2. Add image metadata and input validation behind a table function.
3. Return deterministic metadata or one inexpensive visual feature.
4. Add batch ingestion with tests and error semantics.
5. Add embeddings and vector search only after the relational path is stable.
