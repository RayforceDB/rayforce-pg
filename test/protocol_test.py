"""Messages no driver sends, written to the socket by hand.
   protocol_test.py PORT PASSWORD"""
import struct
import sys

from pgproto import (SYNC, answer, bind, close, code, describe, execute, fails, msg, parse,
                     query, read, until)
import pgproto

port, password = int(sys.argv[1]), sys.argv[2].encode()


def connect(login=True):
    return pgproto.connect(port, password if login else None)


# Before it has logged in a client may not send a message of any size: the
# claim alone, with no body behind it, is refused.
sock = connect(login=False)
sock.sendall(b"p" + struct.pack("!I", 200 * 1024 * 1024))
k, body = read(sock)
assert k == b"E" and b"08P01" in body, (k, body)
assert read(sock)[0] is None
sock.close()

# A message of type 0 is no Close.
sock = connect()
sock.sendall(msg(b"P", b"keep\0SELECT 1\0\0\0") + msg(b"S", b""))
assert until(sock, b"Z")[0] == b"Z"
sock.sendall(msg(b"\0", b"Skeep\0"))
k, body = read(sock)
assert k == b"E" and b"0A000" in body, (k, body)
sock.close()

# A statement of 40000 parameters is described with as many types.
sock = connect()
n = 40000
sock.sendall(msg(b"P", b"\0SELECT 1\0" + struct.pack("!H", n) + struct.pack("!I", 23) * n)
             + msg(b"D", b"S\0") + msg(b"S", b""))
assert read(sock)[0] == b"1"
k, body = read(sock)
assert k == b"t" and len(body) == 2 + 4 * n and body[:2] == struct.pack("!H", n), (k, len(body))
assert until(sock, b"Z")[0] == b"Z"
sock.close()


sock = connect()
ids = b"SELECT id FROM trades ORDER BY id"

# Rows a few at a time: a portal is suspended, and goes on where it was.
kinds, bodies = answer(sock, parse(b"", ids), bind(b"", b""), execute(b"", 3),
                       execute(b"", 3), SYNC)
assert kinds == "12DDDsDCZ", kinds
assert bodies[-2] == b"SELECT 1\0", bodies[-2]
kinds, bodies = answer(sock, parse(b"", ids), bind(b"", b""), execute(b"", 4), SYNC)
assert kinds == "12DDDDCZ" and bodies[-2] == b"SELECT 4\0", (kinds, bodies[-2])

# A portal does not outlive Sync, a named statement does.
kinds, _ = answer(sock, parse(b"ids", ids), bind(b"p", b"ids"), SYNC)
assert kinds == "12Z", kinds
fails(sock, "34000", execute(b"p"))
kinds, _ = answer(sock, bind(b"p", b"ids"), describe(b"P", b"p"), execute(b"p"), SYNC)
assert kinds == "2TDDDDCZ", kinds

# A result column by column: the first in binary, the second in text.
kinds, bodies = answer(sock, parse(b"", b"SELECT id, sym FROM trades WHERE id = 1"),
                       bind(b"", b"", results=(1, 0)), execute(b""), SYNC)
assert kinds == "12DCZ", kinds
assert bodies[2] == struct.pack("!HiIi", 2, 4, 1, 4) + b"AAPL", bodies[2]

# What a failing message leaves behind it is not run.
fails(sock, "42P05", parse(b"ids", ids), bind(b"", b"ids"), execute(b""))
fails(sock, "42601", parse(b"", b"SELECT 1; SELECT 2"))
fails(sock, "42703", parse(b"", b"SELECT nope FROM trades"))
fails(sock, "26000", bind(b"", b"nope"))
fails(sock, "26000", describe(b"S", b"nope"))
fails(sock, "34000", describe(b"P", b"nope"))
fails(sock, "34000", execute(b"nope"))

