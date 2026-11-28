# PixDB

PixDB is a DuckDB extension for querying image metadata, visual features, and
vector embeddings with SQL.

The project began as a standalone image DBMS. The direction has changed:
DuckDB now provides the database engine, while PixDB adds image-specific
capabilities. The original project idea is documented in the
[PixDB project plan](https://mhdi.me/blog/pixdb-project-plan).

## Current status

PixDB currently supports querying local image collections as relational rows
and rendering images as terminal-friendly ASCII art.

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
third_party/stb/                  # Pinned image metadata decoder
```

## Build

Clone with submodules, then build and test:

```sh
git clone --recurse-submodules https://github.com/mhdihso/PixDB.git
cd PixDB
GEN=ninja make
make test
```

For an existing checkout, initialize newly added dependencies before building:

```sh
git submodule update --init --recursive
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

## Query image collections

`pixdb_images()` scans one local file or glob pattern and returns one row per
JPEG, PNG, GIF, or BMP image:

```sql
SELECT *
FROM pixdb_images('/photos/**/*');
```

The returned columns are:

| Column | Type | Purpose |
| --- | --- | --- |
| `filename` | `VARCHAR` | Matched file path |
| `format` | `VARCHAR` | `jpeg`, `png`, `gif`, or `bmp` |
| `width` | `UINTEGER` | Encoded width in pixels |
| `height` | `UINTEGER` | Encoded height in pixels |
| `channels` | `UTINYINT` | Color-channel count (GIF: 4 only when a frame uses a transparent color, else 3) |
| `has_alpha` | `BOOLEAN` | Whether the decoded channel layout has alpha |
| `size` | `UBIGINT` | File size in bytes |
| `last_modified` | `TIMESTAMP` | Filesystem modification timestamp |
| `orientation` | `UTINYINT` | EXIF orientation 1-8 for JPEGs that declare one, else `NULL` |

Use normal DuckDB SQL to filter, aggregate, and materialize the results:

```sql
-- Find the largest landscape images.
SELECT filename, width, height
FROM pixdb_images('/photos/**/*')
WHERE width > height
ORDER BY width * height DESC
LIMIT 20;

-- Summarize the collection by format.
SELECT format, count(*) AS image_count, sum(size) AS total_bytes
FROM pixdb_images('/photos/**/*')
GROUP BY format;

-- Persist a refreshable metadata catalog in DuckDB.
CREATE TABLE image_catalog AS
SELECT *, current_timestamp AS indexed_at
FROM pixdb_images('/photos/**/*');
```

`pixdb_images` also accepts a list of paths or globs, and a directory path
scans everything below it:

```sql
SELECT * FROM pixdb_images(['/photos/a.jpg', '/more/**/*.png']);
```

To read metadata for paths that already live in a table, use the scalar
`pixdb_image_info(path)`, which returns a `STRUCT` with the same fields as the
table function (without `filename`). It raises an error for unreadable or
unsupported files and returns `NULL` for a `NULL` path:

```sql
SELECT id, pixdb_image_info(path).width AS width FROM photos;
```

Glob scans ignore files without supported image signatures. An image whose
header cannot be parsed, or an unsupported exact file, produces an error
containing its path. Use `ignore_errors = true` to skip those files:

```sql
SELECT *
FROM pixdb_images('/photos/**/*', ignore_errors = true);
```

A directory path scans every file below it, like `dir/**`. Directories that match a
glob are never treated as images. An unmatched glob returns zero rows; an unmatched exact path is an error. The
first version is intentionally local-filesystem-only. `width` and `height` are the encoded dimensions; for orientations 5-8 the displayed
image has them swapped. Image headers are parsed
without validating or decoding the full pixel buffer, and the scan supports
DuckDB projection pushdown so it only materializes requested result columns.

## Visual features

`pixdb_brightness(path)` returns the mean Rec. 601 luma of an image as a
`DOUBLE` from 0.0 (black) to 1.0 (white). Alpha is ignored, a GIF uses its first
frame, and the whole image is decoded, so it is more expensive than
`pixdb_images`:

```sql
SELECT filename, pixdb_brightness(filename) AS brightness
FROM pixdb_images('/photos/**/*')
ORDER BY brightness DESC;
```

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

## Third-party components

Image header parsing uses the pinned
[stb_image](https://github.com/nothings/stb) submodule. ASCII rendering uses
[ascii-image-converter](https://github.com/TheZoraiz/ascii-image-converter) as
a runtime executable.

## License

MIT. See [LICENSE](LICENSE).
