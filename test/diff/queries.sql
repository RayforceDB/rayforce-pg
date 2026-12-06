# One statement per line. Each must give the same rows, in the same order,
# from PostgreSQL and from rayforce-pg.
SELECT * FROM trades ORDER BY id
SELECT sym, qty FROM trades ORDER BY qty DESC
SELECT id, qty * 2 + 1, -qty, px * 2 FROM trades ORDER BY id
SELECT id FROM trades WHERE qty >= 100 AND (px < 2 OR NOT sym = 'GOOG') ORDER BY id
SELECT id FROM trades WHERE sym <> 'AAPL' AND ok ORDER BY 1
SELECT id FROM trades WHERE day > '2026-07-10' ORDER BY id
SELECT sym AS s, qty FROM trades ORDER BY s DESC, qty
SELECT id FROM trades ORDER BY px LIMIT 3
SELECT id FROM trades ORDER BY px DESC LIMIT 2 OFFSET 1
SELECT id, sym FROM trades WHERE qty > 1000
SELECT t.id FROM trades t WHERE t.ok = false ORDER BY t.id
SELECT id FROM trades WHERE ts >= '2026-07-10 09:30:00.123456' AND ts < '2026-07-12' ORDER BY id
SELECT id FROM trades WHERE ok = 'true' AND qty = '100'
SELECT id, px / 2, 1 / px, qty * px FROM trades ORDER BY id
SELECT DISTINCT sym FROM trades ORDER BY sym
SELECT DISTINCT sym, ok FROM trades ORDER BY 1 DESC, 2 LIMIT 3
SELECT count(*), sum(qty), min(px), max(px), avg(px), min(day), max(ts), count(DISTINCT sym) FROM trades
SELECT count(*), min(sym), max(sym) FROM trades WHERE qty >= 100
SELECT sym, count(*), sum(qty), avg(px) FROM trades GROUP BY sym ORDER BY sym
SELECT sum(qty) + 1, sym FROM trades GROUP BY sym HAVING sum(qty) > 100 ORDER BY sum(qty) DESC, sym
SELECT ok, sym, max(qty) FROM trades WHERE px < 5 GROUP BY ok, sym ORDER BY 1, 2
SELECT ok, count(*) AS n FROM trades GROUP BY 1 ORDER BY n DESC, ok
SELECT sym FROM trades GROUP BY sym ORDER BY sym
SELECT qty * 2 AS d, count(*) FROM trades GROUP BY d ORDER BY d LIMIT 2
SELECT id, qty * 2 FROM trades ORDER BY qty * 2 DESC
SELECT id, qty / 3, qty % 3, -qty / 3, -qty % 3, qty / -7, qty % -7, (0 - qty) / -7, id / 2 FROM trades ORDER BY id
SELECT count(*) / 4, count(*) % 4, max(qty) / count(*) FROM trades
SELECT id FROM trades WHERE sym LIKE 'A%' ORDER BY id
SELECT id FROM trades WHERE sym LIKE '_OO_' OR sym NOT LIKE '%O%' ORDER BY id
SELECT id FROM trades WHERE sym ILIKE 'goo%' ORDER BY id
SELECT id FROM trades WHERE sym IN ('AAPL', 'IBM') AND qty NOT IN (7, 8) ORDER BY id
SELECT id FROM trades WHERE qty IN (id * 100, 7) ORDER BY id
SELECT id FROM trades WHERE px BETWEEN 1.5 AND 4 AND day NOT BETWEEN '2026-07-11' AND '2026-07-12' ORDER BY id
SELECT id, CASE WHEN qty > 100 THEN 'big' WHEN qty > 50 THEN 'mid' ELSE 'small' END, CASE sym WHEN 'IBM' THEN 1 ELSE 0 END FROM trades ORDER BY id
SELECT id, CASE WHEN ok THEN qty END, CASE WHEN ok THEN sym END, nullif(sym, 'GOOG'), coalesce(nullif(qty, 7), -1) FROM trades ORDER BY id
SELECT id, CAST(px AS int), px::bigint, qty::float8, id::bigint + qty, ts::date, (-px)::int FROM trades ORDER BY 1
SELECT id::text FROM trades ORDER BY 1
SELECT id FROM trades WHERE day = '2026-07-10'::date AND ts > CAST('2026-07-10 10:00' AS timestamp)
SELECT id, upper(sym), lower(sym), sym || '-' || sym, substr(sym, 2, 2), trim(sym), octet_length(sym) FROM trades ORDER BY id
SELECT id, abs(-qty), floor(px), ceil(px), round(px), sqrt(px * 4), round(qty) FROM trades ORDER BY id
SELECT id FROM trades WHERE ok IS TRUE AND (qty > 60) IS NOT FALSE ORDER BY id
SELECT upper(sym) AS u, sum(CASE WHEN ok THEN qty ELSE 0 END), count(*) FROM trades GROUP BY upper(sym) HAVING max(px)::int IN (4, 10) ORDER BY u
# More than one table.
SELECT 1, 'a', 2.5, 1 + 2, true
SELECT t.id, s.name FROM trades t JOIN syms s ON s.sym = t.sym ORDER BY t.id
SELECT t.id, s.name FROM trades t, syms s WHERE s.sym = t.sym AND t.qty > 100 AND s.lot > 0 ORDER BY t.id
SELECT NULL, id FROM trades ORDER BY id LIMIT 2
SELECT -9007199254740993, 9007199254740993, -99999999999 + 1, -2.5, -1
SELECT t.id, s.name, s.lot FROM trades t LEFT JOIN syms s ON t.sym = s.sym ORDER BY t.id
SELECT t.id, s.name FROM trades t LEFT JOIN syms s ON t.sym = s.sym AND s.lot > 10 AND s.name <> 'x' ORDER BY t.id
SELECT s.sym, t.id FROM trades t RIGHT JOIN syms s ON t.sym = s.sym AND t.qty > 100 ORDER BY s.sym, t.id
SELECT id, replace(sym, 'A', 'xy') FROM trades WHERE sym IS NOT NULL ORDER BY id
SELECT s.sym, t.id FROM trades t RIGHT JOIN syms s ON t.sym = s.sym ORDER BY s.sym, t.id DESC
SELECT coalesce(s.sym, 'ZZZ') AS a, coalesce(t.sym, 'ZZZ') AS b, t.qty, s.lot FROM trades t FULL JOIN syms s ON t.sym = s.sym AND t.qty = s.lot ORDER BY a, b
SELECT t.id, s.* FROM trades t JOIN syms s ON s.sym = t.sym AND t.qty > s.lot WHERE t.ok ORDER BY 1
SELECT a.id, b.id FROM trades a JOIN trades b ON a.sym = b.sym AND a.id < b.id ORDER BY a.id
SELECT t.id, s.name, u.id FROM trades t JOIN syms s ON s.sym = t.sym JOIN trades u ON u.qty = s.lot ORDER BY t.id
SELECT t.id FROM trades t LEFT JOIN syms s ON s.sym = t.sym WHERE s.sym IS NULL
SELECT s.name, count(*), sum(t.qty) FROM trades t JOIN syms s ON s.sym = t.sym GROUP BY s.name ORDER BY s.name
SELECT * FROM (SELECT sym, sum(qty) AS total FROM trades GROUP BY sym) x WHERE total > 100 ORDER BY sym
SELECT x.sym, s.name, x.total FROM (SELECT sym, sum(qty) AS total FROM trades GROUP BY sym) x JOIN syms s ON s.sym = x.sym ORDER BY x.total DESC
SELECT max(n) FROM (SELECT sym, count(*) AS n FROM trades GROUP BY sym) c
WITH big AS (SELECT id, sym FROM trades WHERE qty >= 100), named AS (SELECT big.id, s.name FROM big JOIN syms s ON s.sym = big.sym) SELECT * FROM named ORDER BY id
WITH x AS (SELECT sym FROM syms WHERE lot > 8) SELECT a.sym, b.sym FROM x a JOIN x b ON a.sym = b.sym ORDER BY 1
# Statements that change the data; each is followed by a look at the result.
CREATE TABLE t (a int, b text, c float8, d date, e bigint)
INSERT INTO t VALUES (1, 'x', 1.5, '2026-01-02', 10), (2, 'y', 2.5, '2026-01-03', 20), (3, 'z', 3.5, '2026-01-04', 30)
INSERT INTO t (b, a) VALUES ('w', 4)
INSERT INTO t VALUES (5, NULL, NULL, NULL, NULL), (6, 'v', 0.5, '2026-02-01', 60), (7, NULL, NULL, NULL, NULL)
SELECT a, b, c, d, e FROM t ORDER BY a
UPDATE t SET c = c * 2, b = 'u', e = 7 WHERE a > 1 AND a < 4
UPDATE t SET e = c WHERE a = 1
UPDATE t SET a = a + 10 WHERE a > 100
SELECT a, b, c, d, e FROM t ORDER BY a
DELETE FROM t WHERE b = 'u'
SELECT a, b, c, d, e FROM t ORDER BY a
UPDATE t SET d = '2027-01-01'
DELETE FROM t
SELECT count(*) FROM t
DROP TABLE t
CREATE TABLE t (a int); INSERT INTO t VALUES (5); SELECT a FROM t; DROP TABLE t
