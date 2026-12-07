"""Messages no driver sends, written to the socket by hand.
   protocol_test.py PORT PASSWORD"""
import socket
import struct
import sys

port, password = int(sys.argv[1]), sys.argv[2].encode()


def msg(kind, body):
    return kind + struct.pack("!I", len(body) + 4) + body


def startup(sock):
    body = struct.pack("!I", 196608) + b"user\0test\0database\0test\0\0"
    sock.sendall(struct.pack("!I", len(body) + 4) + body)


def read(sock):
    """One message: its type and body; (None, b"") at the end."""
    head = b""
    while len(head) < 5:
        part = sock.recv(5 - len(head))
        if not part:
            return None, b""
        head += part
    size = struct.unpack("!I", head[1:])[0] - 4
    body = b""
    while len(body) < size:
        part = sock.recv(size - len(body))
        if not part:
            return None, b""
        body += part
    return head[:1], body


def until(sock, kind):
    while True:
        k, body = read(sock)
        if k == kind or k is None:
            return k, body


def connect(login=True):
    sock = socket.create_connection(("127.0.0.1", port), timeout=10)
    startup(sock)
    k, _ = read(sock)
    assert k == b"R", k
    if login:
        sock.sendall(msg(b"p", password + b"\0"))
        k, _ = until(sock, b"Z")
        assert k == b"Z", k
    return sock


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



# ---- The extended protocol, message by message ----

def code(body):
    """The SQLSTATE of an ErrorResponse."""
    for field in body.split(b"\0"):
        if field[:1] == b"C":
            return field[1:].decode()
    return None


def parse(name, sql, oids=()):
    return msg(b"P", name + b"\0" + sql + b"\0" + struct.pack("!H", len(oids))
               + b"".join(struct.pack("!I", o) for o in oids))


def bind(portal, stmt, params=(), formats=(), results=()):
    body = portal + b"\0" + stmt + b"\0" + struct.pack("!H", len(formats))
    body += b"".join(struct.pack("!H", f) for f in formats)
    body += struct.pack("!H", len(params))
    for v in params:
        body += struct.pack("!i", -1) if v is None else struct.pack("!i", len(v)) + v
    body += struct.pack("!H", len(results)) + b"".join(struct.pack("!H", f) for f in results)
    return msg(b"B", body)


def describe(kind, name):
    return msg(b"D", kind + name + b"\0")


def close(kind, name):
    return msg(b"C", kind + name + b"\0")


def execute(portal, rows=0):
    return msg(b"E", portal + b"\0" + struct.pack("!i", rows))


SYNC = msg(b"S", b"")


def query(sql):
    return msg(b"Q", sql + b"\0")


def answer(sock, *messages):
    """Send, and read to ReadyForQuery: the kinds as a string, the bodies."""
    sock.sendall(b"".join(messages))
    kinds, bodies = "", []
    while True:
        k, body = read(sock)
        assert k is not None, kinds
        kinds += k.decode()
        bodies.append(body)
        if k == b"Z":
            return kinds, bodies


def fails(sock, state, *messages):
    """The messages end in one error of that SQLSTATE, and what is behind
    the failing one is passed over until Sync."""
    kinds, bodies = answer(sock, *messages, SYNC)
    assert kinds.endswith("EZ") and code(bodies[-2]) == state, (kinds, bodies[-2])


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
