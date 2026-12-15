# Changelog

All notable changes to rayforce-pg are documented in this file.

## **Unreleased**

### New features

- **`BEGIN`, `COMMIT` and `ROLLBACK` are answered.** They were errors, and
  a driver that opens a transaction by itself had to be set to
  autocommit. rayforce has no transactions, so nothing is undone: the
  service keeps where the client's transaction stands and tells it as
  PostgreSQL does. Reading is as at `READ COMMITTED`. What is written is
  there at once; a `ROLLBACK` after a write is an error (`0A000`), and
  what was written stays. After an error every statement is refused
  (`25P02`) until the transaction is ended. `BEGIN READ ONLY` refuses a
  write (`25006`). Refused still: `SAVEPOINT`, `COMMIT AND CHAIN`,
  `PREPARE TRANSACTION`, and the isolation levels `REPEATABLE READ` and
  `SERIALIZABLE`. A level is refused alike in `BEGIN`, `SET TRANSACTION`,
  `SET SESSION CHARACTERISTICS` and `SET transaction_isolation` or
  `default_transaction_isolation`, which took any level before: the client
  is answered `0A000` (`the isolation level SERIALIZABLE is not
  supported`), and inside a transaction that refusal fails it as any error
  does, so what follows is `25P02` until `COMMIT` or `ROLLBACK` ends it.
  `READ COMMITTED`, and `READ UNCOMMITTED`, which PostgreSQL takes for it,
  are accepted: the `SET` is answered `SET` and the transaction goes on. A
  value of `transaction_isolation` that is no level is `22023`.
- **Drivers and ORMs without autocommit.** psycopg and pgjdbc as they
  come; SQLAlchemy with `use_native_hstore=False` alone; Django's
  `atomic()` and the `delete()` of a queryset; Prisma's `createMany`,
  `updateMany` and `$transaction`; `BeginTransactionAsync()` of Npgsql;
  `Begin` of pgx; `BEGIN` from node-postgres. Each is tested.
- **`DISCARD ALL` is answered**, and forgets the prepared statements: it
  is what Npgsql sends when a connection of its pool is taken again, and
  that connection was refused its first statement.

### Notes

- **CI shows what the tests cover.** The `coverage` job puts a table of
  the lines, functions and branches run in each file on the page of its
  run, and in one comment on the pull request, which each push rewrites.
- **`make drivers` asks for the JDBC driver again when it is refused.**
  It asked Maven Central once, and a `429` from there failed the tests of
  a change that had nothing to do with it.

## **`0.2.0`**

What an independent review found: first what lost rows or stopped the
service, then answers that were wrong, then limits on what one client
may take from the others.

### New features

- **A list as drivers send it.** `x = ANY($1)` with an array for the
  parameter, in text or in binary, and `x = ANY('{1,2,3}')`: how psycopg,
  pgx and node-postgres pass a list. It was refused.
- **`LIKE` with a pattern put together**, `'%' || $1 || '%'`, which is
  SQLAlchemy's `contains()`, `startswith()` and `endswith()`; and
  `date_trunc($1, ts)` with the unit for a parameter, its
  `func.date_trunc("month", ...)`.
- **`UNION ALL` of numbers of two kinds**: `integer` with `bigint`, either
  with `double precision`. The narrower side is made the wider, as in
  PostgreSQL; it was `42804`.
- **Subqueries that name the row around them.** A subquery whose `WHERE`
  holds columns of the outer query equal to its own is grouped by those
  and joined to the query: `(SELECT max(u.px) FROM u WHERE u.sym = t.sym)`,
  `(SELECT s.name FROM s WHERE s.id = t.id)`, `EXISTS` by several
  equalities, `x IN (SELECT ... WHERE u.k = t.k)`; in `WHERE` and among
  the columns of a `SELECT` that is not grouped. Each was refused before.
  A subquery asked for its value names its column as PostgreSQL does
  (`max`, `exists`), not `?column?`.
- **Subqueries in expressions.** `x IN (SELECT ...)`, `NOT IN`,
  `= ANY (SELECT ...)`, `EXISTS`, `NOT EXISTS`, and `(SELECT ...)` for its
  one value, in `SELECT`, `UPDATE` and `DELETE`, with parameters, one
  inside another. Each is run once, before the query. A subquery does not
  see the columns of the query around it, with one exception:
  `EXISTS (SELECT ... WHERE inner.k = outer.k AND ...)`, by one equality,
  which is answered as `outer.k IN (...)`. Each was refused before.
