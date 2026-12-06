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

print("protocol: ok")
