# PhantomMariaDB

MariaDB and MySQL as a driver for Database assets.

## Dependencies

- MariaDB Connector/C (LGPL-2.1), shipped as a shared library beside the plugin, with OpenSSL (Apache-2.0) inside it

The recipe is the plugin's own (`conan/recipes/mariadb-connector-c`): conan-center's, with the ways of signing in that servers ask for (MySQL 8's `caching_sha2_password`, `sha256_password`, MariaDB's `ed25519` and `parsec`) built into the library, so there is no plugin folder to ship. GSSAPI, PAM's `dialog` / `mysql_clear_password` and zstd compression are left out.

## Build

```sh
cmake -B build -DPH_ENABLE_MARIADB=ON
```

- On by default; `-DPH_ENABLE_MARIADB=OFF` leaves it out.

## Options

A Database asset's `options`: `ssl_ca`, `ssl_cert`, `ssl_key`, `ssl_enforce` (`on` refuses a server without TLS), `ssl_verify_server_cert` (`off` for a server whose certificate cannot be checked), `connect_timeout` (10 unless given), `read_timeout`, `write_timeout`.

A statement that only reads runs with the session's transactions read-only (`SET SESSION TRANSACTION READ ONLY`), not in `START TRANSACTION READ ONLY`: DDL commits the transaction it is in, so `CREATE TABLE` would get through the latter.

## Vectors

A knowledge base can keep its records in a table of this database (its `database` and `table`), searched with `VEC_DISTANCE_COSINE`: MariaDB 11.7 and later.

## Tests

The tests against a server run when `PH_TEST_MARIADB` names one, and are skipped otherwise:

```sh
docker run -d --rm --name phantom-test-maria -e MARIADB_ROOT_PASSWORD=phantom-root \
    -e MARIADB_DATABASE=phantom -e MARIADB_USER=phantom -e MARIADB_PASSWORD=phantom \
    -p 127.0.0.1:53306:3306 mariadb:11
PH_TEST_MARIADB="host=127.0.0.1 port=53306 dbname=phantom user=phantom password=phantom" \
    build/bin/PhantomMariaDBTest
```