# Parameters: too few, and one that is not its type's binary form.
by_qty = parse(b"", b"SELECT id FROM trades WHERE qty = $1")
fails(sock, "08P01", by_qty, bind(b"", b""))
fails(sock, "08P01", by_qty, bind(b"", b"", params=(b"1", b"2")))
fails(sock, "22P03", by_qty, bind(b"", b"", params=(b"abc",), formats=(1,)))
fails(sock, "22P02", by_qty, bind(b"", b"", params=(b"abc",)))
kinds, bodies = answer(sock, by_qty, bind(b"", b"", params=(struct.pack("!q", 200),),
                                          formats=(1,)), execute(b""), SYNC)
assert kinds == "12DCZ" and bodies[2].endswith(b"2"), (kinds, bodies[2])
kinds, _ = answer(sock, by_qty, bind(b"", b"", params=(None,)), execute(b""), SYNC)
assert kinds == "12DCZ", kinds  # NULL = NULL holds in rayforce: the row with no qty

# Described after Bind, a statement's rows come as the types that told: a
# sum of int4 was told as int8, eight bytes, though the result is int4.
wide = parse(b"", b'SELECT "Id" + "Id" FROM "Trades" WHERE "Id" = 1')
for early in (True, False):
    d = describe(b"S", b"")
    b = bind(b"", b"", results=(1,))
    kinds, bodies = answer(sock, wide, *((d, b) if early else (b, d)), execute(b""), SYNC)
    row = bodies[kinds.index("D")]
    assert kinds.count("T") == 1 and row == struct.pack("!HiQ", 1, 8, 2), (early, kinds, row)

# SHOW is tagged without the number of its rows; a name rayforce holds is
# refused as an object that is there already.
kinds, bodies = answer(sock, query(b"SHOW server_version"))
assert kinds == "TDCZ" and bodies[2] == b"SHOW\0", (kinds, bodies[2])
kinds, bodies = answer(sock, query(b"CREATE TABLE count (a int)"))
assert kinds == "EZ" and code(bodies[0]) == "42710" and b"domain" not in bodies[0], bodies[0]

# DEALLOCATE as a prepared statement: described, bound and run.
answer(sock, parse(b"gone", b"SELECT 1"), SYNC)
kinds, bodies = answer(sock, parse(b"d", b"DEALLOCATE gone"), describe(b"S", b"d"),
                       bind(b"", b"d"), execute(b"", 0), SYNC)
assert kinds == "1tn2CZ" and bodies[4] == b"DEALLOCATE\0", (kinds, bodies)
fails(sock, "26000", bind(b"", b"gone"))
answer(sock, close(b"S", b"d"), SYNC)

# Describing a portal does not run a statement that writes: Execute does.
answer(sock, query(b"CREATE TABLE once (a int)"))
kinds, bodies = answer(sock, parse(b"", b"INSERT INTO once VALUES (1) RETURNING a"),
                       bind(b"", b""), describe(b"P", b""), SYNC)
assert kinds == "12TZ", kinds
kinds, bodies = answer(sock, query(b"SELECT count(*) FROM once"))
assert kinds == "TDCZ" and bodies[1].endswith(b"0"), bodies[1]
kinds, bodies = answer(sock, parse(b"", b"INSERT INTO once VALUES (1) RETURNING a"),
                       bind(b"", b""), describe(b"P", b""), execute(b"", 0), SYNC)
assert kinds == "12TDCZ" and bodies[4] == b"INSERT 0 1\0", (kinds, bodies)
kinds, bodies = answer(sock, query(b"SELECT count(*) FROM once"))
assert bodies[1].endswith(b"1"), bodies[1]
answer(sock, query(b"DROP TABLE once"))

# After an error everything is passed over until Sync, a Query too.
kinds, bodies = answer(sock, parse(b"", b"SELEC"), query(b"CREATE TABLE never (a int)"), SYNC)
assert kinds == "EZ", kinds
kinds, bodies = answer(sock, query(b"SELECT * FROM never"))
assert kinds == "EZ" and code(bodies[0]) == "42P01", bodies[0]

# A parameter in the ON of an outer join is one of the statement's.
kinds, bodies = answer(sock, parse(b"", b"SELECT a.id FROM trades a LEFT JOIN trades b "
                                        b"ON a.id = b.id AND b.id > $1 ORDER BY a.id"),
                       describe(b"S", b""), bind(b"", b"", [b"100"]), execute(b"", 0), SYNC)
