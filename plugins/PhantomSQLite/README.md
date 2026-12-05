# PhantomSQLite

SQLite as a driver for Database assets: the database is one file in the project (or anywhere), with no server to install or run.

## Dependencies

- SQLite (public domain)

## Build

```sh
cmake -B build -DPH_ENABLE_SQLITE=ON
```

- On by default; `-DPH_ENABLE_SQLITE=OFF` leaves it out.

## Options

A Database asset's `options` are SQLite pragmas by name. Unless set otherwise a connection uses `journal_mode = WAL` (other programs can read while it writes; not for a read-only database), `busy_timeout = 5000` (waits that long for another writer) and `foreign_keys = ON`.
