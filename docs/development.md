# Development

## Layout

| Path | What is there |
| --- | --- |
| `lib/rpg_wire.c`, `.h` | the protocol's messages, read and written |
| `lib/rpg_types.c`, `.h` | values of each type in text and binary, and the SQLSTATE of a rayforce error |
| `lib/rpg_sql.c`, `.h` | SQL to Rayfall, on libpg_query |
| `lib/rpg_catalog.c`, `.h` | the tables of `pg_catalog` and `information_schema` |
| `server/main.c` | the service: sockets, TLS, logins, both protocols |
| `Makefile` | every target below |
| `test/*_test.c`, `test/smoke.c` | the unit tests of the library |
| `test/e2e.sh`, `e2e.rfl`, `e2e.sql`, `e2e.out` | `psql` against the service: the tables, the statements and the answers expected |
| `test/pgproto.py`, `protocol_test.py`, `protocol_fuzz.py`, `service_test.py` | clients written by hand, for what no driver sends |
| `test/diff.sh`, `test/diff/` | statements that answer as PostgreSQL does, and those known not to |
| `test/drivers.sh`, `test/drivers/` | the driver and ORM tests |
| `test/psql/` | what each version of `psql` asks of the catalog |
| `test/clients/` | what other clients ask to begin with: Metabase, DBeaver |
| `test/fuzz.sh`, `test/fuzz/` | the fuzzing targets |
| `test/coverage.sh` | the report of what the tests ran |
| `.github/workflows/ci.yml` | CI |
| `deps/`, `build/` | made by the build; not in git |

[Library](library.md) tells what each module of `lib/` promises.

## Building

The code is C17 and is built with `-Wall -Wextra -Werror`.

The first build fetches the two dependencies at pinned versions and
builds them into `deps/`:

| Variable | Default | Meaning |
| --- | --- | --- |
| `RAYFORCE_REF` | `v3.5.0` | the tag of rayforce to fetch |
| `RAYFORCE_LOCAL_PATH` | | a local checkout of rayforce to use in place of the pinned one |
| `PG_QUERY_REF` | `17-6.2.5` | the tag of libpg_query |
| `CC` | `cc` | the compiler |
| `CFLAGS` | `-O2` | the flags of the build, beside the fixed ones |
| `SSL_CFLAGS`, `SSL_LIBS` | from `pkg-config openssl` | where OpenSSL is |

```sh
RAYFORCE_LOCAL_PATH=/path/to/core make deps
```

The targets depend on the sources and not on the flags: after a change
of `CFLAGS` alone, `make clean` first.

## Make targets

| Target | What it does | Needs |
| --- | --- | --- |
| `make deps` | fetches and builds rayforce and libpg_query | `git` |
| `make rayforce-pg` | builds the service into `build/` | OpenSSL |
| `make test` | unit tests of the library | |
| `make e2e` | `psql`, and clients written by hand, against the service | `psql`, `python3`, `openssl` |
| `make diff` | the same statements against a PostgreSQL | `initdb`, `postgres`, `psql` |
| `make drivers` | the drivers and ORMs against the service | whichever drivers are to be run |
| `make fuzz` | the message reader and the translator under libFuzzer | a clang that has libFuzzer |
| `make coverage` | all of the above but `fuzz`, counting the lines they run | `clang`, `llvm-profdata`, `llvm-cov` |
| `make clean` | removes `build/` | |
| `make distclean` | removes `build/` and `deps/` | |

Each suite that needs a rayforce server and the service starts its own,
on ports made from the number of its process, and stops them when it
ends.

## The test suites

### make test

Five programs, none of which needs a server:

| Program | What it holds |
| --- | --- |
| `smoke` | the dependencies are there: rayforce evaluates, the parser links |
| `wire_test` | each message, byte for byte, written and read |
| `types_test` | each type in text and binary, both ways |
| `sql_test` | SQL and the Rayfall it becomes, and what is refused with which SQLSTATE |
| `catalog_test` | the catalog's tables, read by the queries clients send |

`test/sql_test.c` is where a change to the translator is tested first.
Its helpers take a line each:

```c
ok("SELECT sym FROM trades LIMIT 5", "(select {from: Trades _c0: Sym take: 5})",
   "Sym");
bad("SELECT sym FROM trades ORDER BY qty NULLS LAST", "0A000", "NULLS LAST");
does("DELETE FROM trades",
     "(first (list (count Trades) (set Trades (take Trades 0))))", "DELETE");
```

