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

## Stage 3 — Image metadata queries

- [x] Add `pixdb_images(path_or_glob, ignore_errors := false)`
- [x] Discover local files through DuckDB's filesystem API
- [x] Detect JPEG, PNG, GIF, and BMP by file signature
- [x] Read dimensions and channel metadata without decoding full pixels
- [x] Return filesystem size and modification time
- [x] Support projection pushdown and deterministic file ordering
- [x] Handle empty globs, malformed image headers, spaces, and Unicode paths
- [x] Add SQL tests for querying and materializing image metadata

## Next design inputs

The following items are intentionally open until the project requirements are
provided:

- the long-term storage model beyond external paths and materialized metadata
- additional image formats and EXIF metadata
- eager versus lazy feature extraction
- initial metadata and visual features
- embedding model and inference boundary
- vector type and index strategy
- required platforms and whether DuckDB-Wasm is a target

## Possible implementation sequence

This sequence is a placeholder, not a committed feature plan:

1. Add an inexpensive deterministic visual feature such as average brightness.
2. Decide whether managed image BLOB storage is needed alongside external paths.
3. Add batch catalog refresh and stale-file semantics.
4. Add EXIF orientation and camera metadata where available.
5. Add embeddings and vector search only after the relational path is stable.