assert kinds[:3] == "1tT" and kinds[-2:] == "CZ" and "E" not in kinds, kinds
assert bodies[1][:2] == struct.pack("!H", 1), bodies[1]

# A parameter in a subquery is one of the statement's, in IN, in EXISTS made
# IN, and in one asked for its value.
kinds, bodies = answer(sock, parse(b"", b"SELECT id FROM trades t WHERE id IN (SELECT id FROM "
                                        b"trades WHERE qty > $1) AND EXISTS (SELECT 1 FROM "
                                        b"trades u WHERE u.id = t.id AND u.id < $2) AND id >= "
                                        b"(SELECT min(id) FROM trades WHERE id > $3) ORDER BY id"),
                       describe(b"S", b""), bind(b"", b"", [b"50", b"4", b"1"]), execute(b"", 0),
                       SYNC)
assert kinds == "1tT2DCZ", (kinds, bodies)
assert bodies[1] == struct.pack("!HIII", 3, 20, 23, 23), bodies[1]
assert bodies[4].endswith(b"2"), bodies[4]

# And in one tied to the row around it by a column, which is joined to it.
kinds, bodies = answer(sock, parse(b"", b"SELECT id, (SELECT count(*) FROM trades u WHERE u.id = "
                                        b"t.id AND u.qty > $1) FROM trades t WHERE EXISTS (SELECT "
                                        b"1 FROM trades u WHERE u.id = t.id AND u.sym = t.sym AND "
                                        b"u.id < $2) ORDER BY id"),
                       describe(b"S", b""), bind(b"", b"", [b"50", b"3"]), execute(b"", 0), SYNC)
assert kinds == "1tT2DDCZ", (kinds, bodies)
assert bodies[1] == struct.pack("!HII", 2, 20, 23), bodies[1]

# What a statement is described as is what its rows come as: a client that
# asks of the statement alone, and in binary, is not refused its rows.
answer(sock, query(b"CREATE TABLE mixed (h smallint, a int, b bigint, f float8, r real, "
                   b"d date, ts timestamp, tm time)"))
answer(sock, query(b"INSERT INTO mixed VALUES (1, 2, 3, 0.5, 1.5, '2024-02-29', "
                   b"'2024-02-29 12:00:00', '06:06:06')"))
for columns, oids in ((b"h + h, a + a, a * h, r + r, r * r, -a, -h", (20, 20, 20, 701, 701, 23, 21)),
                      (b"d - d, ts - ts, tm - tm, d + tm, d + 1, 1 + d",
                       (23, 1186, 1186, 1114, 1082, 1082)),
                      (b"CASE WHEN a > 3 THEN 1 ELSE 0.5 END, CASE WHEN a > 3 THEN a ELSE f END, "
                       b"coalesce(a, f), CASE WHEN a > 3 THEN a ELSE b END, coalesce(h, a), "
                       b"CASE WHEN a > 3 THEN h END", (701, 701, 701, 20, 20, 21)),
                      (b"'12'::smallint, '12'::int, '7'::real, '7'::float8, a::smallint, "
                       b"f::int, f::real", (21, 23, 700, 701, 21, 23, 700))):
    kinds, bodies = answer(sock, parse(b"", b"SELECT " + columns + b" FROM mixed"),
                           describe(b"S", b""), bind(b"", b"", results=[1]), execute(b"", 0), SYNC)
    assert kinds == "1tT2DCZ", (columns, kinds, bodies)
    told = bodies[2]
    got = []
    at = 2
    for _ in range(struct.unpack("!H", told[:2])[0]):
        at = told.index(b"\0", at) + 1
        got.append(struct.unpack("!I", told[at + 6:at + 10])[0])
        at += 18
    assert tuple(got) == oids, (columns, got)
answer(sock, query(b"DROP TABLE mixed"))

# A parameter that divides, or is divided, is an integer as the other is.
kinds, bodies = answer(sock, parse(b"", b"SELECT 7 / $1, $2 % 7"),
                       bind(b"", b"", [b"2", b"10"]), execute(b"", 0), SYNC)
