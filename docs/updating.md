# Updating DuckDB

PixDB uses DuckDB's internal C++ extension API, so its binary and source
compatibility are tied to the targeted DuckDB release.

When moving to a new DuckDB release:

1. Update the `duckdb` submodule to the desired release tag.
2. Update `extension-ci-tools` to the matching release branch or commit.
3. Update `duckdb_version` and `ci_tools_version` in
   `.github/workflows/MainDistributionPipeline.yml`.
4. Build the extension and run `make test` on every supported platform.
5. Review DuckDB release notes and relevant C++ API changes before merging.

Useful references:

- [DuckDB releases](https://github.com/duckdb/duckdb/releases)
- [DuckDB extension documentation](https://duckdb.org/docs/stable/extensions/overview)
- [DuckDB extension template](https://github.com/duckdb/extension-template)
