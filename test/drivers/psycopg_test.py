"""psycopg 3 against rayforce-pg: parameters, prepared statements, binary."""
import datetime
import os
import uuid

import psycopg

conn = psycopg.connect(autocommit=True)


def rows(sql, params=None, **kw):
    with conn.cursor(**{k: v for k, v in kw.items() if k == "binary"}) as cur:
        cur.execute(sql, params, **{k: v for k, v in kw.items() if k != "binary"})
        return cur.fetchall()


def same(got, want):
    assert got == want, f"got {got!r}, want {want!r}"


first = (1, "AAPL", 100, 1.5, datetime.date(2026, 7, 10),
         datetime.datetime(2026, 7, 10, 9, 30, 0, 123456), True, "first")
cols = "SELECT id, sym, qty, px, day, ts, ok, note FROM trades"

# Text and binary results, with the types the driver maps them to.
for binary in (False, True):
    same(rows(cols + " WHERE id = 1", binary=binary), [first])
    same(rows(cols + " WHERE id = 3", binary=binary),
         [(3, None, None, None, None, None, True, "third row")])

# Parameters by where they stand: text and binary.
for binary in (False, True):
    same(rows(cols + " WHERE id = %s", (1,), binary=binary), [first])
    same(rows("SELECT id FROM trades WHERE sym = %s", ("GOOG",), binary=binary), [(2,)])
    same(rows("SELECT id FROM trades WHERE px > %s ORDER BY id", (2.0,), binary=binary),
         [(2,), (4,)])
    same(rows("SELECT id FROM trades WHERE day = %s", (datetime.date(2026, 7, 11),),
              binary=binary), [(2,)])
    same(rows("SELECT id FROM trades WHERE ts > %s",
              (datetime.datetime(2026, 7, 10, 12),), binary=binary), [(2,)])
    same(rows("SELECT id FROM trades WHERE ok = %s AND qty IN (%s, %s) ORDER BY id",
              (False, 200, 400), binary=binary), [(2,), (4,)])
    same(rows("SELECT id FROM trades WHERE note LIKE %s", ("th%",), binary=binary), [(3,)])
    same(rows("SELECT id FROM trades ORDER BY id LIMIT %s OFFSET %s", (2, 1),
              binary=binary), [(2,), (3,)])
    same(rows("SELECT qty + %s FROM trades WHERE id = %s", (-5, 1), binary=binary), [(95,)])

# A prepared statement, run again with other values.
for qty, want in ((100, 1), (400, 4), (100, 1)):
    same(rows("SELECT id FROM trades WHERE qty = %s", (qty,), prepare=True), [(want,)])

# A text with a quote and a backslash goes through as it is.
same(rows("SELECT id FROM trades WHERE note = %s", ("it's \\ \"odd\"",)), [])

# Statements that change data, and their row counts.
with conn.cursor() as cur:
    cur.execute("CREATE TABLE drv (a int, b text, c float8, d date, e timestamp, f bool, g uuid)")
    u = uuid.UUID("e49a3eb4-5a61-488a-a195-b430d0cce14c")
    row = (1, "x'y", 1.5, datetime.date(2026, 1, 2),
           datetime.datetime(2026, 1, 2, 3, 4, 5, 6), True, u)
    cur.execute("INSERT INTO drv VALUES (%s, %s, %s, %s, %s, %s, %s)", row)
    same(cur.rowcount, 1)
    cur.executemany("INSERT INTO drv (a, b, f, g) VALUES (%s, %s, %s, %s)",
                    [(2, "two", False, u), (3, None, True, u)])
    same(rows("SELECT a, b, c, d, e, f, g FROM drv ORDER BY a", binary=True),
         [row, (2, "two", None, None, None, False, u), (3, None, None, None, None, True, u)])
    # A list goes as an array, in text and in binary.
    same(rows("SELECT a FROM drv WHERE a = ANY(%s) ORDER BY a", ([1, 3, 9],)), [(1,), (3,)])
    cur.execute("SELECT a FROM drv WHERE a = ANY(%s) AND b = ANY(%s)", ([1, 2], ["two", 'x"y, z']),
                binary=True)
    same(cur.fetchall(), [(2,)])
    same(rows("SELECT a FROM drv WHERE a = ANY(%s)", ([],)), [])
    cur.execute("UPDATE drv SET c = %s WHERE a > %s", (9.5, 1))
    same(cur.rowcount, 2)
    cur.execute("DELETE FROM drv WHERE b = %s", ("two",))
    same(cur.rowcount, 1)
    same(rows("SELECT a, c FROM drv ORDER BY a"), [(1, 1.5), (3, 9.5)])
    cur.execute("DROP TABLE drv")

# Errors arrive as errors, and the connection goes on.
for sql, params, state in (
    ("SELECT nope FROM trades", None, "42703"),
    ("SELECT id FROM trades WHERE qty = %s", ("abc",), "22P02"),
    ("SELEC 1", None, "42601"),
    ("SELECT id FROM trades WHERE px = %s", (float("nan"),), "0A000"),
    ("SELECT id FROM trades WHERE px < %s", (float("inf"),), "0A000"),
):
    try:
        rows(sql, params)
        raise AssertionError(f"{sql}: no error")
    except psycopg.Error as e:
        same(e.sqlstate, state)