| Helper | Holds that |
| --- | --- |
| `ok(sql, rayfall, names)` | a query translates to exactly this Rayfall, names its columns so, and the Rayfall evaluates to a table of as many columns |
| `bad(sql, sqlstate, text)` | a statement is refused with this SQLSTATE and a message that has `text` in it |
| `does(sql, rayfall, tag)` | a statement that changes something translates to this, with this tag |
| `returns(sql, rayfall, names, tag)` | the same with `RETURNING` |
| `describes(sql, ptypes, n, types, n)` | a statement with parameters is described with these types |
| `binds(sql, params, n, want)` | a statement with values for its parameters becomes this text |

`test/catalog_test.c` has one helper, `expect(sql, want)`: the rows a
query over the catalog gives, as `a|b` lines, or the beginning of its
error.

### make e2e

`test/e2e.sh` starts a rayforce with the tables of `test/e2e.rfl` and the
password `secret`, and the service with a certificate made on the spot.
Then:

1. `psql` runs `test/e2e.sql`, and its output must be `test/e2e.out` to
   the byte.
2. Every statement of `test/psql/*.sql` and `test/clients/*.sql` is run,
   and none may fail.
3. A wrong password is refused; a statement behind one that failed is
   not run.
4. `test/protocol_test.py` sends by hand what no driver does: rows a few
   at a time, results column by column in text and binary, messages
   that are cut short, a statement of 40000 parameters.
   `test/protocol_fuzz.py` then sends 5000 batches of messages in no
   order a driver would, some with their bodies spoiled; each must be
   answered, and the service must be there at the end. The batches are
   the same every time; another number of them, and another seed, can be
   given: `protocol_fuzz.py PORT PASSWORD 20000 7`.
5. Over TLS with the certificate checked, more than a megabyte goes each
   way.

`test/service_test.py` then tries the service where things go wrong
around it: a certificate that cannot be read, no rayforce behind it, TLS
declined and TLS misused, a client that does not log in, two clients at
once, a client that leaves in the middle, one that does not read its
answers, rayforce going away and coming back, one client more than there
is room for, and `SIGTERM`.

### make diff

`test/diff.sh` starts a PostgreSQL in a directory of its own, a rayforce
and the service, and loads `test/diff/data.sql` and a table of twenty
thousand rows into both. `PG_BIN` names the directory of `initdb`,
`postgres` and `psql` when they are not on `PATH`:

```sh
make diff PG_BIN=/usr/lib/postgresql/17/bin
```

- Each statement of `test/diff/queries.sql` must give the same output
  from both.
- Each statement of `test/diff/divergent.sql` must give different
  output, and what rayforce-pg gives must be what `test/diff/divergent.out`
  has.

### make drivers

`test/drivers.sh` runs each program of `test/drivers/` against the
service, over the tables of `test/e2e.rfl`.

| Name in `DRIVERS` | Program | Needs |
| --- | --- | --- |
| `psycopg` | `psycopg_test.py` | a Python with psycopg 3 |
| `sqlalchemy` | `sqlalchemy_test.py` | and SQLAlchemy |
| `django` | `django_test.py` | and Django |
| `jdbc` | `JdbcTest.java` | `java`; the jar is fetched with `curl` into `deps/` |
| `node-pg` | `node/` | `node` and `npm` |
| `prisma` | `prisma/` | `node` and `npm` |
| `npgsql` | `npgsql/` | `dotnet` |
| `pgx` | `pgx/` | `go` |

A driver that is not installed is skipped, and the run still succeeds.
`DRIVERS` names those that must be run: with it, a missing one fails.
`PYTHON` is the Python to use, which lets the three Python tests run from
a virtual environment:

```sh
python3 -m venv venv && venv/bin/pip install "psycopg[binary]" sqlalchemy django
make drivers PYTHON=venv/bin/python DRIVERS="psycopg sqlalchemy django"
```

`JDBC_VERSION` (42.7.4) and `JDBC_JAR` choose the pgjdbc.

## Adding to the tests

### A statement that answers as PostgreSQL does

Add a line to `test/diff/queries.sql`. The rules of the file:

- One statement to a line, with no `;` at its end. A line may hold
  several statements apart by `;`, which go as one query.
- A line that begins with `#` is a comment.
- The output must be the same to the byte, so give a query an `ORDER BY`
  that settles the order of its rows.
- The statements run in order against one set of tables, and a
  statement that changes data is followed by one that looks at the
  result.

Tables and rows that both sides should have go into
`test/diff/data.sql`, which is run against both before the statements.

### A statement known to answer otherwise

When the difference is by rayforce's nature and is to stay:

1. Add the statement to `test/diff/divergent.sql`, under a comment that
   says why.
2. Add what rayforce-pg answers to `test/diff/divergent.out`, in the
   place the statement has in the order: a line `-- ` and the statement,
   then the output of `psql -At -P null=NULL`.
