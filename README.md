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

This is a preview, 0.1. It is fit for reading tables and for simple writes,
a statement at a time: `psql`, drivers and ORMs in autocommit, a BI tool
that sends SQL. Its main limits:

- There are no transactions. `BEGIN`, `COMMIT` and `ROLLBACK` are errors,
  and a client must be in autocommit.
- There is one thread: a statement being run holds every other client until
  it ends.
- A CancelRequest is not acted on: a statement that has begun runs to its
  end.

[Connecting](#connecting) has the setting each tested client needs;
[What does not work yet](#what-does-not-work-yet) has the rest.

The [documentation](docs/README.md) explains each of these at length, with
examples; the [changelog](CHANGELOG.md) tells what each version changed.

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
usage: rayforce-pg [-l [HOST:]PORT] [-c CERT -k KEY [-r]] [-t SECONDS] [-s SECONDS]
                   [-i SECONDS] [-m MEGABYTES] [HOST:]PORT
       rayforce-pg -V
```

| Option | Meaning | Default |
| --- | --- | --- |
| `-l [HOST:]PORT` | where to listen for PostgreSQL clients | `127.0.0.1:5432` |
| `-c CERT -k KEY` | offer TLS with this certificate chain and key (PEM); TLS 1.2 at least | no TLS |
| `-r` | refuse a client that does not use TLS | TLS is offered, not required |
| `-t SECONDS` | how long a client has to log in | `60` |
| `-s SECONDS` | how long a statement may take | `0`: any time |
| `-i SECONDS` | how long a client may send and take nothing | `0`: any time |
| `-m MEGABYTES` | the largest message taken from a client, 1 to 256 | `256` |
| `-V` | tell the version and leave | |
| `[HOST:]PORT` | the rayforce server | host `127.0.0.1` |

Each client gets its own IPC connection to rayforce, opened with the
client's user name and password: it is rayforce that checks them, and a
rayforce started with no password asks for none. The password is asked for
in the clear; with `-c` and `-k` a client can have TLS (`sslmode=require`),
without them it travels as it is. The database name is not looked at.

Every global table of the rayforce server is a table of the schema
`public`. A name written without quotes matches a table or column of any
case when exactly one does; a column of a result is named as the table has
it, so an alias is the name to count on. The service reports itself as
PostgreSQL 17.0, and its time zone as UTC.

## Connecting

Each of these is tested in CI, but Metabase, whose statements are replayed.
The settings are those of the tests in `test/drivers/`.

| Client | What it needs |
| --- | --- |
| `psql` 15 to 19 | nothing |
| psycopg 3 | `autocommit=True` |
| SQLAlchemy 2, over psycopg 3 | `isolation_level="AUTOCOMMIT"`, `connect_args={"autocommit": True}` and `use_native_hstore=False` |
| Django, over psycopg 3 | autocommit, which is its default; `USE_TZ = False`, `TIME_ZONE = "UTC"`, `"DISABLE_SERVER_SIDE_CURSORS": True`; models with `managed = False`, and no migrations |
| pgjdbc 42.7 | nothing: it is in autocommit by default |
| pgx 5 | nothing |
| node-postgres 8 | nothing |
| Prisma 6 | models written by hand in `schema.prisma`, and no migrations |
| Npgsql 9 | `Server Compatibility Mode=NoTypeLoading` |
| Metabase 0.65 | nothing to connect; see below for what it cannot do |

An ORM works over tables made by plain DDL: what it would create by itself
has keys and `NOT NULL`, which are refused, and a migration runs in a
transaction.

Without `-c` and `-k` the service declines TLS. A client that then goes on
in the clear connects, as libpq and pgjdbc do by default
(`sslmode=prefer`); one that insists on TLS does not. The driver tests of
pgx, node-postgres, Prisma and Npgsql run with `sslmode=disable` (Npgsql:
`SSL Mode=Disable`). With a certificate, `psql` is tested with
`sslmode=verify-ca`.

## What works

Each of these is run by a test.

- Simple and extended protocol: several statements in one query, prepared
  statements, parameters and results in text or binary, rows fetched a few
  at a time.
- `SELECT` with `WHERE`, `GROUP BY`, `HAVING`, `ORDER BY`, `DISTINCT`,
  `LIMIT` and `OFFSET`, either without the other; `count`, `sum`, `avg`,
  `min`, `max` and `count(DISTINCT x)`.
- `JOIN`, `LEFT`, `RIGHT` and `FULL JOIN` on an equality of columns, and two
  tables in `FROM` joined by `WHERE`; a subquery in `FROM`; `WITH`;
  `IN (SELECT ...)`, `EXISTS (SELECT ...)` and a subquery for its value;
  `UNION ALL` of columns of the same types, sorted and cut as one.
- Comparison and arithmetic, `%`, `||`, `AND`, `OR`, `NOT`, `LIKE`, `ILIKE`,
  `IN (...)`, `= ANY (ARRAY[...])`, `BETWEEN`, `IS NULL`, `IS TRUE`, `CASE`,
  `CAST`, `coalesce`, `nullif`.
- `~` and `!~` with a pattern of literal text, `.` and `.*`, anchored by `^`
  and `$` or not; or several such apart by `|`, as `'^A|OG$'` and
  `'^(a|b)$'`.
- `upper`, `lower`, `trim`, `substr`, `replace`, `octet_length`, `abs`,
  `floor`, `ceil`, `round`, `sqrt`; `format()` of text, with `%s` and `%%`.
- `now()`, `current_date`, `current_timestamp`; `interval '1 day'` added
  to and taken from a timestamp, a date and a time; `date_trunc`,
  `extract`, `date_part`, `to_timestamp`. The clock is UTC, and an
  interval of months or years is refused.
- `CREATE TABLE` of columns and their types, with `IF NOT EXISTS`; `DROP
  TABLE`, with `IF EXISTS`; `INSERT ... VALUES` of constants and
  parameters; `UPDATE`; `DELETE`.
- `RETURNING` on each of the three: an `INSERT` returns the rows as it wrote
  them, an `UPDATE` as they are after it, a `DELETE` as they were.
- `SHOW`, `current_setting()`, `DEALLOCATE`; a `SET` or `RESET` that
  changes nothing: of `application_name`, of a setting to the value it has,
  of an isolation level, any.
- `version()`, `current_database()`, `current_schema()`, `CURRENT_CATALOG`
  and `CURRENT_SCHEMA`: the database is `rayforce`, the schema `public`.
  `current_user`, `session_user`, `user` and `current_role` are
  `rayforce`, the one role, whoever has logged in.
  `has_table_privilege()` and its kin are true, for nothing is withheld
  from one who has connected; `obj_description()` and `col_description()`
  are NULL, for nothing has a comment.
- The catalog: `pg_namespace`, `pg_class`, `pg_attribute`, `pg_type`,
  `pg_am`, `pg_database`, `pg_roles`, `pg_tables`, `pg_settings`, and
  `tables`, `columns` and `schemata` of `information_schema`. Some twenty
  more are there and always empty, for what rayforce has none of:
  constraints, indexes, triggers, views and the like.
- `psql`: `\d`, `\dt`, `\dn`, `\l`, `\d table`, `\df`, and `\d+`, `\dt+`
  and `\d+ table`, as `psql` 15 to 19 each send them; `\du` as 16 to 19
  do. What they send is kept in `test/psql/` and replayed.
- Drivers: psycopg 3, pgjdbc, pgx, node-postgres and Npgsql, each with
  parameters, prepared statements and the types below; the pools of
  node-postgres and Npgsql. Of pgjdbc's metadata: `getTables`,
  `getColumns`, `getSchemas`, `getCatalogs`, `getTableTypes`,
  `getTypeInfo`, and the lists of keys and indexes, which are empty.
- ORMs: SQLAlchemy, Django and Prisma read, filter, group, insert, update
  and delete objects one at a time; Prisma's `create`, `update` and
  `delete` read the row back by `RETURNING`; a queryset inside a filter,
  `Exists(OuterRef(...))` and `.exists()` are subqueries, and answered.
  Refused: SQLAlchemy's `create_all` and its inspector's `get_columns`;
  Django's `bulk_create`,
  `atomic()` and the `delete()` of a queryset; Prisma's `createMany`,
  `updateMany` and a `$transaction` of more than one query.
- Metabase connects, lists the tables and runs SQL. It reads the columns of
  a table inside `BEGIN READ ONLY`, which is an error, so it learns of
  none and its query builder has none to offer. What it sends is kept in
  `test/clients/` and replayed, the statements of that transaction outside
  one.
- DBeaver: what its PostgreSQL plugin asks to connect and to show the
  databases, schemas, tables, columns, types and roles is answered. The
  statements are put together from the plugin (DBeaver 26.3) and replayed;
  the application itself has not been tried.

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
| `TIMESPAN` | `interval`, of weeks down to microseconds: one of months or years is refused |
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
  driver that opens a transaction by itself must be set to autocommit; see
  [Connecting](#connecting).
- No window functions.
- A subquery in an expression may name a column of the query around it
  only as equal to one of its own, in its `WHERE`, and not in a grouped
  query's columns, `UPDATE` or `DELETE`. `NOT IN` takes a NULL of the
  subquery for a value like another.
- No `UNION` but `UNION ALL`, no `INTERSECT` or `EXCEPT`, no `CROSS JOIN`,
  `NATURAL JOIN` or `JOIN ... USING`, no `WITH RECURSIVE`, `LATERAL`,
  `DISTINCT ON` or `FOR UPDATE`. A join needs an equality between columns
  of its sides, and an outer join no other condition between them. `FROM`
  takes two items at most; more are joined with `JOIN`.
- A statement reads the catalog or the tables of rayforce, not both.
- `ORDER BY` takes what is in the select list, a column of the table when
  the query is neither grouped nor `DISTINCT`, and a group key or an
  aggregate of a grouped one; any other expression is refused. So are
  `NULLS FIRST` and `NULLS LAST` where they change the order.
- No `INSERT ... SELECT`, `ON CONFLICT`, `UPDATE ... FROM` or
  `DELETE ... USING`. `INSERT` takes constants and the time it is, not
  other expressions, and returns columns, not expressions; an `UPDATE` with `RETURNING` may not
  set a column its `WHERE` names.
- `CREATE TABLE` takes no constraint, default, or temporary table, and
  names of ASCII letters, digits and `_` alone, in `public`, and not a
  name rayforce holds for something else (`count`, `type`); nothing but a
  table is created or dropped.
- No `COPY`, no `LISTEN` and `NOTIFY`, no `SET` that would change
  something.
- Functions other than those above are refused, `length()` among them.
  `substr` takes a constant to start from, and a count. `format()` takes
  `%s` alone, of text.
- `LIKE` and `~` take a pattern that is a constant or a parameter. There is
  no `~*`, and a regular expression has no brackets, classes or
  repetition but `.*`.
- One process, one thread: a statement being run holds every client until
  it ends, and a CancelRequest is not acted on. `-s` gives a statement a
  time it may take: when it is up rayforce is told to stop, and the client
  is let go (SQLSTATE `57014`) to connect anew. At most 256 clients at
  once; one more is told there are too many (SQLSTATE `53300`). Of them 64
  may be yet to log in: one more, and the one that has waited longest is
  let go. Each
  client takes two file descriptors, so 256 of them need `ulimit -n` over
  the 256 that macOS gives by default.
- The service keeps a whole result in memory while it sends it: a million
  rows of four columns take some 100 MB.
- An expression nested more than 400 deep, of more than 3000 tokens with
  no comma between them, of brackets more than 200 deep or of more than
  200 `UNION`s is refused with SQLSTATE `54001`; a result or a table of
  more than 1600 columns with `54011`.

## Where it differs from PostgreSQL

Where an answer differs from PostgreSQL's, by rayforce's nature and not by
mistake; `test/diff/divergent.sql` has a statement for each:

- NULL is a value like another: it equals itself, is less than any other,
  sorts first and is counted by `count(x)`. So `v IN (10, NULL)` finds the
  rows where `v` is NULL, `NOT (v > 0)` holds for them, and `NULL || 'x'`
  is `x`. `sum()` of no rows, or of
  NULLs alone, is 0.
- An empty string is NULL. `bool` has no NULL: an `INSERT` that gives a
  `bool` column a NULL, or leaves the column out, is refused, and a `bool`
  of the side of an outer join that has no row is `false`.
- Text is counted and compared in bytes: `substr` and the `_` of `LIKE`
  count bytes, not characters.
- The uuid of all zeros is a uuid's NULL: NULL is stored as it, and that
  uuid is refused as a constant (SQLSTATE `22003`), as the least value of
  each integer type is.
- Integers do not overflow into an error: sums of `int2` and `int4` are an
  `int8`, `int8` runs into NULL. The least value of each integer type is its
  NULL, and is refused as a constant.
- Division by zero is NULL.
- A number with a decimal point is `float8`: there is no `numeric`. Made
  whole by a cast, or by the column it is inserted into, one half goes to
  the even neighbour: 2.5 is 2, where PostgreSQL's `numeric` gives 3.
- `time` is kept to the millisecond, `timestamp` between the years 1708 and
  2292, `date` from the year 1; a constant outside these is refused.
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
| `test/clients/` | what other clients ask to begin with: Metabase, DBeaver |
| `test/fuzz/` | the fuzzing targets |

## License

MIT
