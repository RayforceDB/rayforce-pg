# rayforce-pg

[![tests](https://github.com/RayforceDB/rayforce-pg/actions/workflows/ci.yml/badge.svg?branch=dev)](https://github.com/RayforceDB/rayforce-pg/actions/workflows/ci.yml?query=branch%3Adev)

PostgreSQL wire protocol for [RayforceDB](https://github.com/RayforceDB/rayforce).

RayforceDB is a columnar engine. It has its own query language, Rayfall, and
no SQL. rayforce-pg sits in front of a rayforce server and lets PostgreSQL
clients talk to it: `psql`, drivers, ORMs and BI tools. It translates their
SQL to Rayfall and sends the results back in the PostgreSQL format.

It is not a PostgreSQL. Where it behaves differently, this page and the
[documentation](docs/README.md) say so.

There are two parts:

- **A C17 library** in `lib/`: the protocol messages, the text and binary
  form of each type, the SQL-to-Rayfall translator, and the `pg_catalog` and
  `information_schema` tables.
- **A service**, `rayforce-pg`: it accepts PostgreSQL clients and talks to a
  rayforce server over rayforce's IPC.

## Status

This is a preview, version 0.2. It is good for reading tables and for simple
writes, one statement at a time.

The three limits to know first:

- **Nothing is undone.** `BEGIN` and `COMMIT` are accepted, but every
  statement takes effect when it runs. A `ROLLBACK` after a write is an
  error, and the write stays.
- **One thread.** While one statement runs, every other client waits.
- **No cancel.** A CancelRequest is ignored. A statement that has started
  runs to the end, unless the `-s` time limit stops it.

The full list is in [What does not work yet](#what-does-not-work-yet).

More to read:

- [Documentation](docs/README.md): every topic below in detail, with examples.
- [Changelog](CHANGELOG.md): what changed in each version.

## Run

You need a C17 compiler, `make`, `git` and OpenSSL, on Linux or macOS.

Build the service and a rayforce server to try it with:

```sh
make rayforce-pg deps/rayforce/rayforce
```

Start the rayforce server with the password `secret`:

```sh
deps/rayforce/rayforce --port 127.0.0.1:7701 -u secret
```

In a second terminal, start the service. PostgreSQL clients connect to port
5433:

```sh
build/rayforce-pg -l 5433 7701
```

In a third terminal, connect:

```sh
psql "host=127.0.0.1 port=5433 user=me password=secret"
```

```sql
CREATE TABLE trades (id int, sym text, qty bigint, px float8, day date);
INSERT INTO trades VALUES (1, 'AAPL', 100, 1.5, '2026-07-10'), (2, 'GOOG', 200, 2.25, '2026-07-11');
SELECT sym, sum(qty), avg(px) FROM trades GROUP BY sym ORDER BY sym;
\d trades
```

### Options

```
usage: rayforce-pg [-l [HOST:]PORT] [-c CERT -k KEY [-r]] [-t SECONDS] [-s SECONDS]
                   [-i SECONDS] [-m MEGABYTES] [HOST:]PORT
       rayforce-pg -V
```

| Option | Meaning | Default |
| --- | --- | --- |
| `-l [HOST:]PORT` | address to listen on for PostgreSQL clients | `127.0.0.1:5432` |
| `-c CERT -k KEY` | offer TLS with this certificate chain and key (PEM). TLS 1.2 or newer | no TLS |
| `-r` | refuse clients that do not use TLS | TLS is offered but not required |
| `-t SECONDS` | time a client has to log in | `60` |
| `-s SECONDS` | time limit for one statement | `0`: no limit |
| `-i SECONDS` | time a client may stay idle | `0`: no limit |
| `-m MEGABYTES` | largest message accepted from a client, 1 to 256 | `256` |
| `-V` | print the version and exit | |
| `[HOST:]PORT` | address of the rayforce server | host `127.0.0.1` |

### How it behaves

- **Login.** Each client gets its own IPC connection to rayforce, opened
  with the client's user name and password. rayforce checks them. If
  rayforce was started without a password, none is asked for.
- **Passwords and TLS.** The password is sent as plain text. Start the
  service with `-c` and `-k` so clients can use TLS (`sslmode=require`).
  Without TLS the password travels unencrypted.
- **Database name.** It is ignored.
- **Tables.** Every global table of the rayforce server appears in the
  schema `public`.
- **Names.** An unquoted name matches a table or column in any letter case,
  as long as exactly one matches. Result columns are named as the table
  spells them, so use an alias when your code depends on the name.
- **Identity.** The service reports itself as PostgreSQL 17.0 with the time
  zone UTC.

## Connecting

All of these are tested in CI. Metabase is the exception: its statements
are recorded and replayed. The settings come from the tests in
`test/drivers/`.

| Client | Settings it needs |
| --- | --- |
| `psql` 15 to 19 | none |
| psycopg 3 | none |
| SQLAlchemy 2, over psycopg 3 | `use_native_hstore=False` |
| Django, over psycopg 3 | `USE_TZ = False`, `TIME_ZONE = "UTC"`, `"DISABLE_SERVER_SIDE_CURSORS": True`, models with `managed = False`, no migrations |
| pgjdbc 42.7 | none |
| pgx 5 | none |
| node-postgres 8 | none |
| Prisma 6 | models written by hand in `schema.prisma`, no migrations |
| Npgsql 9 | `Server Compatibility Mode=NoTypeLoading` |
| Metabase 0.65 | none to connect. See [Clients and tools](#clients-and-tools) for what is not checked |

**Transactions.** A driver that opens a transaction on its own works
without settings. Autocommit is still the simplest mode: it saves a `BEGIN`
and a `COMMIT` around each statement, and nothing can be rolled back
anyway. See [Transactions](#transactions).

**ORMs.** Create the tables yourself with plain `CREATE TABLE`. Tables an
ORM creates have keys and `NOT NULL`, which are refused.

**TLS.** Without `-c` and `-k` the service declines TLS:

- A client that falls back to plain text connects. libpq and pgjdbc do this
  by default (`sslmode=prefer`).
- A client that insists on TLS does not connect.
- The driver tests for pgx, node-postgres, Prisma and Npgsql use
  `sslmode=disable` (Npgsql: `SSL Mode=Disable`).
- With a certificate, `psql` is tested with `sslmode=verify-ca`.

[docs/clients.md](docs/clients.md) has a working snippet for each client.

## What works

Every item here is covered by a test.

### Protocol

- Simple and extended query protocol.
- Several statements in one query.
- Prepared statements.
- Parameters and results in text or binary.
- Fetching rows a few at a time.

### Queries

| Area | Supported |
| --- | --- |
| Clauses | `WHERE`, `GROUP BY`, `HAVING`, `ORDER BY`, `DISTINCT`, `LIMIT`, `OFFSET` |
| Aggregates | `count`, `sum`, `avg`, `min`, `max`, `count(DISTINCT x)` |
| Joins | `JOIN`, `LEFT`, `RIGHT` and `FULL JOIN` on columns that are equal; two tables in `FROM` joined in `WHERE` |
| Subqueries | in `FROM`; `WITH`; `IN (SELECT ...)`; `EXISTS (SELECT ...)`; a subquery used as a single value |
| Set operations | `UNION ALL`, sorted and limited as one result. Columns must have the same type, except that numbers (`integer`, `bigint`, `double precision`) are widened to match |
| Operators | comparison, arithmetic, `%`, `\|\|`, `AND`, `OR`, `NOT`, `BETWEEN`, `IS NULL`, `IS TRUE`, `CASE`, `CAST`, `coalesce`, `nullif` |
| Lists | `IN (...)`, `= ANY (ARRAY[...])`, and `= ANY($1)` with an array parameter, which is how psycopg, pgx and node-postgres send a list |
| Patterns | `LIKE`, `ILIKE`, `~`, `!~`. See the rules below |
| Text functions | `upper`, `lower`, `trim`, `substr`, `replace`, `octet_length`, `format()` with `%s` and `%%` |
| Number functions | `abs`, `floor`, `ceil`, `round`, `sqrt` |
| Dates and times | `now()`, `current_date`, `current_timestamp`, `date_trunc`, `extract`, `date_part`, `to_timestamp`; adding an interval to, or subtracting it from, a timestamp, a date or a time |

Pattern rules:

- A `LIKE` or `ILIKE` pattern can be a constant, a parameter, or constants
  and parameters joined with `||`, such as `'%' || $1 || '%'`.
- A `~` or `!~` pattern can be a constant or a parameter. It can contain
  literal text, `.`, `.*`, the anchors `^` and `$`, and alternatives
  separated by `|`, such as `'^A|OG$'` or `'^(a|b)$'`.

Date and time rules:

- The clock is UTC.
- The clock is read once per statement, so every `now()` in a statement
  returns the same instant.
- Intervals of months or years are refused. Weeks and smaller units work.

### Writes

- `CREATE TABLE` with columns and their types, and `IF NOT EXISTS`.
- `DROP TABLE`, and `IF EXISTS`.
- `INSERT ... VALUES` with constants and parameters.
- `UPDATE` and `DELETE`.
- `RETURNING` on all three. `INSERT` returns the rows as written, `UPDATE`
  the rows after the change, `DELETE` the rows as they were.

### Transactions

rayforce has no transactions, so nothing can be undone. The service
accepts the statements and keeps track of the client's transaction state,
so that drivers and tools which open a transaction on their own work.

- `BEGIN`, `START TRANSACTION`, `COMMIT`, `END`, `ROLLBACK` and `ABORT`
  are accepted.
- Reads behave as in PostgreSQL's default level, `READ COMMITTED`: each
  statement sees the data as it is when the statement runs.
- Writes take effect at once and are visible to every client before
  `COMMIT`.
- `ROLLBACK` works when the transaction wrote nothing. After a write it is
  an error (SQLSTATE `0A000`): the transaction ends and the write stays.
- After an error inside a transaction, every statement is refused with
  SQLSTATE `25P02` until `COMMIT` or `ROLLBACK`, as in PostgreSQL.
- `BEGIN READ ONLY` refuses writes with SQLSTATE `25006`.
- `DISCARD ALL`, which connection pools send to reset a connection, is
  accepted.

### Session

- `SHOW`, `current_setting()`, `DEALLOCATE`.
- `SET` and `RESET` are accepted when they change nothing: for
  `application_name`, for a setting that already has that value, and for
  the isolation levels `READ COMMITTED` and `READ UNCOMMITTED`.
- `version()`, `current_database()`, `current_schema()`, `CURRENT_CATALOG`
  and `CURRENT_SCHEMA`. The database is `rayforce` and the schema is
  `public`.
- `current_user`, `session_user`, `user` and `current_role` are always
  `rayforce`, whoever logged in. There is one role.
- `has_table_privilege()` and similar functions return true: a connected
  client can do everything.
- `obj_description()` and `col_description()` return NULL: there are no
  comments.

### Catalog

- Tables with rows: `pg_namespace`, `pg_class`, `pg_attribute`, `pg_type`,
  `pg_am`, `pg_database`, `pg_roles`, `pg_tables`, `pg_settings`, and
  `tables`, `columns` and `schemata` in `information_schema`.
- About twenty more tables exist and are always empty. They cover things
  rayforce does not have: constraints, indexes, triggers, views and so on.

Details are in [docs/catalog.md](docs/catalog.md).

### Clients and tools

| Client | What works |
| --- | --- |
| `psql` | `\d`, `\dt`, `\dn`, `\l`, `\d table`, `\df`, `\d+`, `\dt+` and `\d+ table` for versions 15 to 19; `\du` for 16 to 19 |
| psycopg 3, pgjdbc, pgx, node-postgres, Npgsql | parameters, prepared statements and all the types below; the connection pools of node-postgres and Npgsql |
| pgjdbc metadata | `getTables`, `getColumns`, `getSchemas`, `getCatalogs`, `getTableTypes`, `getTypeInfo`; the lists of keys and indexes are empty |
| SQLAlchemy, Django, Prisma | read, filter, group, insert, update and delete; their own transactions (`Session.commit()`, `atomic()`, `$transaction`, `createMany`, `updateMany`); subqueries such as a queryset inside a filter, `Exists(OuterRef(...))` and `.exists()` |
| Metabase | connects, lists tables, runs SQL |
| DBeaver | the statements its PostgreSQL plugin sends to connect and to list databases, schemas, tables, columns, types and roles |

Known gaps:

- **SQLAlchemy:** `create_all` and the inspector's `get_columns` are refused.
- **Django:** `bulk_create` and `atomic()` inside `atomic()` are refused.
  An `atomic()` block that raises after a write does not take the write
  back, and Django reports only the block's own exception.
- **Prisma:** when `createMany`, `updateMany` or a `$transaction` fails
  after a write, the write stays.
- **Metabase:** it reads a table's columns inside `BEGIN READ ONLY`, which
  is accepted now. Whether its query builder then shows the columns has
  not been checked with Metabase itself.
- **DBeaver:** the application itself has not been tried. The statements
  were taken from the plugin's source (DBeaver 26.3) and are replayed.

The recorded statements are in `test/psql/` and `test/clients/`.

### Types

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
| `TIMESPAN` | `interval`, from weeks down to microseconds. Months and years are refused |
| `GUID` | `uuid` |

A column of any other type shows in the catalog as `unknown`. Selecting it
is an error, and so is an `INSERT` into its table.

### Errors

An error from rayforce is reported with the closest SQLSTATE:

| rayforce error | SQLSTATE |
| --- | --- |
| `type` | `42804` |
| `domain` | `22023` |
| `name` | `42704` |
| `nyi` | `0A000` |
| anything else | `XX000` |

## What does not work yet

SQL is parsed by PostgreSQL's own parser, so every statement PostgreSQL
accepts is understood. A statement rayforce-pg cannot run is refused with
SQLSTATE `0A000` and a message that names the unsupported part.

### Transactions

- Nothing is undone: `ROLLBACK` after a write is an error, and the write
  stays. Code that relies on rollback to take back changes is not served.
- No `SAVEPOINT`, so no transaction inside a transaction.
- No `REPEATABLE READ` or `SERIALIZABLE`, in `BEGIN` or in `SET`.
- No `COMMIT AND CHAIN` and no `PREPARE TRANSACTION`.
- Portals (cursors) do not survive from one Sync to the next, even inside
  a transaction.

### Queries

- No window functions.
- No `UNION` (only `UNION ALL`), `INTERSECT` or `EXCEPT`.
- No `CROSS JOIN`, `NATURAL JOIN` or `JOIN ... USING`.
- No `WITH RECURSIVE`, `LATERAL`, `DISTINCT ON` or `FOR UPDATE`.
- A join needs a condition that two columns, one from each side, are
  equal. An outer join can have no other condition.
- `FROM` lists at most two tables. Use `JOIN` for more.
- One statement reads either the catalog or rayforce's tables, not both.
- A subquery inside an expression can refer to a column of the outer query
  in one way only: in its `WHERE`, as equal to one of its own columns. This
  is not allowed in the columns of a grouped query, in `UPDATE` or in
  `DELETE`.
- `NOT IN` with a subquery treats a NULL from the subquery as an ordinary
  value.

### ORDER BY

`ORDER BY` accepts:

- anything in the select list;
- a column of the table, when the query has no `GROUP BY` and no
  `DISTINCT`;
- a group key or an aggregate, when the query is grouped.

Other expressions are refused. `NULLS FIRST` and `NULLS LAST` are refused
when they would change the order.

### Writes

- No `INSERT ... SELECT`, `ON CONFLICT`, `UPDATE ... FROM` or
  `DELETE ... USING`.
- `INSERT` takes constants, parameters and the current time, not other
  expressions.
- `INSERT ... RETURNING` returns columns, not expressions.
- `UPDATE ... RETURNING` cannot set a column that its `WHERE` uses.
- `CREATE TABLE` takes no constraints, no defaults and no temporary
  tables.
- Table and column names are ASCII letters, digits and `_`, in the schema
  `public`. Names rayforce uses itself, such as `count` and `type`, are
  refused.
- Only tables can be created or dropped.
- In a table with a column named `max`, `min`, `if`, `or`, `and`, `not`,
  `abs`, `as` or `raise`, a computed value that must be range-checked is
  refused, for example `SET v = v + 1` on an `integer` column. Constants
  that fit are accepted.

### Functions and patterns

- Functions not listed under [What works](#what-works) are refused,
  including `length()`.
- `substr` needs a constant start position and a count.
- `format()` supports only `%s`, with text.
- No `~*`.
- A regular expression cannot contain brackets, character classes or
  repetition other than `.*`.
- `timestamp(p)` with fewer than six digits and `time(p)` with fewer than
  three are refused.

### Other statements

- No `COPY`.
- No `LISTEN` or `NOTIFY`.
- No `SET` that would change a setting.

### The service

- **One process, one thread.** A running statement blocks every client
  until it ends. CancelRequest is ignored.
- **Statement time limit.** With `-s`, a statement that runs too long is
  stopped: rayforce is told to stop, and the client is disconnected with
  SQLSTATE `57014` and must reconnect. A catalog statement is stopped with
  the same SQLSTATE, and its client stays connected.
- **Clients.** At most 256 at once. The next one is refused with SQLSTATE
  `53300`.
- **Logins.** At most 64 clients can be in the middle of logging in. When
  one more arrives, the one that has waited longest is disconnected.
- **File descriptors.** Each client uses two. For 256 clients, raise
  `ulimit -n` above the macOS default of 256.
- **Memory.** A whole result is held in memory while it is sent. A million
  rows of four columns take about 100 MB.

### Statement size

| Limit | SQLSTATE |
| --- | --- |
| an expression nested more than 400 deep | `54001` |
| more than 3000 tokens with no comma between them | `54001` |
| brackets nested more than 200 deep | `54001` |
| more than 200 `UNION`s in one statement | `54001` |
| a result or a table with more than 1600 columns | `54011` |

## Where it differs from PostgreSQL

These answers differ from PostgreSQL's because of how rayforce works, not
by mistake. `test/diff/divergent.sql` has a statement for each, and
[docs/differences.md](docs/differences.md) shows both answers side by side.

### NULL

- NULL is an ordinary value. It equals itself, is less than every other
  value, sorts first, and is counted by `count(x)`.
- So `v IN (10, NULL)` finds the rows where `v` is NULL, `NOT (v > 0)` is
  true for them, and `NULL || 'x'` is `x`.
- `sum()` of no rows, or of only NULLs, is 0.
- An empty string is NULL.
- `bool` has no NULL. An `INSERT` that gives a `bool` column NULL, or
  leaves the column out, is refused. In an outer join, a `bool` from the
  side with no matching row is `false`.
- The all-zero uuid is the NULL of `uuid`. It is refused as a constant
  (SQLSTATE `22003`).
- The smallest value of each integer type is that type's NULL. It is
  refused as a constant too.

### Numbers

- Integer overflow is not an error. Sums of `int2` and `int4` are `int8`.
  An `int8` that overflows becomes NULL.
- Division by zero is NULL.
- A number with a decimal point is `float8`. There is no `numeric`.
- Rounding to a whole number sends a half to the nearest even number: 2.5
  becomes 2, where PostgreSQL's `numeric` gives 3. This applies to a cast
  and to an insert into an integer column.
- `NaN` and `Infinity` are refused.

### Text

- Text is counted and compared in bytes. `substr` and the `_` in `LIKE`
  count bytes, not characters.
- `upper()` and `lower()` change only ASCII letters.

### Dates and times

- `time` is kept to the millisecond.
- `timestamp` covers the years 1708 to 2292.
- `date` starts at year 1.
- A constant outside these ranges is refused. A computed value is not
  checked: a timestamp moved past its range wraps around to the other end
  without an error.

## Build and test

The first build downloads and builds the pinned dependencies into `deps/`:
rayforce `v3.5.0` and libpg_query `17-6.2.5`.

To use a local checkout of rayforce instead of the pinned one:

```sh
RAYFORCE_LOCAL_PATH=/path/to/core make deps
```

| Target | What it does | Needs |
| --- | --- | --- |
| `make rayforce-pg` | builds the service into `build/` | OpenSSL |
| `make test` | runs the library's unit tests | |
| `make e2e` | runs `psql` and hand-written clients against the service | `psql`, `python3`, `openssl` |
| `make diff` | runs the same statements against a real PostgreSQL. `PG_BIN` is its bin directory | `initdb`, `postgres`, `psql` |
| `make drivers` | runs the drivers and ORMs against the service. `PYTHON` is the python to use | `python3` with psycopg, sqlalchemy and django, `java`, `curl`, `go`, `node` and `npm`, `dotnet` |
| `make fuzz` | fuzzes the message reader and the translator with libFuzzer, `FUZZ_SECONDS` each (default 60) | `FUZZ_CC`, a clang with libFuzzer |
| `make coverage` | runs everything above except fuzz and measures line coverage. Fails below `COVERAGE_MIN` percent (default 90) | `clang`, `llvm-profdata`, `llvm-cov` |
| `make clean` | removes `build/` | |
| `make distclean` | removes `build/` and `deps/` | |

Notes:

- `make drivers` skips a driver that is not installed, unless `DRIVERS`
  names it.
- `make coverage` removes `build/` first.
- CI runs `test`, `e2e`, `diff` and `drivers` on Linux and macOS, as a
  normal build and under the address and undefined-behaviour sanitizers.
  It then runs `fuzz` and `coverage` on Linux.

[docs/development.md](docs/development.md) explains the test suites and how
to add to them.

## Layout

| Path | Contents |
| --- | --- |
| `lib/rpg_wire` | reading and writing the protocol messages |
| `lib/rpg_types` | the text and binary form of each type, and the SQLSTATE of an error |
| `lib/rpg_sql` | SQL to Rayfall, built on libpg_query |
| `lib/rpg_catalog` | the `pg_catalog` and `information_schema` tables |
| `server/main.c` | the service |
| `test/` | unit tests and the scripts behind each `make` target |
| `test/diff/` | statements that answer as PostgreSQL does, and those known not to |
| `test/drivers/` | the driver tests |
| `test/psql/` | what each version of `psql` asks the catalog |
| `test/clients/` | what other clients send when they connect: Metabase, DBeaver |
| `test/fuzz/` | the fuzzing targets |

## License

MIT
