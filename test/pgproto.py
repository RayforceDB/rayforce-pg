"""The PostgreSQL protocol by hand, for the tests that send what no driver
does."""
import socket
import struct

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


def connect(port, password=None):
    """A connection to the service, logged in if a password is given."""
    sock = socket.create_connection(("127.0.0.1", port), timeout=10)
    startup(sock)
    k, _ = read(sock)
    assert k == b"R", k
    if password is not None:
        sock.sendall(msg(b"p", password + b"\0"))
        k, _ = until(sock, b"Z")
        assert k == b"Z", k
    return sock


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
