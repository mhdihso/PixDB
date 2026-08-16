# Testing this extension
This directory contains the tests for PixDB. The `sql` directory holds
[SQLLogicTests](https://duckdb.org/dev/sqllogictest/intro.html), which should be
the primary test format for SQL-facing extension behavior.

The root makefile contains targets to build and run all of these tests. To run the SQLLogicTests:

```bash
make test
```

or:

```bash
make test_debug
```
