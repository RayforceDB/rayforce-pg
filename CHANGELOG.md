# Changelog

All notable changes to rayforce-pg are documented in this file.

## **Unreleased**

### Bug fixes

- **`make` builds again when the compiler or its flags change.** `make test
  CFLAGS=-fsanitize=address` after a plain `make test` ran the binaries that
  were there, built without it.

## **`0.1.2`**

What writing the documentation found.

### Bug fixes

- **A timestamp out of range is refused as one** (SQLSTATE `22008`). It
  reached rayforce's parser and came back as a syntax error, `42601`.
- **There is no year 0**: `'0000-06-01'::date` was taken and shown as
  `0001-06-01 BC`; it is refused (`22007`).
- **`CREATE TABLE` under a name rayforce holds** is refused with `42710`
  and the plain message, not `22023` and the `domain:` of the Rayfall
  that refuses it.
- **`SHOW` is tagged `SHOW`**, not `SHOW 1`.

### Notes

- **This changelog begins**, and the documentation moves into `docs/`.
  Every pull request adds its entry here under **Unreleased**, or carries
  the `skip-changelog` label.

2026-12-07 | **[🔗 GitHub](https://github.com/RayforceDB/rayforce-pg/releases/tag/v0.1.2)**


## **`0.1.1`**

What a review of `0.1.0` found.

### Bug fixes

- **`CREATE TABLE` no longer takes a name rayforce holds for something
  else.** `CREATE TABLE type (a int)` took the function `type` from every
  client of the server, and `DROP TABLE` then deleted it. The name is looked
  up in rayforce when the statement runs and refused if it is held by what
  is no table.
- **A date whose month has no such day is refused** (SQLSTATE `22007`).
  `'2024-02-31'` was read, and stored, as the second of March.
- **A fraction inserted into a whole-number column is rounded**, as `UPDATE`
  and a cast round it; `INSERT` cut it off.
- **Describe of a statement after Bind.** The client was told `int8` and
  sent the four bytes of the result's own `int4`. The portal gives its rows
  as the types told.
- **A float parameter is one number.** The text `1-1` was written bare into
  the statement and worked out to 0.
- **`CREATE TABLE` makes a table in `public` alone.** `foo.bar` made `bar`,
  and `pg_catalog.zz` made `zz`; they are refused (`3F000`, `42501`).
- **`UPDATE ... SET x = NULL`, `CASE` without `ELSE` and `NULLIF`** work
  for `smallint` and `real`, where they were refused.
- **`SELECT 1e400` is refused where it is written** (`22003`); it failed in
  rayforce, which looked for a column named `inf`.

### Improvements

- **A Query of many statements is parsed once.** Each statement was
  translated from the text left, parsed again whole: 4000 `INSERT`s in one
  message took 163 seconds and take under one. The library gains
  `rpg_sql_parse`, `rpg_sql_count`, `rpg_sql_translate_at` and
  `rpg_sql_parsed_free`.
- **A client whose connection to rayforce is gone is let go** with `FATAL`
  `08006`. Its session stayed open and failed every statement, so a pool
  kept handing it out.
- **A client that asks and does not listen is read no further** once 1 MiB
  of answers wait for it. They were kept for it without end, to the memory
  of every client.

### Notes

- `sum()` of no rows, or of NULLs alone, is 0, and one half rounds to the
  even neighbour (2.5 into an `int` is 2, where PostgreSQL's `numeric`
  gives 3). Neither is changed; both are now in the README.

2026-12-07 | **[🔗 GitHub](https://github.com/RayforceDB/rayforce-pg/releases/tag/v0.1.1)**


## **`0.1.0`**

The first preview: PostgreSQL clients read and write the tables of a
rayforce server, a statement at a time. Built against Rayforce C core
`v3.5.0` and libpg_query `17-6.2.5`.

### New Features

- **The protocol.** Simple and extended query, prepared statements,
  parameters and results in text or binary, rows fetched a few at a time,
  cleartext passwords checked by rayforce, TLS 1.2 and later.
- **SQL translated to Rayfall.** `SELECT` with `WHERE`, `GROUP BY`,
  `HAVING`, `ORDER BY`, `DISTINCT`, `LIMIT` and `OFFSET`; joins on an
  equality of columns; a subquery in `FROM`, `WITH`, `UNION ALL`;
  `INSERT`, `UPDATE` and `DELETE` with `RETURNING`; `CREATE TABLE` and
  `DROP TABLE`. What cannot be run is refused with SQLSTATE `0A000`, naming
  the construct.
- **The catalog.** `pg_catalog` and `information_schema` describe
  rayforce's tables: enough for `psql` 15 to 19 (`\d`, `\dt`, `\dn`, `\l`,
  `\df`, `\du` and the `+` forms), for pgjdbc's metadata (`getTables`,
  `getColumns`, `getTypeInfo` and the rest), and for what Metabase and
  DBeaver ask to connect and list tables.
- **Drivers and ORMs, tested in CI**: psycopg 3, pgjdbc, pgx,
  node-postgres, Npgsql, SQLAlchemy, Django and Prisma, each in autocommit.
- **`rayforce-pg -V`** tells the version.

### Notes

- **There are no transactions**: `BEGIN`, `COMMIT` and `ROLLBACK` are
  errors, and a client must be in autocommit.
- **One process, one thread**: a statement being run holds every other
  client until it ends, and a CancelRequest is not acted on. At most 256
  clients at once; one more is told so (`53300`).
- **NULL is rayforce's**: it equals itself, an empty string is NULL, and
  the uuid of all zeros is a uuid's NULL. The README lists each place the
  answers differ from PostgreSQL's.
- The tests compare 155 statements with PostgreSQL 17, cover 94% of the
  lines, and fuzz the message reader and the translator.

2026-12-07 | **[🔗 GitHub](https://github.com/RayforceDB/rayforce-pg/releases/tag/v0.1.0)**