assert kinds == "12DCZ" and bodies[2] == b"\0\2\0\0\0\x013\0\0\0\x013", bodies[2]

# Statements that give no rows, and the empty one.
kinds, bodies = answer(sock, parse(b"", b"CREATE TABLE proto (g uuid, n int)"),
                       describe(b"S", b""), bind(b"", b""), describe(b"P", b""),
                       execute(b""), SYNC)
assert kinds == "1tn2nCZ" and bodies[-2] == b"CREATE TABLE\0", (kinds, bodies[-2])
kinds, _ = answer(sock, parse(b"", b""), bind(b"", b""), execute(b""), SYNC)
assert kinds == "12IZ", kinds
kinds, _ = answer(sock, msg(b"H", b""), SYNC)
assert kinds == "Z", kinds

# An error of rayforce's own, as it runs the statement: in both protocols,
# when the portal is described and when it is executed.
bad_uuid = parse(b"", b"SELECT n FROM proto WHERE g = $1")
fails(sock, "22023", bad_uuid, bind(b"", b"", params=(b"zzz",)), execute(b""))
fails(sock, "22023", bad_uuid, bind(b"", b"", params=(b"zzz",)), describe(b"P", b""),
      execute(b""))
kinds, bodies = answer(sock, query(b"SELECT n FROM proto WHERE g = 'zzz'; SELECT 1"))
assert kinds == "EZ" and code(bodies[0]) == "22023", (kinds, bodies[0])
kinds, bodies = answer(sock, query(b"INSERT INTO proto VALUES ('zzz', 1)"))
assert kinds == "EZ" and code(bodies[0]) == "22023", (kinds, bodies[0])

# Close and DEALLOCATE forget a statement; neither minds one that is not there
# but DEALLOCATE.
kinds, _ = answer(sock, close(b"S", b"ids"), close(b"S", b"ids"), close(b"P", b"nope"), SYNC)
assert kinds == "333Z", kinds
fails(sock, "26000", bind(b"", b"ids"))
kinds, _ = answer(sock, parse(b"a", ids), parse(b"b", ids), SYNC)
assert kinds == "11Z", kinds
kinds, bodies = answer(sock, parse(b"", b"DEALLOCATE a"), bind(b"", b""), execute(b""), SYNC)
assert kinds == "12CZ" and bodies[2] == b"DEALLOCATE\0", (kinds, bodies[2])
fails(sock, "26000", describe(b"S", b"a"))
fails(sock, "26000", parse(b"", b"DEALLOCATE a"), bind(b"", b""), execute(b""))
kinds, bodies = answer(sock, query(b"DEALLOCATE nope"))
assert kinds == "EZ" and code(bodies[0]) == "26000", kinds
kinds, _ = answer(sock, query(b"DEALLOCATE ALL"))
assert kinds == "CZ", kinds
fails(sock, "26000", describe(b"S", b"b"))
kinds, _ = answer(sock, query(b"DROP TABLE proto"))
assert kinds == "CZ", kinds

# ReadyForQuery tells where the client's transaction stands: I for none,
# T inside one, E inside one that failed.
def state(sock, *messages):
    kinds, bodies = answer(sock, *messages)
    return kinds, bodies[-1].decode(), bodies


def same(got, want):
    assert got == want, (got, want)


tx = connect()
same(state(tx, query(b"SELECT 1"))[1], "I")
same(state(tx, query(b"CREATE TABLE ptx (a int)"))[1], "I")
kinds, at, bodies = state(tx, query(b"BEGIN"))
same((kinds, at, bodies[0]), ("CZ", "T", b"BEGIN\0"))
# One begun inside another goes on as it was.
same(state(tx, query(b"BEGIN"))[:2], ("CZ", "T"))
same(state(tx, query(b"SELECT a FROM ptx"))[:2], ("TCZ", "T"))
kinds, at, bodies = state(tx, query(b"COMMIT"))
same((kinds, at, bodies[0]), ("CZ", "I", b"COMMIT\0"))
# COMMIT and ROLLBACK of no transaction are answered.
same(state(tx, query(b"COMMIT"))[:2], ("CZ", "I"))
same(state(tx, query(b"ROLLBACK"))[:2], ("CZ", "I"))

