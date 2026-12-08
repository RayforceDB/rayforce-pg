"""Messages of the extended protocol in no order a driver would send them:
the service must answer each batch, and still be there at the end.
   protocol_fuzz.py PORT PASSWORD [BATCHES [SEED]]"""
import random
import socket
import sys

from pgproto import SYNC, bind, close, connect, describe, execute, msg, parse, query, until

port, password = int(sys.argv[1]), sys.argv[2].encode()
batches = int(sys.argv[3]) if len(sys.argv) > 3 else 5000
seed = int(sys.argv[4]) if len(sys.argv) > 4 else 1
rnd = random.Random(seed)

NAMES = [b"", b"a", b"b"]
SQL = [
    b"SELECT * FROM trades",
    b"SELECT $1::int4, $2",
    b"SELECT sym, qty FROM trades WHERE qty > $1",
    b"SELECT sym FROM trades WHERE sym = $1 AND day = $2 AND ts < $3 AND ok = $4",
    b"SELECT count(*), sym FROM trades GROUP BY sym ORDER BY 1 LIMIT $1",
    b"SELECT a.sym FROM trades a LEFT JOIN trades b ON a.id = b.id AND b.qty > $1",
    b"SELECT $1::uuid, $2::date, $3::time, $4::timestamp, $5::bool, $6::float4, $7::int2",
    b"SELECT * FROM pg_class WHERE relname = $1",
    b"SELECT * FROM odd",
    b"SELECT 1; SELECT 2",
    b"SELEC",
    b"SELECT $70000",
    b"",
    b"CREATE TABLE fuzzed (a int, b text, c float8)",
    b"CREATE TABLE fuzzed (a int, b text, c float8, d uuid, e date)",
    b"DROP TABLE IF EXISTS fuzzed",
    b"INSERT INTO fuzzed VALUES ($1, $2, $3)",
    b"INSERT INTO fuzzed VALUES ($1, $2, $3) RETURNING *",
    b"UPDATE fuzzed SET b = $1 WHERE a = $2",
    b"DELETE FROM fuzzed WHERE a = $1 RETURNING a",
    b"DELETE FROM fuzzed",
    b"SELECT * FROM fuzzed",
    b"DEALLOCATE ALL",
    b"DEALLOCATE a",
    b"SHOW server_version",
    b"SET application_name = 'x'",
    b"BEGIN",
]
OIDS = [0, 16, 20, 21, 23, 25, 700, 701, 705, 1043, 1082, 1083, 1114, 2950, 99999]
VALUES = [
    None, b"", b"1", b"-5", b"x'y\\\"", b"2026-07-10", b"09:30:00.5", b"2026-07-10 09:30:00",
    b"true", b"1e400", b"NaN", b"%a_", b"\0", b"\1", b"\0\1", b"\0\0\0\1", b"\x80\0\0\0",
    b"\x7f\xff\xff\xff", b"\0" * 8, b"\xff" * 8, b"\0" * 16, b"a" * 5000,
]


def one():
    r = rnd.random()
    if r < 0.2:
        return parse(rnd.choice(NAMES), rnd.choice(SQL),
                     [rnd.choice(OIDS) for _ in range(rnd.choice([0, 0, 1, 2, 8]))])
    if r < 0.45:
        n = rnd.choice([0, 0, 1, 2, 3, 4, 7])
        return bind(rnd.choice(NAMES), rnd.choice(NAMES),
                    [rnd.choice(VALUES) for _ in range(n)],
                    [rnd.choice([0, 1, 1, 2]) for _ in range(rnd.choice([0, 1, n]))],
                    [rnd.choice([0, 1]) for _ in range(rnd.choice([0, 1, 1, 2, 9]))])
    if r < 0.6:
        return describe(rnd.choice([b"S", b"P"]), rnd.choice(NAMES))
    if r < 0.8:
        return execute(rnd.choice(NAMES), rnd.choice([0, 0, 1, 2, 100]))
    if r < 0.86:
        return close(rnd.choice([b"S", b"P"]), rnd.choice(NAMES))
    if r < 0.9:
        return SYNC
    if r < 0.92:
        return msg(b"H", b"")
    if r < 0.98:
        return query(rnd.choice(SQL).replace(b"$1", b"1").replace(b"$2", b"'x'"))
    # a message with its body spoiled, its length as it was
    m = bytearray(one())
    for _ in range(rnd.randint(1, 3)):
        if len(m) > 5:
            m[rnd.randrange(5, len(m))] = rnd.randrange(256)
    return bytes(m)


sock, sent = None, 0
while sent < batches:
    if sock is None:
        sock = connect(port, password)
    batch = b"".join(one() for _ in range(rnd.randint(1, 6))) + SYNC
    sent += 1
    try:
        sock.sendall(batch)
        k, _ = until(sock, b"Z")
    except socket.timeout:
        sys.exit(f"protocol_fuzz: batch {sent} of seed {seed} was not answered")
    except OSError:
        k = None
    # a spoiled message may end the connection, which is an answer too
    if k is None or rnd.random() < 0.02:
        sock.close()
        sock = None

# Whatever was sent, the service is there and answers.
sock = connect(port, password)
sock.sendall(query(b"DROP TABLE IF EXISTS fuzzed") + query(b"SELECT 1"))
assert until(sock, b"Z")[0] == b"Z" and until(sock, b"D")[1].endswith(b"1")
print("protocol fuzz: ok")
