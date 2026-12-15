# Getting started

rayforce-pg is one program, `rayforce-pg`, that stands between PostgreSQL
clients and one rayforce server. It keeps no data of its own: every table
is a table of the rayforce server, and every statement is run there.

## Build

A C17 compiler, `make`, `git` and OpenSSL are needed, on Linux or macOS.

```sh
make rayforce-pg deps/rayforce/rayforce
```

The first build fetches and builds the two pinned dependencies into
`deps/`: rayforce `v3.5.0` and libpg_query `17-6.2.5`, PostgreSQL's own
parser as a library. The service is then at `build/rayforce-pg`, and a
rayforce server to try it with at `deps/rayforce/rayforce`.

OpenSSL is found with `pkg-config`; without it the build links `-lssl
-lcrypto` as they are. `SSL_CFLAGS` and `SSL_LIBS` name them by hand.

## Run

Start a rayforce server that listens for IPC, here with the password
`secret`, and the service in front of it:

```sh
deps/rayforce/rayforce --port 127.0.0.1:7701 -u secret
build/rayforce-pg -l 5433 7701
```

The service now listens for PostgreSQL clients on `127.0.0.1:5433` and
talks to the rayforce server on `127.0.0.1:7701`. It prints nothing while
it runs.

```sh
psql "host=127.0.0.1 port=5433 user=me password=secret"
```

## A first session

```
=> CREATE TABLE trades (id int, sym text, qty bigint, px float8, day date);
CREATE TABLE
=> INSERT INTO trades VALUES (1, 'AAPL', 100, 1.5, '2026-07-10'),
     (2, 'GOOG', 200, 2.25, '2026-07-11'), (3, 'AAPL', 300, 3.5, '2026-07-12');
INSERT 0 3
=> SELECT * FROM trades ORDER BY id;
 id | sym  | qty |  px  |    day     
----+------+-----+------+------------
  1 | AAPL | 100 |  1.5 | 2026-07-10
  2 | GOOG | 200 | 2.25 | 2026-07-11
  3 | AAPL | 300 |  3.5 | 2026-07-12
(3 rows)

=> SELECT sym, sum(qty), avg(px) FROM trades GROUP BY sym ORDER BY sym;
 sym  | sum | avg  
------+-----+------
 AAPL | 400 |  2.5
 GOOG | 200 | 2.25
(2 rows)

=> \d trades
                   Table "public.trades"
 Column |       Type       | Collation | Nullable | Default 
--------+------------------+-----------+----------+---------
 id     | integer          |           |          | 
 sym    | text             |           |          | 
 qty    | bigint           |           |          | 
 px     | double precision |           |          | 
 day    | date             |           |          | 

=> UPDATE trades SET px = px * 2 WHERE sym = 'GOOG' RETURNING id, px;
 id | px  
----+-----
  2 | 4.5
(1 row)

UPDATE 1
=> DELETE FROM trades WHERE id = 3;
DELETE 1
=> BEGIN;
BEGIN
=> INSERT INTO trades VALUES (4, 'IBM', 10, 9.5, '2026-07-12');
INSERT 0 1
=> ROLLBACK;
ERROR:  the transaction is ended, but what it changed is not undone: a statement takes effect when it is run
```

The last answer is the first thing to know: a transaction is answered,
but nothing is undone. Each statement takes effect when it is run, and a
`ROLLBACK` after a write says so. [SQL](sql.md) has what is translated,
and [Differences from PostgreSQL](differences.md) where an answer is not
PostgreSQL's.

## What a client sees

- Every global table of the rayforce server is a table of the schema
  `public`. Tables made in rayforce itself are there beside those made by
  `CREATE TABLE`.
- The database is `rayforce`, whatever name the client gave: the database
  name of the connection is not looked at.
- The one role is `rayforce`, whatever user logged in.
- The service reports itself as PostgreSQL 17.0 (`version()` is
  `PostgreSQL 17.0 (rayforce-pg)`), its encoding as UTF8 and its time zone
  as UTC.

