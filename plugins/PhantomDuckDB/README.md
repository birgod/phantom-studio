# PhantomDuckDB

DuckDB as a driver for Database assets: a database in one file, made for questions over many rows at once (sums, averages, groups over a day of sensor logs). Its SQL also reads files as tables: `SELECT * FROM 'visits.csv'`, `FROM 'log.parquet'`, `FROM read_json('events.json')`, and `COPY (...) TO 'out.parquet' (FORMAT parquet)` writes them.

Use SQLite for a project's own small tables written a row at a time; use DuckDB to analyse what was recorded.

The asset's `location` works as SQLite's: `Project` writes the project's file, `UserData` this machine's copy under the user data folder.

## Values

Numbers, text, booleans and blobs come as themselves. Everything else comes as DuckDB's own text: dates and times (`2026-12-05 13:04:05.25`, in UTC for `TIMESTAMPTZ`), decimals, uuids, intervals, and lists, arrays, structs and maps as JSON (`[1,2]`, `{"name":"north"}`). A `HUGEINT` (what `sum` of integers gives) is a number while it fits in 64 bits.

## Dependencies

- DuckDB (MIT), shared: `libduckdb` is shipped beside the plugin. It brings its Parquet, JSON and ICU extensions.

## Build

```sh
cmake -B build -DPH_ENABLE_DUCKDB=ON
```

- On by default; `-DPH_ENABLE_DUCKDB=OFF` leaves it out. The first build compiles DuckDB from source (a long while).

## Options

A Database asset's `options` are DuckDB settings by name (`threads`, `memory_limit`, `temp_directory` ...). Extensions are not installed from the network unless asked: set `autoinstall_known_extensions = true`, or run `INSTALL spatial` once.

Two assets on the same file share one database inside the process (DuckDB lets only one process write a file at a time). A read-only asset on a file another asset already has open for writing fails to open: open both the same way.