3. Tell of the difference in the README and in
   [Differences from PostgreSQL](differences.md).

`make diff` prints a `diff -u` of the file and what it got when they
disagree, which is the easy way to the lines for step 2. A statement
here that comes to answer as PostgreSQL does fails the test with `no
longer differs`: it belongs in `queries.sql` then.

### What a new version of psql asks

`psql -E` prints the queries behind each backslash command. Put them
into `test/psql/N.sql` for the version N, a statement to a line, with a
`#` comment that names the commands, as the files there do. `make e2e`
runs every file, whichever `psql` is installed, so a new file is tested
at once on every machine.

### What a new client asks

For a tool that cannot be driven by a test, keep the statements it sends
to connect and to learn of the tables in `test/clients/NAME.sql`: a
statement to a line, with the values it binds written into the text, and
a `#` comment that says which version sent them and how they were come
by. `make e2e` replays them and wants each answered without an error.

The service keeps no log of the statements it is sent, so they have to
be seen from the client's side: by its own log, or by something that
stands between it and the service.

A replayed statement shows that the statement is answered, not that the
client is content with the answer. Say in the README which of the two
was tested, as it does for Metabase and DBeaver.

### A new driver

Add its program under `test/drivers/` and a block to `test/drivers.sh`
like those there: run it when the driver is installed, skip it when not,
fail when `DRIVERS` names it and it is missing. Then add its name to
`DRIVERS` in `.github/workflows/ci.yml`.

The driver tests hold what does not work yet to the refusal it gets, by
a helper `refused(state, fn)`, so that the test fails on the day the
thing is answered and asks for a test of its answer.

## Sanitizers

```sh
make deps deps/rayforce/rayforce
make clean
make test e2e diff drivers CC=clang \
  CFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined"
```

This is the second build CI runs. The dependencies are built first and
as they ship, without these flags.

## Coverage

```sh
make coverage
```

removes `build/`, builds everything with clang's instrumentation, runs
`test`, `e2e`, `diff` and `drivers`, and reports the lines of `lib/` and
`server/` they ran. The report is printed and kept in
`build/cov/report.txt`. The target fails when less than `COVERAGE_MIN`
percent of the lines were run; the default is 90.

In CI the job shows the lines, functions and branches run in each file
as a table on the page of its run. On a pull request from a branch of
this repository the same table is one comment, which each push rewrites.

`LLVM_BIN` names the directory of `llvm-profdata` and `llvm-cov` when
they are not on `PATH`; on macOS those of Xcode are found.

## Fuzzing

```sh
make fuzz FUZZ_CC=/path/to/clang FUZZ_SECONDS=60
```

Two targets, each run for `FUZZ_SECONDS` under libFuzzer with the
address and undefined-behaviour sanitizers:

| Target | What it is given | What it does with it |
| --- | --- | --- |
| `test/fuzz/wire_fuzz.c` | bytes as a client might send them | reads them as messages, and looks at every part of each |
| `test/fuzz/sql_fuzz.c` | text | translates it as SQL, describes it, and translates it again with values for its parameters; nothing is run |

They start from what the other tests send: the statements of
`test/diff/queries.sql`, `test/diff/divergent.sql` and `test/e2e.sql`,
and messages made of them. An input is 4096 bytes at most.

`FUZZ_CC` is a clang that has libFuzzer; Apple's has not. When a target
fails, what it failed on is left in `build/`, under a name that begins
with `wire_` or `sql_`. A failure found this way is fixed with a line in
the unit tests that holds it, as the time cut short at its hour in
`test/sql_test.c`.

## CI

`.github/workflows/ci.yml` runs on a push to `master` or `dev`, on a
pull request to either, and by hand.

| Job | Where | What |
| --- | --- | --- |
| `test` | Linux and macOS, each as built (`-O2`) and under the address and undefined-behaviour sanitizers | `make test`, `e2e`, `diff` and `drivers`, with every driver named in `DRIVERS` |
| `fuzz` | Linux | `make fuzz FUZZ_SECONDS=120` |
| `coverage` | Linux | `make coverage`, and its table on the run and on the pull request |

## Commits

The history is the record of the work, and is written to be read.

- One change to a commit, with its test.
- The subject is one sentence in the imperative that tells what the
  program does from now on, with a capital and no full stop: `Refuse a
  date whose month has no such day`, `Tell a client there is no room for
  it`, `Parse a text of many statements once`. No prefix, no scope, no
  issue number.
- A body only when it has a fact the change itself does not show: why,
  or what was found. A sentence or two.
- A change to the README is a commit of its own: `Tell in the README of
  -V, of the client limit and of memory`.
- No trailers.

The history has no merge commits: it is one line. Work goes to `dev`;
`master` is the default branch.