- **Dates and times.** `now()`, `current_date`, `current_timestamp`,
  `current_time`, `localtime` and `localtimestamp`, by rayforce's clock in
  UTC; interval constants (`interval '1 day 02:03:04.5'`, `'90 min'`), and
  an interval added to and taken from a timestamp, a date and a time,
  multiplied, divided and compared; `date_trunc`; `extract` and
  `date_part` of `year`, `quarter`, `month`, `day`, `doy`, `dow`,
  `isodow`, `hour`, `minute`, `second` and `epoch`; `to_timestamp`; casts
  of a date to a timestamp and of a timestamp to a time. So
  `WHERE ts > now() - interval '1 hour'` and
  `GROUP BY date_trunc('day', ts)` are answered. An interval of months or
  years is refused.
- **`INSERT` takes the time it is**: `VALUES (now(), current_date)`. An
  `interval` column is written, where it took NULL alone.
- **`-s SECONDS`: a time a statement may take.** When it is up rayforce is
  told to stop the statement, the client is told `57014` and disconnected,
  and the other clients are served again. Without it a statement, or a
  rayforce that does not answer, held every client for as long as it
  liked.
- **`-i SECONDS`: a time a client may be idle.** One that sends and takes
  nothing for that long is told `57P05` and let go, and what it held with
  it.
- **`-r`: TLS or nothing.** A client that does not ask for TLS is refused
  before it is asked for its password.
- **`-m MEGABYTES`: the largest message taken**, 256 as before unless
  said. A larger one is refused by the length it claims (`54000`).

### Bug fixes

- **A table with a column named `max`, `min` or `if` can be updated.**
  Every `UPDATE` of an `integer` column in it failed with rayforce's
  `head is not callable`: the check of the value's range called `max`,
  and rayforce read the column. A constant that fits is now stored
  without the check; a computed value that needs it is refused in words.
- **A window function is refused as one** wherever it stands: beside
  other columns it was told to `GROUP BY`, and `row_number()` was a
  function "with these arguments".
- **The time is one all through a statement.** Each `now()`,
  `current_timestamp` and `current_date` read the clock for itself, and in
  some places once a row: two `now()` in one `INSERT` differed, and
  `WHERE n = now()` over a subquery that took `now()` found nothing.
- **`EXISTS` of an aggregate that names the row around it is refused.**
  `EXISTS (SELECT count(*) + 1 FROM u WHERE u.k = t.k)` is true of every
  row, and was answered as though it had no aggregate.
- **A subquery asked for its value with `LIMIT 2` is two rows still**, and
  refused with `21000` where it has them; it was cut to one.
- **A time moved by more than some 596 hours is a time**, not NULL.
- **`date_trunc` in an expression, in a table with a column named as a
  unit is** (`day`, `month`, `hour`), is answered; rayforce took the unit
  for the column.
- **A string or a parameter taken from a timestamp or a date** is
  described as what it gives, an interval or a number of days; a client
  that reads in binary was refused the row.
- **`timestamp(0)` and its kin are refused** where they would round; they
  were taken and did not.
- **A long statement can no longer stop the service.** A chain such as
  `f(1, 1) + f(1, 1) + ...` of twenty thousand terms, as many `UNION ALL`s,
  or `(SELECT 1, (SELECT 1, ...` nested fifteen hundred deep overflowed the
  stack: a comma in a bracket began the count of tokens anew. They are
  refused with `54001`, as are brackets more than 200 deep and more than
  200 set operations in a statement.
- **A result or a table of more than 1600 columns is refused** (`54011`).
  One of 4096 stopped rayforce, and with it lost what it held in memory.
- **`-s` holds for statements of the catalog.** They are run in the
  service, and had any time and any memory: a join of `pg_attribute` to
  itself four times took the service down.
- **A client under TLS that sends without end no longer holds the
  others.** What it had sent was read to its end before anyone else was
  served.
- **Answers a client has taken are no longer kept.** Of a row of answers
  read slowly but steadily, all that was sent stayed in memory until the
  last was.
