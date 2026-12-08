"""The service where things go wrong around it, and with more than one client.
   service_test.py RAYFORCE RAYFORCE_PG"""
import os
import resource
import signal
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time
import warnings

from pgproto import (SYNC, answer, bind, code, connect, describe, execute, fails, msg, parse,
                     query, read, startup)

rayforce, rayforce_pg = sys.argv[1], sys.argv[2]
# Room for as many sockets as the service has clients, here and in it.
resource.setrlimit(resource.RLIMIT_NOFILE, (1024, resource.getrlimit(resource.RLIMIT_NOFILE)[1]))

here = os.path.dirname(os.path.abspath(__file__))
ray_port = 20000 + os.getpid() % 20000
pg_port, tls_port, strict_port = ray_port + 1, ray_port + 2, ray_port + 3
tmp = tempfile.mkdtemp()
cert, key = tmp + "/cert.pem", tmp + "/key.pem"
subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                "-subj", "/CN=localhost", "-keyout", key, "-out", cert],
               check=True, capture_output=True)
running = []


def start(*argv):
    p = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
    running.append(p)
    return p


def listening(port):
    for _ in range(100):
        try:
            socket.create_connection(("127.0.0.1", port), timeout=1).close()
            return
        except OSError:
            time.sleep(0.05)
    raise AssertionError("nothing listens at %d" % port)


def raw(port=None):
    return socket.create_connection(("127.0.0.1", port or pg_port), timeout=10)


def request(n):
    """SSLRequest, GSSENCRequest: a startup packet of a code alone."""
    return struct.pack("!II", 8, 80877100 + n)


def closed(sock):
    try:
        return sock.recv(1) == b""
    except ConnectionResetError:
        return True


def alive():
    """The service answers a new client."""
    sock = connect(pg_port, b"secret")
    kinds, _ = answer(sock, query(b"SELECT 1"))
    assert kinds == "TDCZ", kinds
    sock.close()


