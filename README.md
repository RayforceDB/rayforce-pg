# rayforce-pg

PostgreSQL wire protocol for [RayforceDB](https://github.com/RayforceDB/rayforce).

RayforceDB is a columnar engine with a language of its own, Rayfall, and no
SQL. rayforce-pg stands in front of a rayforce server and answers PostgreSQL
clients: `psql`, drivers, and tools that speak through them. It is for
reading and writing the tables of rayforce with what already talks to
PostgreSQL; it is not a PostgreSQL, and says so where it differs.

There are two parts:

- a C17 library, `lib/`: the protocol's messages, the values of each type
  in text and binary, SQL translated to Rayfall, and the tables of
  `pg_catalog` and `information_schema`;
- a service, `rayforce-pg`, that listens for PostgreSQL clients and talks
  to a rayforce server over its IPC.

Work in progress: no version has been released.

## Run

Needs a C17 compiler, `make`, `git` and OpenSSL. Linux and macOS.

```sh
make rayforce-pg deps/rayforce/rayforce            # the service, and a rayforce server to try it with
deps/rayforce/rayforce --port 127.0.0.1:7701 -u secret   # the rayforce server, password "secret"
build/rayforce-pg -l 5433 7701                     # in another terminal: PostgreSQL clients on 127.0.0.1:5433
psql "host=127.0.0.1 port=5433 user=me password=secret"
```

```sql
CREATE TABLE trades (id int, sym text, qty bigint, px float8, day date);
INSERT INTO trades VALUES (1, 'AAPL', 100, 1.5, '2026-07-10'), (2, 'GOOG', 200, 2.25, '2026-07-11');
SELECT sym, sum(qty), avg(px) FROM trades GROUP BY sym ORDER BY sym;
\d trades
```

```
usage: rayforce-pg [-l [HOST:]PORT] [-c CERT -k KEY] [-t SECONDS] [HOST:]PORT
```

| Option | Meaning | Default |
| --- | --- | --- |
| `-l [HOST:]PORT` | where to listen for PostgreSQL clients | `127.0.0.1:5432` |
| `-c CERT -k KEY` | offer TLS with this certificate chain and key (PEM); TLS 1.2 at least | no TLS |
| `-t SECONDS` | how long a client has to log in | `60` |
| `[HOST:]PORT` | the rayforce server | host `127.0.0.1` |

Each client gets its own IPC connection to rayforce, opened with the
client's user name and password: it is rayforce that checks them, and a
rayforce started with no password asks for none. The password is asked for
in the clear; with `-c` and `-k` a client can have TLS (`sslmode=require`),
without them it travels as it is. The database name is not looked at.

Every global table of the rayforce server is a table of the schema
`public`. A name written without quotes matches a table or column of any
case when exactly one does. The service reports itself as PostgreSQL 17.0.

## What works

Each of these is run by a test.

- Simple and extended protocol: several statements in one query, prepared
  statements, parameters and results in text or binary, rows fetched a few
  at a time.
- `SELECT` with `WHERE`, `GROUP BY`, `HAVING`, `ORDER BY`, `DISTINCT`,
  `LIMIT` and `OFFSET`; `count`, `sum`, `avg`, `min`, `max` and
  `count(DISTINCT x)`.
- `JOIN`, `LEFT`, `RIGHT` and `FULL JOIN` on an equality of columns, and two
  tables in `FROM` joined by `WHERE`; a subquery in `FROM`; `WITH`;
  `UNION ALL` of columns of the same types.
- Comparison and arithmetic, `%`, `||`, `AND`, `OR`, `NOT`, `LIKE`, `ILIKE`,
  `IN (...)`, `BETWEEN`, `IS NULL`, `IS TRUE`, `CASE`, `CAST`, `coalesce`,
  `nullif`; `~` with a pattern of literal text, `.` and `.*`, or several
  such apart by `|`.
- `upper`, `lower`, `trim`, `substr`, `replace`, `octet_length`, `abs`,
  `floor`, `ceil`, `round`, `sqrt`; `format()` with `%s`.
- `CREATE TABLE` of columns and their types, `DROP TABLE`, `INSERT ...
  VALUES` of constants and parameters, `UPDATE`, `DELETE`; `RETURNING` on
  each of the three.
- `SHOW`, `current_setting()`, `DEALLOCATE`; a `SET` that changes nothing:
  of `application_name`, of a setting to the value it has, of an isolation
  level.
- The catalog: `pg_namespace`, `pg_class`, `pg_attribute`, `pg_type`,
  `pg_am`, `pg_database`, `pg_tables`, `pg_settings`, and
  `tables`, `columns` and `schemata` of `information_schema`. A dozen more
  of `pg_catalog` are there and always empty, for what rayforce has none
  of: constraints, indexes, triggers and the like.
- `psql`: `\dt`, `\dn`, `\d table`, `\du`, `\df` and the `+` of the first
  three, and what `psql` 15 to 19 each send for these and for `\l`, kept in
  `test/psql/`.
- Drivers, in CI: psycopg 3 (with `autocommit=True`), pgjdbc, pgx,
  node-postgres and Npgsql (with `Server Compatibility Mode=NoTypeLoading`).
  Of pgjdbc's metadata: `getTables`, `getColumns`, `getSchemas`,
  `getCatalogs`, `getTableTypes`, `getTypeInfo`, and the lists of keys and
  indexes, which are empty.
- ORMs, in CI, each in autocommit and over tables made by plain DDL:
  SQLAlchemy, Django and Prisma. What one of them does in a transaction of
  its own (`bulk_create`, `createMany`, `updateMany`, `atomic()`) is
  refused.
- Metabase connects, lists the tables and runs SQL; it reads the columns of
  a table inside `BEGIN READ ONLY`, so its query builder has none to offer.
  What it sends is kept in `test/clients/`.

Types:

| rayforce | PostgreSQL |
| --- | --- |
| `B8` | `boolean` |
| `U8`, `I16` | `smallint` |
| `I32` | `integer` |
| `I64` | `bigint` |
| `F32` | `real` |
| `F64` | `double precision` |
| `STR`, `SYM` | `text` |
| `DATE` | `date` |
| `TIME` | `time` |
| `TIMESTAMP` | `timestamp` |
| `TIMESPAN` | `interval`, to read only: an interval constant is refused |
| `GUID` | `uuid` |

A column of any other type is shown in the catalog as `unknown`; to select
it is an error, and so is an `INSERT` into its table.

An error from rayforce carries the SQLSTATE nearest its code: `type` is
`42804`, `domain` `22023`, `name` `42704`, `nyi` `0A000`; a code with no
near one is `XX000`.

## What does not work yet

SQL is parsed by PostgreSQL's own parser, so every statement PostgreSQL
accepts is read; what rayforce-pg cannot run is refused with SQLSTATE
`0A000`, naming the construct.

- There are no transactions: `BEGIN`, `COMMIT` and `ROLLBACK` are errors. A
  driver that opens a transaction by itself must be set to autocommit
  (psycopg: `autocommit=True`; pgjdbc is so by default).
- No window functions.
- No subquery in an expression (`IN (SELECT ...)`, `EXISTS`, a scalar
  subquery), but over a table of the catalog that is always empty.
- No `UNION` but `UNION ALL`, no `INTERSECT` or `EXCEPT`, no `CROSS JOIN`,
  `NATURAL JOIN` or `JOIN ... USING`, no `WITH RECURSIVE`, `LATERAL`,
  `DISTINCT ON` or `FOR UPDATE`. A join needs an equality between columns of its sides, and
  an outer join no other condition between them. `FROM` takes two items at
  most; more are joined with `JOIN`.
- `ORDER BY` an expression that is not in the select list, and `NULLS
  FIRST` and `NULLS LAST` where they change the order, are refused.
- No `INSERT ... SELECT`, `ON CONFLICT`, `UPDATE ... FROM` or
  `DELETE ... USING`. `INSERT` takes constants, not expressions, and
  returns columns, not expressions; an `UPDATE` with `RETURNING` may not
  set a column its `WHERE` names.
- `CREATE TABLE` takes no constraint, default, or temporary table; nothing
  but a table is created or dropped.
- No `COPY`, no `LISTEN` and `NOTIFY`, no `SET` that would change
  something.
- Functions other than those above are refused, `length()` among them.
  `LIKE` and `~` take a constant pattern.
- One process, one thread: a statement being run holds every client until
  it ends, and a CancelRequest is not acted on. At most 256 clients at once.
- An expression nested more than 400 deep, or of more than 3000 tokens
  with no comma between them, is refused with SQLSTATE `54001`.
- ORMs are not tested.

## Where it differs from PostgreSQL

Where an answer differs from PostgreSQL's, by rayforce's nature and not by
mistake; `test/diff/divergent.sql` has a statement for each:

- NULL is a value like another: it equals itself, is less than any other,
  sorts first and is counted by `count(x)`.
- An empty string is NULL. `bool` has no NULL.
- The uuid of all zeros is a uuid's NULL: NULL is stored as it, and that
  uuid is refused as a constant (SQLSTATE `22003`), as the least value of
  each integer type is.
- Integers do not overflow into an error: `int2` wraps, `int4` widens to
  `int8`, `int8` runs into NULL. The least value of each integer type is its
  NULL, and is refused as a constant.
- Division by zero is NULL.
- A number with a decimal point is `float8`: there is no `numeric`.
- `time` is kept to the millisecond, `timestamp` between the years 1708 and
  2262, `date` from the year 1; a constant outside these is refused.
- `NaN` and `Infinity` are refused.
- `upper()` and `lower()` change the letters of ASCII alone.

## Build and test

The first build fetches and builds the pinned dependencies into `deps/`:
rayforce `v3.5.0` and libpg_query `17-6.2.5`. `RAYFORCE_LOCAL_PATH=/path/to/core make
deps` uses a local checkout of rayforce in place of the pinned one.

| Target | What it does | Needs |
| --- | --- | --- |
| `make rayforce-pg` | builds the service into `build/` | OpenSSL |
| `make test` | unit tests of the library | |
| `make e2e` | `psql`, and clients written by hand, against the service | `psql`, `python3`, `openssl` |
| `make diff` | the same statements against a PostgreSQL; `PG_BIN` is its bin directory | `initdb`, `postgres`, `psql` |
| `make drivers` | the drivers and ORMs against the service; `PYTHON` is the python to use | `python3` with psycopg, sqlalchemy and django, `java`, `curl`, `go`, `node` and `npm`, `dotnet` |
| `make fuzz` | the message reader and the translator under libFuzzer, `FUZZ_SECONDS` each (60) | `FUZZ_CC`, a clang that has it |
| `make coverage` | all of the above but fuzz, counting the lines they run; fails under `COVERAGE_MIN` percent (90) | `clang`, `llvm-profdata`, `llvm-cov` |
| `make clean` | removes `build/` | |
| `make distclean` | removes `build/` and `deps/` | |

`make drivers` skips a driver that is not installed, unless `DRIVERS` names
it. `make coverage` removes `build/` first.

CI runs `test`, `e2e`, `diff` and `drivers` on Linux and macOS, each as
built and under the address and undefined-behaviour sanitizers, then `fuzz`
and `coverage` on Linux.

## Layout

| Path | What is there |
| --- | --- |
| `lib/rpg_wire` | the protocol's messages, read and written |
| `lib/rpg_types` | values of each type in text and binary, and the SQLSTATE of an error |
| `lib/rpg_sql` | SQL to Rayfall, on libpg_query |
| `lib/rpg_catalog` | the tables of `pg_catalog` and `information_schema` |
| `server/main.c` | the service |
| `test/` | unit tests, and the scripts behind each `make` target |
| `test/diff/` | statements that answer as PostgreSQL does, and those known not to |
| `test/drivers/` | the driver tests |
| `test/psql/` | what each version of `psql` asks of the catalog |
| `test/fuzz/` | the fuzzing targets |

## License

MIT
