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
functions. It should be a thin boundary over the domain modules. Stage 2 adds
`pixdb_ascii(path)`, which invokes the configured `ascii-image-converter`
executable and returns its standard output as a DuckDB `VARCHAR`, and
`pixdb_ascii_lines(path)`, which exposes the same output one line per row for
terminal-friendly display.

### `image`

Owns image decoding, metadata extraction, and deterministic visual metrics such
as brightness, entropy, contrast, and blur. The initial metadata reader uses
the pinned `stb_image` dependency to inspect JPEG, PNG, GIF, and BMP headers
without decoding full pixel buffers.

### `ingestion`

Owns discovery and ingestion workflows, likely through DuckDB table functions
or replacement scans. It should produce regular DuckDB values and tables.
`pixdb_images(source, ignore_errors := false)` uses DuckDB's filesystem globbing
and returns image metadata as ordinary relational rows. It supports projection
pushdown and currently accepts local files only.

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
function per module. The functions module registers the ASCII settings and
rendering functions, while the ingestion module registers the `pixdb_images`
table function. The vector module remains a placeholder.

## External-process boundary

`ascii-image-converter` is written in Go. PixDB integrates it through its
cross-platform CLI instead of embedding a Go runtime into the C++ extension.
The executable path is configurable, arguments are passed directly without a
shell, stderr is captured for SQL errors, and output is limited to 64 MiB. Each
input row starts one converter process, so the initial function is intended for
interactive and small-batch use rather than bulk ingestion.
