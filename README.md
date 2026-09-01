# PixDB

PixDB is a DuckDB extension for querying image metadata, visual features, and
vector embeddings with SQL.

The project began as a standalone image DBMS. The direction has changed:
DuckDB now provides the database engine, while PixDB adds image-specific
capabilities. The original project idea is documented in the
[PixDB project plan](https://mhdi.me/blog/pixdb-project-plan).

## Current status

This repository is at **Stage 2: ASCII image rendering**. It contains a
buildable DuckDB extension, module boundaries, and a `pixdb_ascii()` SQL
function backed by
[ascii-image-converter](https://github.com/TheZoraiz/ascii-image-converter).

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

The extension is preloaded in that shell.

## ASCII image rendering

PixDB uses `ascii-image-converter` as a runtime dependency. On macOS, install
it with:

```sh
brew install TheZoraiz/ascii-image-converter/ascii-image-converter
```

Alternatively, install it with Go:

```sh
go install github.com/TheZoraiz/ascii-image-converter@latest
```

Configure the renderer with DuckDB settings and call `pixdb_ascii()` with a
local image path or supported URL:

```sql
SET pixdb_ascii_width = 40;
SET pixdb_ascii_complex = true;
SET pixdb_ascii_negative = false;

SELECT pixdb_ascii('/absolute/path/to/photo.jpg') AS ascii_art;
```

For terminal-friendly output, use the table function. It returns one row per
ASCII line so DuckDB does not escape embedded newlines inside a table cell:

```sql
.mode list
.headers off

SELECT ascii_line
FROM pixdb_ascii_lines('/absolute/path/to/photo.jpg');
```

The converter executable defaults to `ascii-image-converter` on `PATH`. Set an
explicit location when necessary:

```sql
SET pixdb_ascii_converter_path = '/absolute/path/to/ascii-image-converter';
```

Available PixDB settings:

| Setting | Default | Purpose |
| --- | ---: | --- |
| `pixdb_ascii_converter_path` | `ascii-image-converter` | Converter executable |
| `pixdb_ascii_width` | `80` | Output width |
| `pixdb_ascii_height` | `0` | Output height; zero preserves aspect ratio |
| `pixdb_ascii_map` | empty | Custom darkest-to-lightest character map |
| `pixdb_ascii_color` | `false` | ANSI true-color output |
| `pixdb_ascii_grayscale` | `false` | ANSI grayscale output |
| `pixdb_ascii_negative` | `false` | Invert lighting |
| `pixdb_ascii_complex` | `false` | Detailed converter character map |
| `pixdb_ascii_braille` | `false` | Unicode braille rendering |
| `pixdb_ascii_dither` | `false` | Dither braille output |
| `pixdb_ascii_threshold` | `128` | Braille threshold, zero to 255 |
| `pixdb_ascii_flip_x` | `false` | Horizontal flip |
| `pixdb_ascii_flip_y` | `false` | Vertical flip |

Inspect the active settings with:

```sql
SELECT name, value, description
FROM duckdb_settings()
WHERE name LIKE 'pixdb_ascii_%'
ORDER BY name;
```

These are native DuckDB session settings. Reapply the desired `SET` statements
when opening a new connection.

## Development principle

New capabilities should be exposed through DuckDB extension APIs. PixDB should
not grow a second SQL parser, catalog, storage manager, executor, or optimizer.

## License

MIT. See [LICENSE](LICENSE).
