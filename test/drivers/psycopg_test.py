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
):
    try:
        rows(sql, params)
        raise AssertionError(f"{sql}: no error")
    except psycopg.Error as e:
        same(e.sqlstate, state)
same(rows("SELECT 1"), [(1,)])

# Rows fetched a few at a time.
with conn.cursor() as cur:
    cur.execute("SELECT id FROM trades ORDER BY id")
    same(cur.fetchmany(3), [(1,), (2,), (3,)])
    same(cur.fetchmany(3), [(4,)])

conn.close()
