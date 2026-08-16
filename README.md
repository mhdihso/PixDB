# PixDB

PixDB is a DuckDB extension for querying image metadata, visual features, and
vector embeddings with SQL.

The project began as a standalone image DBMS. The direction has changed:
DuckDB now provides the database engine, while PixDB adds image-specific
capabilities. The original project idea is documented in the
[PixDB project plan](https://mhdi.me/blog/pixdb-project-plan).

## Current status

This repository is at **Stage 0: extension scaffold**. It contains a buildable,
loadable DuckDB extension and module boundaries, but intentionally implements
no user-facing PixDB SQL features yet.

DuckDB owns:

- SQL parsing, binding, catalogs, and transactions
- storage, buffering, and execution
- query optimization and relational operators

PixDB will own:

- image-aware SQL functions and table functions
- image ingestion and metadata extraction
- computational-photography and computer-vision features
- embedding generation and vector-search integration

See [docs/architecture.md](docs/architecture.md) for the current boundaries and
[docs/roadmap.md](docs/roadmap.md) for deliberately undecided follow-up work.

## Repository layout

```text
src/
├── pixdb_extension.cpp          # DuckDB extension entry point
├── functions/                   # SQL-facing functions
├── image/                       # Image decoding and feature extraction
├── ingestion/                   # Ingestion and file/table functions
├── vector/                      # Embeddings and vector search
└── include/pixdb/               # Public module headers
test/sql/                        # DuckDB SQLLogicTests
docs/                            # Architecture and development notes
duckdb/                          # Pinned DuckDB submodule
extension-ci-tools/              # DuckDB extension build tooling
```

## Build

Clone with submodules, then build and test:

```sh
git clone --recurse-submodules https://github.com/mhdihso/PixDB.git
cd PixDB
GEN=ninja make
make test
```

Without Ninja, run `make` directly. The loadable artifact is produced at:

```text
build/release/extension/pixdb/pixdb.duckdb_extension
```

Start the development DuckDB shell with:

```sh
./build/release/duckdb
```

The extension is preloaded in that shell. At this scaffold stage, loading it is
the only supported behavior.

## Development principle

New capabilities should be exposed through DuckDB extension APIs. PixDB should
not grow a second SQL parser, catalog, storage manager, executor, or optimizer.

## License

MIT. See [LICENSE](LICENSE).