# A statement that fails leaves the transaction failed: nothing is run,
# not even what could not be read, until it is ended; and COMMIT of it is
# answered ROLLBACK.
same(state(tx, query(b"BEGIN; SELECT nope FROM ptx; SELECT 1"))[:2], ("CEZ", "E"))
for sql in (b"SELECT 1", b"INSERT INTO ptx VALUES (9)", b"SELECT nope", b"BEGIN"):
    kinds, at, bodies = state(tx, query(sql))
    same((kinds, at, code(bodies[0])), ("EZ", "E", "25P02"))
same(state(tx, query(b""))[:2], ("IZ", "E"))  # the empty query is no statement
kinds, at, bodies = state(tx, query(b"COMMIT"))
same((kinds, at, bodies[0]), ("CZ", "I", b"ROLLBACK\0"))
same(state(tx, query(b"SELECT count(*) FROM ptx"))[2][1], struct.pack("!Hi", 1, 1) + b"0")
# A text that does not parse fails the transaction as well.
same(state(tx, query(b"BEGIN"))[1], "T")
kinds, at, bodies = state(tx, query(b"SELEC 1"))
same((kinds, at, code(bodies[0])), ("EZ", "E", "42601"))
same(state(tx, query(b"ROLLBACK"))[:2], ("CZ", "I"))
# An isolation level is refused in SET TRANSACTION as it is in BEGIN, and the
# refusal fails the transaction; each statement is a Query of its own.
same(state(tx, query(b"BEGIN"))[1], "T")
kinds, at, bodies = state(tx, query(b"SET TRANSACTION ISOLATION LEVEL SERIALIZABLE"))
same((kinds, at, code(bodies[0])), ("EZ", "E", "0A000"))
assert b"the isolation level SERIALIZABLE is not supported" in bodies[0], bodies[0]
kinds, at, bodies = state(tx, query(b"SELECT 1"))
same((kinds, at, code(bodies[0])), ("EZ", "E", "25P02"))
kinds, at, bodies = state(tx, query(b"ROLLBACK"))
same((kinds, at, bodies[0]), ("CZ", "I", b"ROLLBACK\0"))
same(state(tx, query(b"SELECT 1"))[:2], ("TDCZ", "I"))
# READ COMMITTED, which a client has, is taken and the transaction goes on.
same(state(tx, query(b"BEGIN"))[1], "T")
kinds, at, bodies = state(tx, query(b"SET TRANSACTION ISOLATION LEVEL READ COMMITTED"))
same((kinds, at, bodies[0]), ("CZ", "T", b"SET\0"))
same(state(tx, query(b"SELECT 1"))[:2], ("TDCZ", "T"))
same(state(tx, query(b"ROLLBACK"))[:2], ("CZ", "I"))

# What is written is there at once. A ROLLBACK after a write is an error,
# and ends the transaction; so is the COMMIT of one that failed after it.
same(state(tx, query(b"BEGIN; INSERT INTO ptx VALUES (1)"))[:2], ("CCZ", "T"))
kinds, at, bodies = state(tx, query(b"ROLLBACK"))
same((kinds, at, code(bodies[0])), ("EZ", "I", "0A000"))
same(state(tx, query(b"BEGIN; INSERT INTO ptx VALUES (2); SELECT nope FROM ptx"))[:2],
     ("CCEZ", "E"))
kinds, at, bodies = state(tx, query(b"COMMIT"))
same((kinds, at, code(bodies[0])), ("EZ", "I", "0A000"))
same(state(tx, query(b"SELECT count(*) FROM ptx"))[2][1], struct.pack("!Hi", 1, 1) + b"2")
# A write that fails has written nothing to undo.
same(state(tx, query(b"BEGIN; INSERT INTO ptx VALUES ('x')"))[:2], ("CEZ", "E"))
same(state(tx, query(b"ROLLBACK"))[:2], ("CZ", "I"))

