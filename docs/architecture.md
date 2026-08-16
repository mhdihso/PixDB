# PixDB extension architecture

## Direction

PixDB is an image-domain extension for DuckDB, not an independent DBMS.

The earlier project plan proposed a custom pager, catalog, SQL parser, executor,
and optimizer. Those components are now explicitly delegated to DuckDB. This
keeps the project focused on the differentiating image and vector capabilities.

## Boundary

```text
SQL clients
    |
    v
DuckDB
  - parser and binder
  - catalog and transactions
  - optimizer and execution
  - storage and buffer management
    |
    v
PixDB extension
  - SQL functions and table functions
  - image ingestion
  - metadata and visual feature extraction
  - embeddings and vector-search integration
```

## Source modules

### `functions`

Owns the SQL-facing API and registration of scalar, aggregate, and table
functions. It should be a thin boundary over the domain modules.

### `image`

Owns image decoding, metadata extraction, and deterministic visual metrics such
as brightness, entropy, contrast, and blur. Library choices are intentionally
undecided at this stage.

### `ingestion`

Owns discovery and ingestion workflows, likely through DuckDB table functions
or replacement scans. It should produce regular DuckDB values and tables.

### `vector`

Owns embeddings, similarity operations, and integration with a vector index.
Whether PixDB uses DuckDB's array type, the VSS extension, an internal index, or
an external inference runtime remains an explicit design decision.

## Dependency rule

Domain modules may use DuckDB APIs. DuckDB must remain the only database engine.
PixDB must not introduce parallel implementations of SQL parsing, catalogs,
storage pages, transactions, query execution, or general-purpose optimization.

## Current load path

`pixdb_extension.cpp` is the composition root. It calls one registration
function per module. The registration functions are empty in Stage 0 so the
extension can build and load without prematurely defining its public SQL API.