try:
    # A certificate that cannot be read, or one with no key: no service.
    # TLS cannot be required where there is none; a limit is a number.
    for argv in (["-c", tmp + "/none.pem", "-k", key], ["-c", cert, "-k", cert], ["-c", cert],
                 ["-r"], ["-s", "soon"], ["-i", "-1"], ["-m", "0"], ["-m", "257"]):
        p = subprocess.run([rayforce_pg, "-l", str(pg_port)] + argv + [str(ray_port)],
                           capture_output=True, timeout=10)
        assert p.returncode != 0 and p.stderr, (argv, p.returncode)

    # The version, and nothing started.
    p = subprocess.run([rayforce_pg, "-V"], capture_output=True, timeout=10)
    assert p.returncode == 0 and p.stdout.startswith(b"rayforce-pg 0."), p

    # No rayforce behind the service: a client is told so, the service stays.
    service = start(rayforce_pg, "-l", str(pg_port), "-t", "2", str(ray_port))
    listening(pg_port)
    for _ in range(2):
        sock = raw()
        startup(sock)
        k, body = read(sock)
        assert k == b"E" and code(body) == "08006", (k, body)
        assert closed(sock)

    server = start(rayforce, "--port", "127.0.0.1:%d" % ray_port, "-u", "secret",
                   here + "/e2e.rfl")
    listening(ray_port)
    alive()

    # Without a certificate TLS is declined, and the client may go on in the clear.
    for n in (3, 4):
        sock = raw()
        sock.sendall(request(n))
        assert sock.recv(1) == b"N"
        startup(sock)
        assert read(sock)[0] == b"R"
        sock.close()

    # Startup packets that are no login.
    sock = raw()
    sock.sendall(struct.pack("!IIII", 16, 80877102, 1, 2))  # CancelRequest
    assert closed(sock)
    sock = raw()
    sock.sendall(struct.pack("!II", 9, 196608) + b"\0")  # no user
    k, body = read(sock)
    assert k == b"E" and code(body) == "28000", (k, body)
    sock = raw()
    sock.sendall(struct.pack("!II", 8, 1234))  # no protocol the service knows
    assert read(sock)[0] in (b"E", None)
    sock = raw()
    sock.sendall(struct.pack("!I", 3))  # a length shorter than itself
    k, body = read(sock)
    assert k == b"E" and code(body) == "08P01", (k, body)
    sock = connect(pg_port)
    sock.sendall(msg(b"p", b"wrong\0"))
    k, body = read(sock)
    assert k == b"E" and code(body) == "28P01", (k, body)
    assert closed(sock)
    sock = connect(pg_port)
    sock.sendall(msg(b"Q", b"SELECT 1\0"))  # a query in place of the password
    k, body = read(sock)
    assert k == b"E" and code(body) == "08P01", (k, body)
    alive()

    # A client that does not log in is let go after -t seconds; one that has, stays.
    idle = connect(pg_port, b"secret")
    slow = connect(pg_port)
    half = raw()
    half.sendall(struct.pack("!I", 100))
    began = time.time()
    assert closed(slow) and closed(half)
    assert 1 <= time.time() - began <= 8, time.time() - began
    kinds, _ = answer(idle, query(b"SELECT 1"))
    assert kinds == "TDCZ", kinds
    idle.close()

    # Two clients at once: each has its own statements and portals, and half a
    # message of one does not hold the other.
    a, b = connect(pg_port, b"secret"), connect(pg_port, b"secret")
    assert answer(a, parse(b"s", b"SELECT id FROM trades ORDER BY id"), SYNC)[0] == "1Z"
    assert answer(b, parse(b"s", b"SELECT sym FROM trades ORDER BY id"), SYNC)[0] == "1Z"
    whole = bind(b"", b"s") + execute(b"", 2)
    a.sendall(whole)
    b.sendall(whole[:7])
    kinds, bodies = answer(a, execute(b"", 2), SYNC)
    assert kinds == "2DDsDDCZ" and bodies[1].endswith(b"1"), (kinds, bodies[1])
    kinds, bodies = answer(b, whole[7:], SYNC)
    assert kinds == "2DDsZ" and bodies[1].endswith(b"AAPL"), (kinds, bodies[1])
    fails(a, "26000", describe(b"S", b"t"))
    assert answer(b, parse(b"t", b"SELECT 1"), SYNC)[0] == "1Z"
    fails(a, "26000", describe(b"S", b"t"))
    # What one creates the other sees, in the tables and in the catalog.
    in_catalog = query(b"SELECT count(*) FROM pg_class WHERE relname = 'shared'")
    assert answer(b, in_catalog)[1][1].endswith(b"0")
    assert answer(a, query(b"CREATE TABLE shared (n int8, b text)"))[0] == "CZ"
    assert answer(b, in_catalog)[1][1].endswith(b"1")
    assert answer(b, query(b"INSERT INTO shared VALUES (1, 'x')"))[0] == "CZ"
    assert answer(a, query(b"SELECT n FROM shared"))[0] == "TDCZ"
    # A statement prepared before the table was dropped fails when it is bound.
    assert answer(a, parse(b"gone", b"SELECT n FROM shared"), SYNC)[0] == "1Z"
    assert answer(b, query(b"DROP TABLE shared"))[0] == "CZ"
    fails(a, "42P01", bind(b"", b"gone"), execute(b""))
    a.close()
    b.close()

    # A client that leaves in the middle: of a message, of an answer.
    pad = b"x" * 4000
    fill = b"CREATE TABLE big (b text);" + b"".join(
        b"INSERT INTO big VALUES ('%s');" % pad for _ in range(300))
    sock = connect(pg_port, b"secret")
    assert answer(sock, query(fill))[0] == "C" * 301 + "Z"
    sock.sendall(msg(b"Q", b"SELECT b FROM big\0") * 4)
    sock.close()
    # One that asks much and does not listen is not answered into memory
    # without end; when it listens, it has every answer.
    def rss():
        out = subprocess.run(["ps", "-o", "rss=", "-p", str(service.pid)],
                             capture_output=True, text=True).stdout
        return int(out) // 1024
    sock = connect(pg_port, b"secret")
    before = rss()
    sock.sendall(msg(b"Q", b"SELECT b FROM big\0") * 200)
    time.sleep(2)
    alive()
    assert rss() - before < 60, (before, rss())  # 240 MB of answers
    done = 0
    while done < 200:
        k, _ = read(sock)
        done += k == b"Z"
    assert answer(sock, query(b"SELECT 1"))[0] == "TDCZ"
    sock.close()

    sock = connect(pg_port, b"secret")
    sock.sendall(msg(b"Q", b"SELECT b FROM big\0")[:9])
    sock.close()
    sock = connect(pg_port, b"secret")
    sock.sendall(parse(b"", b"SELECT b FROM big") + bind(b"", b"") + execute(b"", 5))
    sock.close()
    alive()

    # Over TLS.
    start(rayforce_pg, "-l", str(tls_port), "-c", cert, "-k", key, str(ray_port))
    listening(tls_port)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.load_verify_locations(cert)

    def secure(rcvbuf=None, port=None):
        plain = socket.socket()
        if rcvbuf:
            plain.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
        plain.settimeout(20)
        plain.connect(("127.0.0.1", port or tls_port))
        plain.sendall(request(3))
        assert plain.recv(1) == b"S"
        sock = context.wrap_socket(plain)
        startup(sock)
        assert read(sock)[0] == b"R"
        sock.sendall(msg(b"p", b"secret\0"))
        while read(sock)[0] != b"Z":
            pass
        return sock

    # A client slow to read: the answer waits for it, whole.
    sock = secure(rcvbuf=4096)
    sock.sendall(msg(b"Q", b"SELECT b FROM big; SELECT b FROM big; SELECT b FROM big\0"))
    time.sleep(1)
    kinds, bodies = answer(sock)
    assert kinds == ("T" + "D" * 300 + "C") * 3 + "Z", len(kinds)
    assert all(len(d) == 2 + 4 + 4000 for k, d in zip(kinds, bodies) if k == "D")
    sock.close()

    # What comes in the clear behind the request for TLS is not trusted: it
    # could have been put there by another.
    sock = raw(tls_port)
    sock.sendall(request(3) + struct.pack("!II", 9, 196608) + b"\0")
    assert sock.recv(1) in (b"S", b"")
    assert closed(sock)
    # TLS is asked for once.
    sock = raw(tls_port)
    sock.sendall(request(3))
    assert sock.recv(1) == b"S"
    sock = context.wrap_socket(sock)
    sock.sendall(request(3))
    assert sock.recv(1) == b"N"
    sock.close()
    # A handshake that is not one, and one left half way.
    sock = raw(tls_port)
    sock.sendall(request(3))
    assert sock.recv(1) == b"S"
    sock.sendall(b"not a handshake at all\r\n\r\n")
    assert closed(sock)
    sock = raw(tls_port)
    sock.sendall(request(3))
    assert sock.recv(1) == b"S"
    sock.close()
    # A client that will have TLS 1.1 at most is refused.
    warnings.simplefilter("ignore", DeprecationWarning)
    old = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    old.check_hostname = False
    old.verify_mode = ssl.CERT_NONE
    try:
        old.minimum_version = ssl.TLSVersion.TLSv1
        old.maximum_version = ssl.TLSVersion.TLSv1_1
        sock = raw(tls_port)
        sock.sendall(request(3))
        assert sock.recv(1) == b"S"
        try:
            old.wrap_socket(sock)
            raise AssertionError("TLS 1.1 was accepted")
        except (ssl.SSLError, OSError):
            pass
    except ValueError:
        pass  # this OpenSSL cannot speak it either
    secure().close()

    # A service with limits: TLS or nothing, a statement one second, a
    # client idle three, a message one megabyte.
    start(rayforce_pg, "-l", str(strict_port), "-c", cert, "-k", key, "-r", "-s", "1", "-i", "3",
          "-m", "1", str(ray_port))
    listening(strict_port)
    sock = raw(strict_port)
    startup(sock)
    k, body = read(sock)
    assert k == b"E" and code(body) == "28000" and b"TLS" in body, (k, body)
    assert closed(sock)
    # A message is refused by the length it claims, with no more of it sent.
    sock = secure(port=strict_port)
    assert answer(sock, query(b"SELECT '" + b"x" * 900000 + b"' FROM trades LIMIT 1"))[0] == "TDCZ"
    sock.sendall(b"Q" + struct.pack("!I", 2 * 1024 * 1024))
    k, body = read(sock)
    assert k == b"E" and code(body) == "54000", (k, body)
    assert closed(sock)
    # A client holds so many prepared statements and no more.
    sock = secure(port=strict_port)
    kinds, bodies = answer(sock, *[parse(b"s%d" % i, b"SELECT 1") for i in range(4097)], SYNC)
    assert kinds == "1" * 4096 + "EZ" and code(bodies[-2]) == "53400", (len(kinds), bodies[-2])
    sock.close()
    # rayforce does not answer: the statement is given up when its time is
    # up, and its client let go; another is served when rayforce is.
    sock, other = secure(port=strict_port), secure(port=strict_port)
    server.send_signal(signal.SIGSTOP)
    began = time.time()
    sock.sendall(query(b"SELECT id FROM trades"))
    k, body = read(sock)
    server.send_signal(signal.SIGCONT)
    assert k == b"E" and code(body) == "57014", (k, body)
    assert 0.9 <= time.time() - began <= 5, time.time() - began
    assert closed(sock)
    assert answer(other, query(b"SELECT 1"))[0] == "TDCZ"
    # A client that says nothing for three seconds is let go, and told why.
    began = time.time()
    k, body = read(other)
    assert k == b"E" and code(body) == "57P05", (k, body)
    assert closed(other) and 2 <= time.time() - began <= 8, time.time() - began
    alive()
    # What a client sent while another's statement was waited for is read
    # before it is judged idle.
    sock, other = secure(port=strict_port), secure(port=strict_port)
    time.sleep(2.3)
    server.send_signal(signal.SIGSTOP)
    sock.sendall(query(b"SELECT id FROM trades"))
    time.sleep(0.3)
    other.sendall(query(b"SELECT count(*) FROM pg_class"))
    k, body = read(sock)
    server.send_signal(signal.SIGCONT)
    assert k == b"E" and code(body) == "57014", (k, body)
    assert answer(other, b"")[0] == "TDCZ"
    other.close()
    # A statement of the catalog, which is run in the service, has no
    # longer than one of rayforce, and its client stays.
    wide = connect(pg_port, b"secret")
    assert answer(wide, query(b"CREATE TABLE wide (" +
                              b", ".join(b"c%d bigint" % i for i in range(1500)) + b")"))[0] == "CZ"
    sock = secure(port=strict_port)
    began = time.time()
    kinds, bodies = answer(sock, query(
        b"SELECT count(*) FROM pg_attribute a JOIN pg_attribute b ON a.attrelid = b.attrelid "
        b"JOIN pg_attribute c ON a.attrelid = c.attrelid JOIN pg_attribute d ON a.attrelid = "
        b"d.attrelid"))
    assert kinds == "EZ" and code(bodies[0]) == "57014", (kinds, bodies)
    assert time.time() - began <= 5, time.time() - began
    assert answer(sock, query(b"SELECT count(*) FROM pg_class"))[0] == "TDCZ"
    # A result is so many columns wide and no wider, and a table too.
    cols = b", ".join([b"c0"] * 1600)
    assert answer(wide, query(b"SELECT " + cols + b" FROM wide"))[0] == "TCZ"
    kinds, bodies = answer(wide, query(b"SELECT c1, " + cols + b" FROM wide"))
    assert kinds == "EZ" and code(bodies[0]) == "54011", (kinds, bodies)
    kinds, bodies = answer(wide, query(b"CREATE TABLE wider (" +
                                       b", ".join(b"c%d bigint" % i for i in range(1601)) + b")"))
    assert kinds == "EZ" and code(bodies[0]) == "54011", (kinds, bodies)
    assert answer(wide, query(b"DROP TABLE wide"))[0] == "CZ"
    wide.close()
    # A client that sends without end, and nothing to answer, leaves the
    # others their turn, under TLS as without.
    flood = secure(port=strict_port)
    flood.setblocking(False)
    began = time.time()
    while time.time() - began < 1:
        try:
            flood.send(b"H\x00\x00\x00\x04" * 20000)
        except (BlockingIOError, ssl.SSLWantWriteError, ssl.SSLWantReadError):
            pass
        if time.time() - began > 0.3:
            asked = time.time()
            assert answer(sock, query(b"SELECT 1"))[0] == "TDCZ"
            assert time.time() - asked < 0.5, time.time() - asked
    flood.close()
    sock.close()
    alive()

    # rayforce goes away: the client it served is told, a new one too, and
    # the service is there when rayforce is back.
    sock = connect(pg_port, b"secret")
    server.kill()
    server.wait()
    sock.sendall(query(b"SELECT id FROM trades"))
    k, body = read(sock)
    assert k == b"E" and code(body) == "08006", (k, body)
    assert closed(sock)
    sock = raw()
    startup(sock)
    k, body = read(sock)
    assert k == b"E" and code(body) == "08006", (k, body)
    start(rayforce, "--port", "127.0.0.1:%d" % ray_port, "-u", "secret", here + "/e2e.rfl")
    listening(ray_port)
    alive()
    assert service.poll() is None

    # Clients that do not log in cannot fill the house: with 64 of them
    # there, the next lets go the one that has waited longest. Those that
    # have logged in are not let go for them.
    kept = connect(pg_port, b"secret")
    socks = [raw() for _ in range(64)]
    alive()
    assert closed(socks[0])
    socks += [raw() for _ in range(300)]
    alive()
    assert answer(kept, query(b"SELECT 1"))[0] == "TDCZ"
    for sock in socks:
        sock.close()
    # One client more than there is room for is told so, and room returns.
    socks = [connect(pg_port, b"secret") for _ in range(255)]
    k, body = read(raw())
    assert k == b"E" and code(body) == "53300", (k, body)
    assert answer(kept, query(b"SELECT 1"))[0] == "TDCZ"
    for sock in socks + [kept]:
        sock.close()
    alive()

    # Asked to end, the service lets its clients go and ends well.
    sock = connect(pg_port, b"secret")
    service.terminate()
    assert service.wait(timeout=10) == 0
    assert closed(sock)
finally:
    for p in running:
        p.terminate()
    for p in running:
        p.wait()
    subprocess.run(["rm", "-rf", tmp])

print("service: ok")