same(rows("SELECT 1"), [(1,)])

# A statement described before it is bound, as pgx and others do: the types
# of its parameters and columns come from its text alone, and the rows are
# then asked for in binary with no description of the portal.
pg = conn.pgconn
res = pg.prepare(b"s1", b"SELECT id, qty, px * 2, day, sym, count(*) FROM trades "
                        b"WHERE qty > $1 AND sym <> $2 GROUP BY id, qty, px, day, sym "
                        b"ORDER BY id LIMIT $3")
same(res.status, psycopg.pq.ExecStatus.COMMAND_OK)
res = pg.describe_prepared(b"s1")
same([res.param_type(i) for i in range(res.nparams)], [20, 25, 20])
same([res.ftype(i) for i in range(res.nfields)], [23, 20, 701, 1082, 25, 20])
same([res.fname(i) for i in range(res.nfields)],
     [b"Id", b"Qty", b"?column?", b"Day", b"Sym", b"count"])
res = pg.exec_prepared(b"s1", [(150).to_bytes(8, "big"), b"none", (1).to_bytes(8, "big")],
                       [1, 0, 1], 1)
same(res.status, psycopg.pq.ExecStatus.TUPLES_OK)
same([res.get_value(0, i) for i in range(6)],
     [(2).to_bytes(4, "big"), (200).to_bytes(8, "big"), bytes.fromhex("4012000000000000"),
      (9688).to_bytes(4, "big"), b"GOOG", (1).to_bytes(8, "big")])
res = pg.exec_(b"DEALLOCATE s1")
same(res.status, psycopg.pq.ExecStatus.COMMAND_OK)
same(pg.describe_prepared(b"s1").status, psycopg.pq.ExecStatus.FATAL_ERROR)

# A column whose type the text does not tell is refused, not guessed.
res = pg.prepare(b"s2", b"SELECT $1 FROM trades")
same(pg.describe_prepared(b"s2").error_field(psycopg.pq.DiagnosticField.SQLSTATE), b"42P18")

# Rows fetched a few at a time.
with conn.cursor() as cur:
    cur.execute("SELECT id FROM trades ORDER BY id")
    same(cur.fetchmany(3), [(1,), (2,), (3,)])
    same(cur.fetchmany(3), [(4,)])

conn.close()

# Without autocommit psycopg begins a transaction before the first
# statement. It is answered, and what is written in it is there at once.
conn = psycopg.connect()
status = psycopg.pq.TransactionStatus


def refused(state, fn):
    try:
        fn()
    except psycopg.Error as e:
        same(e.sqlstate, state)
    else:
        raise AssertionError("no error, where %s was to come" % state)


with conn.cursor() as cur:
    cur.execute("SELECT count(*) FROM trades")
    same(cur.fetchone(), (4,))
    same(conn.info.transaction_status, status.INTRANS)
    conn.commit()
    same(conn.info.transaction_status, status.IDLE)
    cur.execute("CREATE TABLE drvtx (a int)")
    cur.execute("INSERT INTO drvtx VALUES (%s)", (1,))
    conn.commit()

    # Nothing was written, so there is nothing to undo.
    cur.execute("SELECT a FROM drvtx")
    same(cur.fetchall(), [(1,)])
    conn.rollback()

    # What was written cannot be undone: the rollback says so, the
    # transaction is ended, and the row is there.
    cur.execute("INSERT INTO drvtx VALUES (2)")
    refused("0A000", conn.rollback)
    same(conn.info.transaction_status, status.IDLE)
    cur.execute("SELECT count(*) FROM drvtx")
    same(cur.fetchone(), (2,))
    conn.commit()

    # After an error nothing is run until the transaction is ended.
    refused("42703", lambda: cur.execute("SELECT nope FROM drvtx"))
    same(conn.info.transaction_status, status.INERROR)
    refused("25P02", lambda: cur.execute("SELECT 1"))
    conn.rollback()
    same(conn.info.transaction_status, status.IDLE)

    # A transaction that only reads does not write.
    conn.read_only = True
    cur.execute("SELECT count(*) FROM drvtx")
    same(cur.fetchone(), (2,))
    refused("25006", lambda: cur.execute("INSERT INTO drvtx VALUES (3)"))
    conn.rollback()
    conn.read_only = False

    # A block is a transaction; one inside another is a savepoint, and
    # there are none.
    with conn.transaction():
        cur.execute("INSERT INTO drvtx VALUES (3)")
    same(conn.info.transaction_status, status.IDLE)

    def nested():
        with conn.transaction():
            with conn.transaction():
                cur.execute("SELECT 1")

    refused("0A000", nested)
    cur.execute("DROP TABLE drvtx")
    conn.commit()
conn.close()
