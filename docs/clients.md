# Clients

Each client here is run by a test: the drivers and ORMs by `make drivers`,
from `test/drivers/`; `psql`, and the statements Metabase and DBeaver send,
by `make e2e`. The snippets are cut from those tests, and the settings are
the ones the tests use.

| Client | Tested with | What it needs |
| --- | --- | --- |
| [`psql`](#psql) | 15 to 19 | nothing |
| [psycopg](#psycopg) | psycopg 3 | nothing |
| [SQLAlchemy](#sqlalchemy) | SQLAlchemy 2 over psycopg 3 | `use_native_hstore=False` |
| [Django](#django) | over psycopg 3 | `USE_TZ = False`, `TIME_ZONE = "UTC"`, `"DISABLE_SERVER_SIDE_CURSORS": True`, unmanaged models |
| [pgjdbc](#pgjdbc) | 42.7.4 | nothing |
| [pgx](#pgx) | v5.7.1 | nothing |
| [node-postgres](#node-postgres) | `pg` 8 | nothing |
| [Prisma](#prisma) | Prisma 6 | models written by hand, no migrations |
| [Npgsql](#npgsql) | 9.0.3 | `Server Compatibility Mode=NoTypeLoading` |
| [Metabase](#metabase) | 0.65, its statements replayed | nothing to connect |
| [DBeaver](#dbeaver) | 26.3.0, its statements put together from its plugin | not tried as an application |

## What all of them share

**Transactions.** `BEGIN` and `COMMIT` are answered, so a driver that
opens a transaction by itself works as it is. Nothing is undone, though:
each statement takes effect when it is run, and a `ROLLBACK` after a
write is an error with SQLSTATE `0A000`. Code that counts on a rollback
to take back what it wrote is not served; code that writes and commits
is. Autocommit is still the plainest way to use the service, and saves a
`BEGIN` and a `COMMIT` around each statement. There are no savepoints, so
a transaction inside a transaction is refused.
[Differences](differences.md#a-transaction-cannot-be-undone) has the
whole of it.

**Tables made by plain DDL.** An ORM works over tables that are there
already, made by a `CREATE TABLE` of columns and types alone. What an ORM
would create by itself has primary keys and `NOT NULL`, which are refused,
and a migration runs in a transaction.

**TLS.** A service started without `-c` and `-k` declines TLS. A client
that then goes on in the clear connects, as libpq and pgjdbc do by default
(`sslmode=prefer`). The tests of pgx, node-postgres, Prisma and Npgsql are
run with `sslmode=disable` (Npgsql: `SSL Mode=Disable`). See
[Getting started](getting-started.md#tls).

**Names.** A column of a result is named as the table has it: `SELECT id
FROM trades` over a table whose column is `Id` gives a column `Id`. A
client that reads columns by name should give them aliases, or the table
should have names in lower case.

The snippets take the address from the environment, as the tests do:
`PGHOST`, `PGPORT`, `PGUSER`, `PGDATABASE`. They run against the table
`Trades` of `test/e2e.rfl`:

```
 Sym  | Qty |  Px  |    Day     |             Ts             | Ok |   Note    | Id 
------+-----+------+------------+----------------------------+----+-----------+----
 AAPL | 100 |  1.5 | 2026-07-10 | 2026-07-10 09:30:00.123456 | t  | first     |  1
 GOOG | 200 | 2.25 | 2026-07-11 | 2026-07-11 00:00:00        | f  |           |  2
      |     |      |            |                            | t  | third row |  3
 MSFT | 400 |    4 | 2000-01-01 | 1999-12-31 23:59:59        | f  | x         |  4
```

## psql

Nothing to set. Versions 15 to 19 are tested.

```sh
psql "host=127.0.0.1 port=5433 user=me password=secret"
```

Several statements on one line go as one query and each is answered; the
first that fails ends the line, and those behind it are not run.

`\d`, `\dt`, `\dn`, `\l`, `\d table`, `\df`, `\d+`, `\dt+` and
`\d+ table` work in every tested version, `\du` from 16 on.
[Catalog](catalog.md#psql) has the whole list.

Not working: `\copy`, for there is no `COPY`.

## psycopg

`test/drivers/psycopg_test.py`. psycopg opens a transaction before the
first statement unless the connection is in autocommit. Both ways are
tested; the snippet is in autocommit.

```python
import psycopg

conn = psycopg.connect(autocommit=True)
with conn.cursor() as cur:
    cur.execute("SELECT id FROM trades WHERE qty = %s", (100,), prepare=True)
    print(cur.fetchall())                      # [(1,)]

    cur.execute("CREATE TABLE drv (a int, b text, c float8)")
    cur.execute("INSERT INTO drv VALUES (%s, %s, %s)", (1, "x'y", 1.5))
    print(cur.rowcount)                        # 1
    cur.execute("DROP TABLE drv")
```

Tested: results and parameters in text and in binary (`cursor(binary=
True)`), with `int`, `str`, `float`, `bool`, `date`, `datetime` and
`UUID`; prepared statements run again with other values; `executemany`;
row counts of `INSERT`, `UPDATE` and `DELETE`; `fetchmany`; errors with
their SQLSTATE, after which the connection goes on.

Without autocommit, tested as well: reading and `commit()`; writing and
`commit()`; `rollback()` after reading; `conn.read_only = True`, which
refuses a write (`25006`); a `with conn.transaction():` block.

Not working:

- `rollback()` after a write: SQLSTATE `0A000`, and the row stays. When
  a `with` block rolls back because of an exception, psycopg logs that
  error and passes the exception on.
- `conn.transaction()` inside another: it is a savepoint (`0A000`).
- `float("nan")` and `float("inf")` as parameters: SQLSTATE `0A000`.

## SQLAlchemy

`test/drivers/sqlalchemy_test.py`, over psycopg 3. The engine is kept
from looking up hstore when it first connects, which it does in a
savepoint. The snippet and most of the test are in autocommit; an engine
with `use_native_hstore=False` alone is tested as well.

```python
from sqlalchemy import create_engine, text

engine = create_engine("postgresql+psycopg://", isolation_level="AUTOCOMMIT",
                       connect_args={"autocommit": True}, use_native_hstore=False)

with engine.connect() as c:
    rows = c.execute(text("select sym, qty from trades where qty > :q order by id"),
                     {"q": 150}).all()
    print(rows)                                # [('GOOG', 200), ('MSFT', 400)]
```

The ORM works on a table made by plain DDL and a model that describes it:

```python
with engine.connect() as c:
    c.execute(text("create table orders (id bigint, sym text, qty bigint, px float8, "
                   "day date, ts timestamp, ok bool)"))

class Base(DeclarativeBase):
    pass

class Order(Base):
    __tablename__ = "orders"
    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=False)
    sym: Mapped[str] = mapped_column(String)
    qty: Mapped[int] = mapped_column(BigInteger)
    px: Mapped[float] = mapped_column(Float)
    day: Mapped[datetime.date] = mapped_column(Date)
    ts: Mapped[datetime.datetime] = mapped_column(DateTime)
    ok: Mapped[bool] = mapped_column(Boolean)

with Session(engine) as s:
    s.add(Order(id=1, sym="S1", qty=10, px=1.5, day=datetime.date(2026, 1, 1),
                ts=datetime.datetime(2026, 1, 1, 9, 30), ok=False))
    s.commit()
    s.scalars(select(Order).where(Order.qty > 20).order_by(Order.id))
```

Tested: Core with bound parameters; the ORM's `add_all`, `get`, `select`
with `where`, `in_`, `like`, `between`, `distinct`, `order_by`, `limit`
and `offset`, `group_by` with `func.count` and `func.sum`, a subquery in
`FROM`, and in an expression as `.exists()`, `in_(select(...))` and
`scalar_subquery()` write it, with `.exists()` and `scalar_subquery()`
that name the row around them by its columns; a change and a delete of a loaded object; `update()` and
`delete()` with their row counts; the inspector's `get_table_names` and
`has_table`; `drop_all`.

Not working, each refused with `0A000` but the second:

- `Base.metadata.create_all()`: it writes a primary key and `NOT NULL`.
- The inspector's `get_columns()`: it asks of `pg_sequence`, which the
  catalog has not (`42P01`), with subqueries that name columns of the
  query around them in more ways than are rewritten.
- A session's `rollback()` after it has flushed a change: the change is
  not undone, and the rollback is an error.
- An engine without `use_native_hstore=False`: the lookup of hstore is in
  a savepoint.

Without the autocommit settings, tested: `connect()` with `commit()`,
`engine.begin()`, and a `Session` that changes an object and commits.

## Django

`test/drivers/django_test.py`, over psycopg 3. Django runs in autocommit
unless told otherwise. `TIME_ZONE` is UTC, the
zone the service names, so that Django does not try to set another.
Server-side cursors are a `DECLARE`, which is refused, so they are turned
off. A table is made by plain DDL and its model is unmanaged, for
migrations write keys and run in transactions.

```python
settings.configure(
    DATABASES={"default": {"ENGINE": "django.db.backends.postgresql",
                           "NAME": os.environ["PGDATABASE"], "USER": os.environ["PGUSER"],
                           "HOST": os.environ["PGHOST"], "PORT": os.environ["PGPORT"],
                           "DISABLE_SERVER_SIDE_CURSORS": True}},
    INSTALLED_APPS=[], USE_TZ=False, TIME_ZONE="UTC")

class Order(models.Model):
    id = models.BigIntegerField(primary_key=True)
    sym = models.TextField()
    qty = models.BigIntegerField()
    px = models.FloatField()
    day = models.DateField()
    ts = models.DateTimeField()
    ok = models.BooleanField()

    class Meta:
        app_label = "test"
        db_table = "orders"
        managed = False

with connection.cursor() as c:
    c.execute("create table orders (id bigint, sym text, qty bigint, px float8, day date, "
              "ts timestamp, ok bool)")

Order(id=1, sym="S1", qty=10, px=1.5, day=datetime.date(2026, 1, 1),
      ts=datetime.datetime(2026, 1, 1, 9, 30), ok=False).save(force_insert=True)
Order.objects.filter(qty__gt=20).order_by("id")
```

Tested: `save`, `get`, `filter` and `exclude` with `Q`, `__in`,
`__startswith`, `__contains`, `__icontains`, `__iexact`, `__endswith`,
`__gte`, `__range`, `__year`, `__isnull`; `distinct`, `order_by`, slices;
`values().annotate()` with `Count` and `Sum`, `aggregate`, `count`,
`exists`, `first`; a queryset inside a filter (`id__in=other_queryset`)
and `Exists(OuterRef(...))` by one column; `update()` with a value and
with `F`; the `delete()` of one object and of a queryset;
`transaction.atomic()` around reads and writes;
`connection.introspection.table_names()`.

Not working, each refused with `0A000`:

- `bulk_create()`: several objects at once go as `INSERT ... SELECT`.
- `atomic()` inside `atomic()`: it is a savepoint. The connection is of
  no more use then: close it (`connection.close()`) and Django opens
  another.

**An `atomic()` block that raises after it wrote does not take the write
back.** Django rolls back, is told that nothing is undone, closes the
connection and passes on the exception of the block: the program sees
that exception alone, and the rows are as the block left them.

Migrations are not used.

## pgjdbc

`test/drivers/JdbcTest.java`, with pgjdbc 42.7.4. It is in autocommit by
default, and nothing needs setting.

```java
String url = "jdbc:postgresql://" + System.getenv("PGHOST") + ":"
    + System.getenv("PGPORT") + "/" + System.getenv("PGDATABASE");
Properties p = new Properties();
p.setProperty("user", System.getenv("PGUSER"));
try (Connection c = DriverManager.getConnection(url, p);
     PreparedStatement ps = c.prepareStatement(
         "SELECT id, qty, px, day, ts FROM trades WHERE qty >= ? AND sym = ? ORDER BY id")) {
  ps.setLong(1, 100);
  ps.setString(2, "AAPL");
  try (ResultSet rs = ps.executeQuery()) {
    while (rs.next())
      System.out.println(rs.getInt(1) + " " + rs.getTimestamp(5));
  }
}
```

The test runs twice: with the driver's defaults, where a statement run
five times is prepared on the server and its results asked for in binary,
and with `prepareThreshold=-1`, where that is so from the first run.

Tested: `Statement` and `PreparedStatement` with `setInt`, `setLong`,
`setString`, `setDouble`, `setBoolean`, `setDate`, `setTimestamp` and
`setNull`; `executeUpdate` with its count; `ResultSetMetaData`; and of
`DatabaseMetaData`: `getTables`, `getColumns`, `getSchemas`,
`getCatalogs`, `getTableTypes`, `getTypeInfo`, and `getPrimaryKeys`,
`getIndexInfo`, `getImportedKeys` and `getExportedKeys`, which are empty.
[Catalog](catalog.md#pgjdbc) has what each answers.

With `setAutoCommit(false)` the driver begins a transaction with the
first statement. Tested: reading and writing with `commit()`, and
`rollback()` after reading. `rollback()` after a write is an
`SQLException` with the state `0A000`, and the row stays.

## pgx

`test/drivers/pgx/main.go`, with pgx v5.7.1. Nothing needs setting; the
test runs with `PGSSLMODE=disable`.

```go
conn, err := pgx.Connect(ctx, "")
check(err)
defer conn.Close(ctx)

rows, err := conn.Query(ctx,
	"SELECT id FROM trades WHERE day >= $1 AND ts > $2 AND sym LIKE $3 ORDER BY id LIMIT $4",
	time.Date(2026, 7, 10, 0, 0, 0, 0, time.UTC),
	time.Date(2026, 7, 10, 0, 0, 0, 0, time.UTC), "%O%", int64(5))
check(err)
ids, err := pgx.CollectRows(rows, pgx.RowTo[int32])   // []int32{2}
```

pgx has every statement described before it binds it, and sends
parameters and takes results in binary. The types of the parameters and
of the columns are therefore told from the text of the statement alone;
see [SQL](sql.md#parameters-and-prepared-statements). A column whose type
the text does not tell, as in `SELECT $1`, is refused with SQLSTATE
`42P18`.

Tested: `QueryRow` and `Query` with parameters of `int32`, `int64`,
`float64`, `bool`, `string`, `time.Time` and `nil`; NULLs read into
pointers; grouped aggregates; `Exec` with `RowsAffected`; errors as
`*pgconn.PgError` with their code; `Ping`; `Begin` with `Commit`.

`Rollback` after a write is a `*pgconn.PgError` with the code `0A000`.
pgx closes the connection when a rollback fails, and the row stays.

## node-postgres

`test/drivers/node/index.js`, with `pg` 8. Nothing needs setting; the test
runs with `PGSSLMODE=disable`.

```js
import pg from "pg";

// int8 comes as a string by default, for it may not fit a number: read as one here.
pg.types.setTypeParser(20, (v) => Number(v));

const client = new pg.Client();
await client.connect();

let r = await client.query("SELECT id, sym FROM trades ORDER BY id LIMIT 1");
// r.rows: [{ Id: 1, Sym: "AAPL" }], named as the table has them

r = await client.query({
  text: "SELECT count(*) AS n FROM trades WHERE qty >= $1", values: [100], name: "at-least",
});
// r.rows[0].n: 3

const res = await client.query("SELECT 1 AS x; SELECT count(*) AS n FROM trades");
// several statements in one query: a result for each
await client.end();
```

Tested: text results by type, NULLs, parameters, `rowMode: "array"`, a
named statement prepared once and bound again, row counts, several
statements in one query, errors with their `code`, and `pg.Pool` with
several clients at once.

`client.query("BEGIN")`, `COMMIT` and `ROLLBACK` are answered. A
`ROLLBACK` after a write is rejected with the code `0A000`, and the row
stays.

## Prisma

`test/drivers/prisma/`, with Prisma 6. The table is made by plain DDL;
Prisma is told of it by a model written by hand in `schema.prisma`, and
never migrates. The test connects with `?sslmode=disable` in
`DATABASE_URL`.

```prisma
datasource db {
  provider = "postgresql"
  url      = env("DATABASE_URL")
}

model Order {
  id  BigInt   @id
  sym String
  qty BigInt
  px  Float
  day DateTime @db.Date
  ts  DateTime @db.Timestamp(6)
  ok  Boolean

  @@map("orders")
}
```

```js
await prisma.$executeRawUnsafe(
  "create table orders (id bigint, sym text, qty bigint, px float8, day date, ts timestamp, ok bool)");

const made = await prisma.order.create({ data: order(1) });   // read back by RETURNING
await prisma.order.findMany({ where: { qty: { gt: 20n } }, orderBy: { id: "asc" } });
await prisma.order.update({ where: { id: 2n }, data: { qty: 999n } });
await prisma.order.delete({ where: { id: 5n } });
```

Tested: `$queryRawUnsafe` and `$executeRawUnsafe`; `create`, `findUnique`,
`findMany` with `where`, `OR`, `NOT`, `in`, `startsWith`, `endsWith`,
`contains` with `mode: "insensitive"`, `distinct`, `orderBy`, `skip` and
`take`; `findFirst`, `count`, `groupBy`, `aggregate`; `update`, `delete`
and `deleteMany`; `createMany` and `updateMany`; a `$transaction` of
several queries, and of a function.

Prisma does `createMany`, `updateMany` and `$transaction` in a
transaction of its own. When one of them fails after it wrote, what it
wrote is not undone.

Migrations are not used: a migration writes keys.

## Npgsql

`test/drivers/npgsql/Program.cs`, with Npgsql 9.0.3. When it connects,
Npgsql reads the types of the database from `pg_proc` and `pg_range`,
which the catalog here cannot answer for. `Server Compatibility
Mode=NoTypeLoading` has it go without.

```csharp
var source = NpgsqlDataSource.Create(
    $"Host={Env("PGHOST")};Port={Env("PGPORT")};Username={Env("PGUSER")};" +
    $"Database={Env("PGDATABASE")};SSL Mode=Disable;Server Compatibility Mode=NoTypeLoading");
await using var conn = await source.OpenConnectionAsync();

await using (var cmd = new NpgsqlCommand(
    "SELECT count(*) FROM trades WHERE qty >= $1 AND sym <> $2", conn))
{
    cmd.Parameters.Add(new() { Value = 200L });
    cmd.Parameters.Add(new() { Value = "MSFT" });
    var n = (long)(await cmd.ExecuteScalarAsync())!;      // 1
}
```

Tested: a reader with `GetInt64`, `GetString`, `GetDouble`, `GetBoolean`,
`GetDateTime`, `GetFieldValue<DateOnly>` and `IsDBNull`; positional and
typed parameters; `PrepareAsync`; `ExecuteNonQueryAsync` with its count;
an `NpgsqlBatch` of several statements; errors as `PostgresException`
with `SqlState`; commands from the data source's pool, several at once.

`BeginTransactionAsync()` with `CommitAsync()` is tested. `RollbackAsync()`
after a write is a `PostgresException` with `0A000`, and the row stays.
A connection given back to the pool and taken again is tested: the
`DISCARD ALL` Npgsql sends to make it new is answered.

## Metabase

Metabase 0.65 connects, lists the tables and runs SQL typed into its
editor. Nothing needs setting to connect.

It reads the columns of a table, and the keys, inside `BEGIN READ ONLY`.
That was an error up to 0.2.0, so Metabase learned of no columns and its
query builder had none to offer. `BEGIN READ ONLY` is answered now, and
the statements Metabase sends inside it are each answered on their own;
that the query builder then shows the columns has not been checked with
Metabase itself.

Metabase is not driven by a test. The statements it sends to connect and
to learn of the tables are kept in `test/clients/metabase.sql`, with the
values it binds written in, and `make e2e` replays them and expects each
to be answered without an error. The statements of that transaction are
replayed outside one, as they were recorded.

## DBeaver

What DBeaver's PostgreSQL plugin asks to connect and to show the
databases, the schemas, the tables of a schema, their columns, the types
and the roles is answered.

This was not checked with the application. The statements in
`test/clients/dbeaver.sql` were put together from the source of the
plugin of DBeaver 26.3.0, not recorded from a session, and `make e2e`
replays them. DBeaver itself has not been tried against the service, so
nothing is known of what else it sends, nor of how it fares with no
transactions.