A table of rayforce may have capitals in its name and in its columns'. A
name in lower case, as PostgreSQL makes of one written without quotes,
matches a table or column of any case when exactly one does; a name quoted
with capitals matches as it is written. A column of a result is named as
the table has it, so an alias is the name to count on:

```
=> CREATE TABLE "Mixed" ("Id" int, v int);
CREATE TABLE
=> INSERT INTO "Mixed" VALUES (1, 2);
INSERT 0 1
=> SELECT id, V FROM mixed;
 Id | v 
----+---
  1 | 2
(1 row)

=> SELECT "ID" FROM mixed;
ERROR:  column "ID" does not exist
```

## The command line

```
usage: rayforce-pg [-l [HOST:]PORT] [-c CERT -k KEY [-r]] [-t SECONDS] [-s SECONDS]
                   [-i SECONDS] [-m MEGABYTES] [HOST:]PORT
       rayforce-pg -V
```

| Option | Meaning | Default |
| --- | --- | --- |
| `-l [HOST:]PORT` | where to listen for PostgreSQL clients | `127.0.0.1:5432` |
| `-c CERT -k KEY` | offer TLS with this certificate chain and key, both PEM | no TLS |
| `-r` | refuse a client that does not use TLS | TLS is offered, not required |
| `-t SECONDS` | how long a client has to log in | `60` |
| `-s SECONDS` | how long a statement may take | `0`: any time |
| `-i SECONDS` | how long a client may send and take nothing | `0`: any time |
| `-m MEGABYTES` | the largest message taken from a client, 1 to 256 | `256` |
| `-V` | print the version and leave | |
| `[HOST:]PORT` | the rayforce server | host `127.0.0.1` |

The address of the rayforce server is the one argument, and it is
required. `-c` and `-k` go together: one without the other is an error.
A wrong command line prints the usage and exits with status 2; a
certificate that cannot be used with its key, or an address that cannot be
listened on, is told on standard error and exits with status 1.

```
$ build/rayforce-pg -V
rayforce-pg 0.2.0
```

To be reached from another machine the service must be told to listen on
an address other than the default `127.0.0.1`, as in `-l 0.0.0.0:5432`.

A client that has connected and not logged in within `-t` seconds is
disconnected. One that has logged in may stay idle as long as it likes.

## Passwords

Each client gets its own IPC connection to rayforce, opened with the user
name and the password the client gave. It is rayforce that checks them;
the service keeps no list of users.

1. The client connects and names its user.
2. The service tries to open a connection to rayforce with that user and
   no password. A rayforce started without `-u` asks for none, and the
   client is in.
3. If rayforce wants a password, the service asks the client for one in
   the clear (`AuthenticationCleartextPassword`) and tries again with it.
4. A password rayforce refuses ends the connection:

```
$ psql "host=127.0.0.1 port=5433 user=me password=wrong"
psql: error: connection to server at "127.0.0.1", port 5433 failed: FATAL:  password authentication failed
```

When the rayforce server cannot be reached, the client is told so and the
service stays up, to serve the next client once rayforce is back:

```
FATAL:  cannot connect to the rayforce server
```

The password is asked for in the clear because rayforce must be given the
password itself; there is no SCRAM or MD5. Without TLS it crosses the
network as it is.

## TLS

With `-c` and `-k` the service offers TLS, version 1.2 at least. A
self-signed certificate to try it with:

```sh
openssl req -x509 -newkey rsa:2048 -nodes -days 365 -subj /CN=localhost \
  -keyout key.pem -out cert.pem
build/rayforce-pg -l 5433 -c cert.pem -k key.pem 7701
```

`-c` takes a file with the certificate and, behind it, any chain up to the
authority that signed it.

TLS is offered and not required: a client that does not ask for it goes
on in the clear, its password with it. With `-r` such a client is refused
before it is asked for a password (SQLSTATE `28000`, this server takes
connections over TLS alone).

```sh
psql "host=127.0.0.1 port=5433 user=me password=secret sslmode=require"
psql "host=localhost port=5433 user=me password=secret sslmode=verify-full sslrootcert=cert.pem"
```

