# Roadmap

## Stage 0 — extension scaffold

- [x] Base the project on DuckDB's official extension template
- [x] Pin DuckDB and extension CI tooling as submodules
- [x] Add a minimal extension entry point
- [x] Establish image, ingestion, function, and vector module boundaries
- [x] Add a load smoke test and distribution CI

## Next design inputs

The following items are intentionally open until the project requirements are
provided:

- the first SQL function or table-function API
- supported image formats and storage model (paths, blobs, or both)
- eager versus lazy feature extraction
- initial metadata and visual features
- embedding model and inference boundary
- vector type and index strategy
- required platforms and whether DuckDB-Wasm is a target

## Possible implementation sequence

This sequence is a placeholder, not a committed feature plan:

1. Define one small end-to-end SQL contract.
2. Add image input and validation behind a table or scalar function.
3. Return deterministic metadata or one inexpensive visual feature.
4. Add batch ingestion with tests and error semantics.
5. Add embeddings and vector search only after the relational path is stable.
