# PhantomSQLite

SQLite as a driver for Database assets: the database is one file in the project (or anywhere), with no server to install or run.

The asset's `location` says which file is written. `Project` writes the project's file itself. `UserData` writes this machine's copy under the user data folder (`databases/<project>/...`), which is copied from the project's file the first time it is used. Use `UserData` for a shipped app: its own folder may be read-only, and the next version replaces it.

## Dependencies

- SQLite (public domain)

## Build

```sh
cmake -B build -DPH_ENABLE_SQLITE=ON
```

- On by default; `-DPH_ENABLE_SQLITE=OFF` leaves it out.

## Options

A Database asset's `options` are SQLite pragmas by name. Unless set otherwise a connection uses `journal_mode = WAL` (other programs can read while it writes; not for a read-only database), `busy_timeout = 5000` (waits that long for another writer) and `foreign_keys = ON`.

## Vectors

A knowledge base can keep its records in a table of this database (its `database` and `table`). The plugin adds `vec_distance_cosine(a, b)` to every connection, as sqlite-vec names and means it (1 − cosine; vectors as JSON text `[0.1,0.2]` or float32 blobs), so the table reads the same with sqlite-vec loaded. It compares every row: fine for thousands of records, not millions.