| `sslmode` | With `-c` and `-k` | Without |
| --- | --- | --- |
| `disable` | connects in the clear | connects in the clear |
| `prefer`, the default of libpq and pgjdbc | connects over TLS | connects in the clear |
| `require` | connects over TLS | refused by the client: `server does not support SSL, but SSL was required` |
| `verify-ca`, `verify-full` | connects when `sslrootcert` vouches for the certificate | refused by the client |

TLS is offered, not demanded: a service started with a certificate still
serves a client that asks for none. A client that must not send its
password in the clear sets `sslmode=require` or stricter itself.

The connection from the service to rayforce is rayforce's IPC, and is not
encrypted. Run the two on one machine, or on a network that is trusted.

## Stopping

`SIGTERM` or `SIGINT` (Ctrl-C) ends the service: it closes every client's
connection and exits with status 0.

Nothing is lost by stopping the service, for it holds no data. What the
tables hold when rayforce itself stops is rayforce's matter.

When the rayforce server goes away while clients are connected, a client
learns of it with its next statement, is told `FATAL` with SQLSTATE
`08006`, and is disconnected; it connects anew once rayforce is back. The
service itself stays up. See [Errors](errors.md#errors-that-end-the-connection).

## Limits of the process

- **One thread.** The service is one process with one thread. A statement
  that is being run holds every other client until it ends.
- **No cancelling.** A CancelRequest is accepted and not acted on: a
  statement that has begun runs to its end, or to the end of the time
  `-s` gives it.
- **A time for a statement.** With `-s SECONDS` a statement that rayforce
  has not answered in that time is given up: rayforce is told to stop it,
  the client is told `FATAL: canceling statement due to statement timeout`
  (SQLSTATE `57014`), and its connection is closed. PostgreSQL keeps the
  session; here it cannot be kept, for the connection to rayforce went
  with the statement and the service has no password to open another. The
  other clients, held meanwhile, are served again. Without `-s` a
  statement may take any time, and a rayforce that does not answer holds
  every client. A statement of the catalog (`pg_catalog`,
  `information_schema`) is run in the service itself: it is stopped at
  the same time, with `ERROR` and the same SQLSTATE, and its client
  stays.
- **A time for an idle client.** With `-i SECONDS` a client that has sent
  nothing and taken nothing for that long is told `FATAL: terminating
  connection due to idle-session timeout` (SQLSTATE `57P05`) and let go.
  It frees what a client that asked for a great result and does not read
  it would hold for ever.
- **Clients that do not log in.** At most 64 of the 256 may be connected
  and yet to log in. One more, and the one of them that has waited longest
  is disconnected, so that such clients cannot keep others out; a client
  that has logged in is not let go for them.
- **A message's size.** A message of more than `-m` megabytes, 256 unless
  said, is refused by the length it claims (SQLSTATE `54000`) and the
  client disconnected. A client holds 4096 prepared statements at most
  (SQLSTATE `53400`).
- **256 clients.** At most 256 clients are connected at once, which is as
  many IPC connections as a rayforce server serves. One more is told
  `FATAL: sorry, too many clients already` (SQLSTATE `53300`) and
  disconnected; room returns when a client leaves.
- **File descriptors.** Each client takes two: its own socket, and its
  connection to rayforce. 256 clients need `ulimit -n` above 512, where
  macOS gives 256 by default; the tests of the service raise it to 1024.
- **A result is held whole.** rayforce sends a result as one table, and
  the service turns all of it into rows in memory before it sends them.
  The README's measure is some 100 MB for a million rows of four columns.
  A `LIMIT` is the way to a smaller answer; fetching a few rows at a time
  does not make the result smaller, for it is still computed whole.
- **A client that does not read.** When more than 1 MiB of answers wait
  for a client to take them, the service reads no more of what that client
  sends until it has. A client that asks much and does not listen cannot
  fill the memory.
- **A message of 256 MiB at most**, which is the limit of rayforce's IPC.

## Next

- [Clients](clients.md): how to connect a driver, an ORM or a tool.
- [SQL](sql.md): what can be asked.
