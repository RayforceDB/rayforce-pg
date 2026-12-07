# rayforce-pg

PostgreSQL wire protocol for [RayforceDB](https://github.com/RayforceDB/rayforce).

Work in progress.

## Run

```sh
make rayforce-pg
rayforce --port 127.0.0.1:7701 -u secret        # the rayforce server
build/rayforce-pg -l 5432 7701                  # PostgreSQL clients on 127.0.0.1:5432
psql "host=127.0.0.1 user=me password=secret"
```

With `-c cert.pem -k key.pem` the service offers TLS (`sslmode=require`);
without them the password travels in the clear. A client that has not
logged in within a minute is let go (`-t SECONDS` for another limit).

Each client gets its own IPC connection to rayforce, opened with the
client's password. SQL is parsed by PostgreSQL's own parser and translated
to Rayfall; what rayforce cannot run is refused with SQLSTATE `0A000`.

## Compatibility

- There are no transactions: `BEGIN`, `COMMIT` and `ROLLBACK` are errors. A
  driver that opens a transaction by itself must be set to autocommit
  (psycopg: `autocommit=True`; pgjdbc is so by default).
- Simple and extended protocol, parameters and results in text or binary.
  Tested in CI with psql, psycopg 3, pgjdbc and pgx.
- An error from rayforce carries the SQLSTATE nearest its code: `type` is
  `42804`, `domain` `22023`, `name` `42704`, `nyi` `0A000`; a code with no
  near one is `XX000`.

Where an answer differs from PostgreSQL's, by rayforce's nature and not by
mistake; `test/diff/divergent.sql` has a statement for each:

- NULL is a value like another: it equals itself, is less than any other,
  sorts first and is counted by `count(x)`.
- An empty string is NULL. `bool` and `uuid` have no NULL.
- Integers do not overflow into an error: `int2` wraps, `int4` widens to
  `int8`, `int8` runs into NULL. The least value of each integer type is its
  NULL, and is refused as a constant.
- Division by zero is NULL.
- A number with a decimal point is `float8`: there is no `numeric`.
- `time` is kept to the millisecond, `timestamp` between the years 1708 and
  2262, `date` from the year 1; a constant outside these is refused.
- `NaN` and `Infinity` are refused.
- `upper()` and `lower()` change the letters of ASCII alone.

## Build

```sh
make test   # unit tests
make e2e    # psql, and clients written by hand, against the service; needs psql and python3
make diff    # the same statements against PostgreSQL; needs initdb, postgres, psql
make drivers # psycopg, pgjdbc and pgx against the service; needs python3, java and go
make fuzz    # the message reader and the translator under libFuzzer; needs a clang that has it
make coverage # all of the above but fuzz, counting the lines they run; needs clang and llvm
```

Fetches and builds the pinned dependencies into `deps/`: rayforce `v3.5.0` and
libpg_query `17-6.2.5`. Needs a C17 compiler, `make`, `git` and OpenSSL. Linux and macOS.

## License

MIT
