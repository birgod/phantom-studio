# PhantomPostgreSQL

PostgreSQL as a driver for Database assets, and with it what speaks its protocol: TimescaleDB, PostGIS and pgvector (extensions), CockroachDB, QuestDB.

## Dependencies

- libpq (PostgreSQL License), with OpenSSL (Apache-2.0), zlib and lz4

## Build

```sh
cmake -B build -DPH_ENABLE_POSTGRESQL=ON
```

- On by default; `-DPH_ENABLE_POSTGRESQL=OFF` leaves it out.

## Options

A Database asset's `options` are libpq's connection keywords: `sslmode`, `sslrootcert`, `connect_timeout` (10 unless given), `application_name`, `options` ... A read-only asset sets `default_transaction_read_only`.

Values are sent as text with no type, so the server reads them as the column or operator wants them (a number into a text column, text into a timestamp); a blob is sent as `bytea`. Columns come back by type: booleans, integers and floats as such, `bytea` as bytes, everything else (numeric, dates, json, uuid, arrays, vector) as PostgreSQL's text.

## Notifications and vectors

A SQL Listen node hears `NOTIFY` on its channel: `SELECT pg_notify('door', 'open')` from a trigger or any other client arrives as one `received` with its payload. The channel's name is taken as written (`pg_notify('Door', …)` and `NOTIFY "Door"` reach a node listening to `Door`; an unquoted `NOTIFY Door` is `door`).

A knowledge base can keep its records in a table of this database (its `database` and `table`), searched with pgvector: the server needs the extension installed (the `pgvector/pgvector` images have it); `CREATE EXTENSION vector` is run when the table is first made.

The vector tests are skipped on a server without pgvector.

## Tests

The tests against a server run when `PH_TEST_POSTGRES` names one (libpq's connection string), and are skipped otherwise:

```sh
docker run -d --rm --name phantom-test-pg -e POSTGRES_PASSWORD=phantom -e POSTGRES_USER=phantom \
    -e POSTGRES_DB=phantom -p 127.0.0.1:55432:5432 pgvector/pgvector:pg16
PH_TEST_POSTGRES="host=127.0.0.1 port=55432 dbname=phantom user=phantom password=phantom" \
    build/bin/PhantomPostgreSQLTest
```