# READ ONLY: a read is answered, a write refused, of data and of tables.
same(state(tx, query(b"BEGIN READ ONLY; SELECT a FROM ptx"))[:2], ("CTDDCZ", "T"))
kinds, at, bodies = state(tx, query(b"DELETE FROM ptx"))
same((kinds, at, code(bodies[0])), ("EZ", "E", "25006"))
same(state(tx, query(b"ROLLBACK; START TRANSACTION READ ONLY"))[:2], ("CCZ", "T"))
kinds, at, bodies = state(tx, query(b"CREATE TABLE ptx2 (a int)"))
same((kinds, at, code(bodies[0])), ("EZ", "E", "25006"))
assert b"CREATE TABLE in a read-only" in bodies[0], bodies[0]
same(state(tx, query(b"END"))[:2], ("CZ", "I"))
# The next transaction is not read only for that.
same(state(tx, query(b"BEGIN; INSERT INTO ptx VALUES (3); COMMIT"))[:2], ("CCCZ", "I"))

# The extended protocol: BEGIN and what follows it in one batch, as pgjdbc
# sends them; Sync tells the state.
kinds, at, bodies = state(tx, parse(b"", b"BEGIN"), bind(b"", b""), execute(b""),
                          parse(b"", b"SELECT count(*) FROM ptx"), bind(b"", b""),
                          describe(b"P", b""), execute(b""), SYNC)
same((kinds, at, bodies[2]), ("12C12TDCZ", "T", b"BEGIN\0"))
same(state(tx, parse(b"", b"COMMIT"), bind(b"", b""), execute(b""), SYNC)[:2], ("12CZ", "I"))
# An error fails the transaction at Sync. Then a statement is refused
# when it is parsed, and when one parsed before is bound.
same(state(tx, parse(b"keep", b"SELECT a FROM ptx"), SYNC)[:2], ("1Z", "I"))
same(state(tx, query(b"BEGIN"))[1], "T")
kinds, at, bodies = state(tx, bind(b"", b"none"), SYNC)
same((kinds, at, code(bodies[0])), ("EZ", "E", "26000"))
for messages in ((parse(b"", b"SELECT 1"),), (bind(b"", b"keep"),)):
    kinds, at, bodies = state(tx, *messages, SYNC)
    same((kinds, at, code(bodies[0])), ("EZ", "E", "25P02"))
kinds, at, bodies = state(tx, parse(b"", b"COMMIT"), bind(b"", b""), execute(b""), SYNC)
same((kinds, at, bodies[2]), ("12CZ", "I", b"ROLLBACK\0"))
# A write inside a transaction that only reads is refused when it is run.
kinds, at, bodies = state(tx, parse(b"", b"BEGIN READ ONLY"), bind(b"", b""), execute(b""),
                          parse(b"", b"INSERT INTO ptx VALUES ($1)"), bind(b"", b"", (b"4",)),
                          execute(b""), SYNC)
same((kinds, at, code(bodies[-2])), ("12C12EZ", "E", "25006"))
# A ROLLBACK after a write, bound and run.
same(state(tx, query(b"ROLLBACK; BEGIN; INSERT INTO ptx VALUES (5)"))[:2], ("CCCZ", "T"))
kinds, at, bodies = state(tx, parse(b"", b"ROLLBACK"), bind(b"", b""), execute(b""), SYNC)
same((kinds, at, code(bodies[2])), ("12EZ", "I", "0A000"))
# What a pool sends to make a connection new: the statements are forgotten.
kinds, at, bodies = state(tx, query(b"DISCARD ALL"))
same((kinds, at, bodies[0]), ("CZ", "I", b"DISCARD ALL\0"))
fails(tx, "26000", bind(b"", b"keep"))
same(state(tx, query(b"DROP TABLE ptx"))[:2], ("CZ", "I"))
tx.close()

# A message that is not whole in itself ends the connection.
for broken in (msg(b"P", b"no end"), msg(b"B", b"\0\0\0"), msg(b"E", b"\0"),
               msg(b"D", b""), msg(b"C", b"X")):
    bad = connect()
    bad.sendall(broken)
    k, body = read(bad)
    assert k == b"E" and code(body) == "08P01", (broken, k, body)
    assert read(bad)[0] is None
    bad.close()
sock.close()

print("protocol: ok")