- **`-i` no longer lets go a client that has just asked.** What it sent
  while another's statement was waited for was unread when it was judged.
- **Clients that do not log in can no longer keep others out.** 256 idle
  connections, with no password, filled the service for a minute. At most
  64 may now be yet to log in: one more, and the one that has waited
  longest is let go.
- **Bind takes its parameters in the time of going through them once.**
  It went through them again for each: 64000 parameters held every client
  five seconds.
- **A client holds 4096 prepared statements at most** (`53400`); there was
  no end to them.
- **A client that is gone is found out**: its socket is kept alive by TCP.
- **A result of no rows is described with the types the statement has**
  where rayforce, with no rows to tell them by, gives none: such a query
  was answered `0A000` column has a type with no PostgreSQL type.
- **A cast to a narrower type refuses what does not fit** (`22003`), as
  PostgreSQL does: `70000::smallint` was `4464`, `1e10::int` was
  `2147483647`, and `UPDATE t SET h = a * 1000` stored what was left of
  the product. The same of `float8` to `real`.
- **A quoted number is read in the type it is cast to**, and refused when
  out of its range: `'32768'::smallint` was `32768`, a `bigint`.
- **Two `smallint` or two `integer` values no longer wrap round when
  added, subtracted or multiplied**: the result is a `bigint`, as it
  already was of a column and a constant. `SELECT a + a` of `2147483647`
  was `-2`.
- **A statement is described with the types its rows have.** A client that
  trusts the description of the statement was refused its rows
  (`XX000` column is not of the type described) for `CASE` and `COALESCE`
  of an integer and a float, for `date - date`, `timestamp - timestamp`,
  `date + time`, `1 + date`, `-x` of an `integer`, and for sums of
  `integer` or `real` columns.
- **A parameter that divides or is divided is taken**: `a / $1` and
  `a % $1` were refused.

- **A column or a table named `n` no longer misleads `UPDATE` and
  `DELETE`.** The count of the rows changed was kept under that name in
  the Rayfall: `DELETE FROM t WHERE n = 1` deleted every row or none,
  `UPDATE t SET n = n + 1` set every row to one number, and `DELETE FROM n`
  left no table `n` at all. A table named `r` met the same with
  `DELETE ... RETURNING`. No name is used now.
- **`UPDATE` of a column named `from`, `where` or `by` is refused**
  (`0A000`). rayforce read the assignment as its own clause:
  `UPDATE t SET "where" = true WHERE a = 3` answered `UPDATE 1` and
  changed nothing.
- **A client could end the service** with Parse of `DEALLOCATE x`,
  Describe of the statement, and Bind.
- **Nested expressions no longer multiply the Rayfall.** An integer
  division or `%`, `round()`, a cast of a float to an integer, `COALESCE`,
  `NULLIF`, `BETWEEN`, `IN` and `CASE x WHEN` wrote their operand two to
  five times, so each level of nesting multiplied the text: ten divisions
  in a row, 74 bytes of SQL, held every client for minutes. An operand
  that is more than a name or a constant is written once, as the argument
  of a function.
- **Describe of a portal no longer runs a statement that writes.**
  `INSERT ... RETURNING` was run by Bind and Describe alone, with no
  Execute. A statement that reads is still run then, to tell the types of
  its result as they are.
- **After an error in the extended protocol a Query is passed over until
  Sync**, as every other message is. It was run.
- **A parameter in the `ON` of an outer join is counted**:
  `... LEFT JOIN u ON t.id = u.id AND u.x > $1` was refused at Bind
  (`08P01`), the statement having been taken to have no parameters.

- **`make` builds again when the compiler or its flags change.** `make test
  CFLAGS=-fsanitize=address` after a plain `make test` ran the binaries that
  were there, built without it.

### Notes

- **Differences that were not told of are told of** in
  `docs/differences.md`: text is counted and compared in bytes (`substr`,
  the `_` of `LIKE`), and a `boolean` of the side of an outer join that
  has no row is `false`.
- **`make e2e` sends the service random batches of protocol messages**
  (`test/protocol_fuzz.py`), which is how the crash above was found.

2026-12-13 | **[🔗 GitHub](https://github.com/RayforceDB/rayforce-pg/releases/tag/v0.2.0)**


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
