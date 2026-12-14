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
# UNION ALL, format() and a regular expression of alternatives.
SELECT sym, qty FROM trades WHERE id < 3 UNION ALL SELECT sym, qty FROM trades WHERE id > 2 AND qty IS NOT NULL ORDER BY qty DESC, 1 LIMIT 3
SELECT id FROM trades WHERE ok UNION ALL SELECT id FROM trades UNION ALL SELECT id FROM trades WHERE id < 0 ORDER BY 1 OFFSET 2
SELECT format('%s-%s%%', sym, 'x') FROM trades WHERE sym IS NOT NULL ORDER BY 1
SELECT id FROM trades WHERE sym ~ '^A|OG$' AND sym !~ '^(MSFT|X.*)$' ORDER BY 1
# A query over a query, with its columns in another order, or made anew.
SELECT t.b, t.a FROM (SELECT sym AS a, qty AS b FROM trades) t ORDER BY 1, 2
SELECT 1 AS one, t.b + 1 AS c, t.a FROM (SELECT sym AS a, qty AS b FROM trades) t ORDER BY 2, 3
WITH x AS (SELECT sym AS a, qty AS b FROM trades) SELECT b, a, b FROM x ORDER BY 1, 2
SELECT u.c, u.a FROM (SELECT t.b AS c, t.a FROM (SELECT sym AS a, qty AS b FROM trades) t) u ORDER BY 1, 2
SELECT DISTINCT t.b, t.a FROM (SELECT sym AS a, ok AS b FROM trades) t ORDER BY 1, 2
SELECT t.n, t.a FROM (SELECT sym AS a, count(*) AS n FROM trades GROUP BY sym) t ORDER BY 2
SELECT count(*), t.b FROM (SELECT sym AS a, ok AS b FROM trades) t GROUP BY t.b ORDER BY 2
WITH x AS (SELECT sym AS a, qty AS b FROM trades) SELECT s.lot, x.b, x.a FROM x JOIN syms s ON s.sym = x.a ORDER BY 2, 3
SELECT qty AS id, id AS qty FROM trades ORDER BY 2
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
INSERT INTO t (a, b) VALUES (8, 'r'), (9, NULL) RETURNING a, b AS name, c
UPDATE t SET e = 1, c = c WHERE a > 7 RETURNING a, e
DELETE FROM t WHERE a > 7 RETURNING *
SELECT a FROM t ORDER BY a OFFSET 3
SELECT a FROM t ORDER BY a OFFSET 9
UPDATE t SET d = '2027-01-01'
DELETE FROM t
SELECT count(*) FROM t
DROP TABLE t
CREATE TABLE t (a int); INSERT INTO t VALUES (5); SELECT a FROM t; DROP TABLE t
# Values at the edges of their types.
SELECT k, i2, i4, i8 FROM edge WHERE k < 6 ORDER BY k
SELECT k, f4, f8 FROM edge WHERE k < 6 ORDER BY k
SELECT k, d, t, ts FROM edge WHERE k < 6 ORDER BY k
SELECT k FROM edge WHERE d < '1970-01-01' AND k < 6 ORDER BY k
SELECT k FROM edge WHERE k < 6 AND (d > '2000-01-01' OR ts < '1800-01-01') ORDER BY k
SELECT k FROM edge WHERE ts <= '1970-01-01' AND t >= '12:00:00' ORDER BY k
SELECT k FROM edge WHERE i8 = 9223372036854775807 OR i4 = -2147483647 OR i2 = 32767 ORDER BY k
SELECT k FROM edge WHERE k < 6 AND (i8 > 9223372036854775806 OR i8 < -9223372036854775806) ORDER BY k
SELECT k FROM edge WHERE f8 > 1e308 OR f8 = 5e-324 OR f4 > 1e38 ORDER BY k
SELECT min(i2), max(i2), min(i4), max(i4), min(i8), max(i8), min(d), max(d), min(ts), max(ts), min(t), max(t) FROM edge WHERE k < 6
SELECT k, i2 + 1, i4 - 1, i8 + 1 FROM edge WHERE k > 1 AND k < 6 ORDER BY k
SELECT k, i4::bigint * 4, i2::bigint * 70000, f4::float8 FROM edge WHERE k < 6 ORDER BY k
SELECT sum(i2), sum(i4), count(*) FROM edge WHERE k < 6
SELECT k, ts::date FROM edge WHERE k < 6 ORDER BY k
# Text that needs care on the way in and out.
SELECT k, s, octet_length(s) FROM edge ORDER BY k
SELECT k FROM edge WHERE s = E'tab\there' OR s = E'line\nbreak' OR s = E'cr\rhere' ORDER BY k
SELECT k FROM edge WHERE s = E'back\\slash "quoted" it''s'
SELECT k FROM edge WHERE s LIKE E'%\n%' OR s LIKE '%✓%' OR s LIKE '%[brack]%' ORDER BY k
SELECT k, upper(s), s || E'\t' || s FROM edge WHERE k > 5 AND k <> 8 ORDER BY k
SELECT E'a\tb', E'a\nb', 'it''s', E'\\', '"', '(', ';'
UPDATE edge SET s = E'new\nline\ttab "q" \\' WHERE k = 9
SELECT s FROM edge WHERE k = 9
DELETE FROM edge WHERE s = E'new\nline\ttab "q" \\'
SELECT count(*) FROM edge
# uuid and bool.
SELECT * FROM ids ORDER BY k
SELECT k FROM ids WHERE u = 'e49a3eb4-5a61-488a-a195-b430d0cce14d'
SELECT k FROM ids WHERE u = 'E49A3EB4-5A61-488A-A195-B430D0CCE14D' OR u = '00000000-0000-0000-0000-000000000001' ORDER BY k
SELECT k FROM ids WHERE u IN ('e49a3eb4-5a61-488a-a195-b430d0cce14d', 'ffffffff-ffff-ffff-ffff-ffffffffffff') ORDER BY k
SELECT k FROM ids WHERE u NOT IN ('ffffffff-ffff-ffff-ffff-ffffffffffff') AND NOT b ORDER BY k
SELECT u, count(*) FROM ids GROUP BY u ORDER BY u
SELECT k FROM ids ORDER BY u DESC
SELECT b, count(*) FROM ids GROUP BY b ORDER BY b
INSERT INTO ids VALUES (4, NULL, true), (5, NULL, false)
SELECT k, u FROM ids WHERE k > 2 ORDER BY k
SELECT k FROM ids WHERE u IS NULL ORDER BY k
SELECT k FROM ids WHERE u IS NOT NULL AND b ORDER BY k
SELECT e.k FROM edge e LEFT JOIN ids i ON i.k = e.k WHERE i.u IS NULL AND e.k < 8 ORDER BY e.k
UPDATE ids SET u = NULL WHERE k = 3
UPDATE ids SET u = 'e49a3eb4-5a61-488a-a195-b430d0cce14d' WHERE k = 3
DELETE FROM ids WHERE u IS NULL
SELECT count(*) FROM ids
# A table of twenty thousand rows.
SELECT count(*), sum(id), min(id), max(id), sum(v), min(v), max(v), count(DISTINCT sym), count(DISTINCT grp) FROM big
SELECT grp, count(*), sum(id), max(v) FROM big GROUP BY grp ORDER BY grp
SELECT sym, count(*), sum(v), min(d), max(d) FROM big GROUP BY sym ORDER BY sym
SELECT grp, sym, count(*) FROM big WHERE id % 7 = 0 GROUP BY grp, sym ORDER BY 3 DESC, 1, 2 LIMIT 25
SELECT id, sym, v FROM big ORDER BY v DESC, id LIMIT 10
SELECT id FROM big WHERE v BETWEEN 100 AND 101 AND sym <> 'S3' ORDER BY id
SELECT id, d FROM big WHERE d = '2021-02-28' AND grp < 5 ORDER BY id
SELECT DISTINCT grp FROM big WHERE sym = 'S0' ORDER BY grp DESC LIMIT 5 OFFSET 3
SELECT count(*) FROM big a JOIN big b ON a.id = b.grp WHERE a.sym = b.sym
SELECT a.grp, count(*), sum(b.v) FROM big a JOIN big b ON b.grp = a.id WHERE a.id < 50 GROUP BY a.grp ORDER BY 2 DESC, 1 LIMIT 7
SELECT s.name, count(*), sum(g.v) FROM big g JOIN syms s ON s.lot = g.grp GROUP BY s.name ORDER BY s.name
SELECT count(*) FROM big g LEFT JOIN syms s ON s.lot = g.grp WHERE s.name IS NULL
SELECT count(*) FROM (SELECT grp, max(id) AS top FROM big GROUP BY grp) x WHERE top > 19990
SELECT id, sym FROM big ORDER BY id LIMIT 3 OFFSET 19998
UPDATE big SET v = v + 1 WHERE grp = 3
DELETE FROM big WHERE id % 2 = 0 AND grp > 50
SELECT count(*), sum(v), sum(id) FROM big
# Dates and times: the clock, parts, truncation and intervals.
SELECT count(*) FROM trades WHERE ts < now() - interval '1 day' AND day <= current_date
SELECT now() > timestamp '2026-01-01', current_date > date '2026-01-01', current_date - current_date, localtimestamp - localtimestamp < interval '1 second'
SELECT id, date_trunc('year', ts), date_trunc('quarter', ts), date_trunc('month', ts), date_trunc('week', ts) FROM trades ORDER BY id
SELECT id, date_trunc('day', ts), date_trunc('hour', ts), date_trunc('minute', ts), date_trunc('second', ts) FROM trades ORDER BY id
SELECT id, date_trunc('month', day::timestamp), date_trunc('WEEK', day::timestamp), ts::date FROM trades ORDER BY id
SELECT id, ts::time, ts::time + interval '25 hours' FROM trades WHERE id IN (2, 3, 6) ORDER BY id
SELECT id, date_part('year', ts), date_part('quarter', day), date_part('month', day), date_part('day', ts), date_part('doy', day) FROM trades ORDER BY id
SELECT id, date_part('dow', day), date_part('isodow', day), date_part('hour', ts), date_part('minute', ts), date_part('second', ts), date_part('epoch', ts) FROM trades ORDER BY id
SELECT k, date_part('hour', t), date_part('minute', t), date_part('second', t), date_part('epoch', t), date_part('epoch', d), date_part('dow', d) FROM edge WHERE k BETWEEN 3 AND 5 ORDER BY k
SELECT id, extract(year FROM day), extract(month FROM ts), extract(dow FROM ts), extract(hour FROM ts) FROM trades ORDER BY id
SELECT id, ts + interval '1 day', ts - interval '90 minutes', day + interval '1 hour', day - interval '1 week 2 days 03:04:05.5' FROM trades ORDER BY id
SELECT k, t + interval '1 hour', t - interval '30 s', interval '23:59:59.5' + t, t + '1 minute', ts + interval '00:00:00.000001' FROM edge WHERE k BETWEEN 3 AND 5 ORDER BY k
SELECT id, ts + interval '1 h' * 2, ts + 2 * interval '1.5 hours', ts + interval '1 day' / 4, ts - interval '3 hours ago' FROM trades ORDER BY id
SELECT id FROM trades WHERE ts BETWEEN timestamp '2026-07-11 00:00:00' - interval '1 day' AND timestamp '2026-07-11 00:00:00' + interval '12 hours' ORDER BY id
SELECT id FROM trades WHERE ts - interval '1 day' > day::timestamp - interval '20 hours' ORDER BY id
SELECT date_trunc('month', ts), count(*), sum(qty) FROM trades GROUP BY date_trunc('month', ts) ORDER BY 1
SELECT date_part('year', day), count(*) FROM trades GROUP BY 1 ORDER BY 1
SELECT floor(date_part('epoch', ts) / 86400) * 86400, count(*) FROM trades GROUP BY 1 ORDER BY 1
SELECT id, CASE WHEN ts > now() - interval '1000000 hours' THEN 'new' ELSE 'old' END FROM trades ORDER BY id
SELECT ts + interval '1 day' = timestamp '2026-07-12 00:00:00', interval '1 day' = interval '24 hours', interval '1 h' < interval '61 min' FROM trades WHERE id = 2
CREATE TABLE stamps (k int, at timestamp, on_day date, span interval)
INSERT INTO stamps VALUES (1, now(), current_date, '01:30:00'), (2, '2026-07-10 00:00:00', '2026-07-10', interval '-45 minutes'), (3, NULL, NULL, NULL)
SELECT k, at IS NULL, on_day = current_date, at > now() - interval '1 hour', at + span = timestamp '2026-07-09 23:15:00' FROM stamps WHERE k < 3 ORDER BY k
UPDATE stamps SET at = at + span * 2 WHERE k = 2
SELECT at, on_day + span FROM stamps WHERE k = 2
DELETE FROM stamps WHERE at < now() - interval '1 day' AND at IS NOT NULL
SELECT k FROM stamps ORDER BY k
DROP TABLE stamps
# Subqueries in expressions: IN, EXISTS, and one for its value.
SELECT id, sym FROM trades WHERE sym IN (SELECT sym FROM syms) ORDER BY id
SELECT id, sym FROM trades WHERE sym NOT IN (SELECT sym FROM syms) ORDER BY id
SELECT id FROM trades WHERE qty IN (SELECT lot FROM syms WHERE lot > 10) ORDER BY id
SELECT id FROM trades WHERE qty = ANY (SELECT lot FROM syms) ORDER BY id
SELECT id FROM trades WHERE id IN (SELECT max(id) FROM trades GROUP BY sym) ORDER BY id
SELECT id FROM trades WHERE sym IN (SELECT sym FROM syms WHERE lot IN (SELECT qty FROM trades)) ORDER BY id
SELECT id FROM trades WHERE sym IN (SELECT sym FROM syms WHERE false) ORDER BY id
SELECT id FROM trades WHERE day IN (SELECT day FROM trades WHERE ok) AND NOT ok ORDER BY id
SELECT id FROM trades WHERE px IN (SELECT lot FROM syms) OR id IN (SELECT lot FROM syms) ORDER BY id
SELECT id FROM trades WHERE qty > (SELECT avg(qty) FROM trades) ORDER BY id
SELECT id, qty - (SELECT min(qty) FROM trades), (SELECT count(*) FROM syms) FROM trades ORDER BY id
SELECT (SELECT max(px) FROM trades), (SELECT sym FROM trades WHERE id = 3), (SELECT name FROM syms WHERE lot = 7)
SELECT id FROM trades WHERE px = (SELECT max(px) FROM trades WHERE sym = 'AAPL')
SELECT id FROM trades WHERE ts > (SELECT min(ts) FROM trades WHERE ok) ORDER BY id
SELECT id FROM trades WHERE sym = (SELECT sym FROM syms WHERE lot = 50) ORDER BY id
SELECT id FROM trades WHERE qty = (SELECT lot FROM syms WHERE lot > 1000) ORDER BY id
SELECT sym, count(*) FROM trades WHERE qty >= (SELECT avg(lot) FROM syms) GROUP BY sym HAVING count(*) >= (SELECT count(*) FROM syms WHERE lot = 7) ORDER BY sym
SELECT id FROM trades WHERE EXISTS (SELECT 1 FROM syms WHERE lot = 7) ORDER BY id
SELECT id FROM trades WHERE EXISTS (SELECT 1 FROM syms WHERE lot = 8) ORDER BY id
SELECT id FROM trades WHERE NOT EXISTS (SELECT 1 FROM syms WHERE lot = 8) AND ok ORDER BY id
SELECT EXISTS (SELECT 1 FROM trades WHERE qty > 300), EXISTS (SELECT 1 FROM trades WHERE qty > 3000)
SELECT id FROM trades t WHERE EXISTS (SELECT 1 FROM syms s WHERE s.sym = t.sym) ORDER BY id
SELECT id FROM trades t WHERE NOT EXISTS (SELECT 1 FROM syms s WHERE s.sym = t.sym) ORDER BY id
SELECT id FROM trades t WHERE EXISTS (SELECT 1 FROM syms s WHERE t.sym = s.sym AND s.lot > 10 LIMIT 1) ORDER BY id
SELECT name FROM syms s WHERE EXISTS (SELECT * FROM trades t WHERE t.sym = s.sym AND t.ok AND t.qty >= 100) ORDER BY name
SELECT name FROM syms WHERE NOT EXISTS (SELECT 1 FROM trades WHERE trades.sym = syms.sym) ORDER BY name
SELECT name FROM syms s WHERE EXISTS (SELECT 1 FROM trades t WHERE t.qty = s.lot) ORDER BY name
SELECT id FROM trades t WHERE EXISTS (SELECT 1 FROM syms s JOIN syms r ON r.sym = s.sym WHERE s.sym = t.sym AND r.lot < 100) ORDER BY id
SELECT id FROM trades t WHERE ok AND EXISTS (SELECT 1 FROM syms s WHERE s.sym = t.sym) OR qty = 7 ORDER BY id
SELECT id, CASE WHEN sym IN (SELECT sym FROM syms) THEN 'known' ELSE 'new' END FROM trades ORDER BY id
SELECT count(*) FROM big WHERE grp IN (SELECT lot FROM syms) AND id IN (SELECT id FROM big WHERE v > 150)
SELECT count(*) FROM big b WHERE EXISTS (SELECT 1 FROM syms s WHERE s.lot = b.grp)
SELECT k FROM edge WHERE i2 IN (SELECT i2 FROM edge) ORDER BY k
SELECT k FROM edge e WHERE EXISTS (SELECT 1 FROM edge f WHERE f.i4 = e.i4) ORDER BY k
SELECT k FROM edge e WHERE NOT EXISTS (SELECT 1 FROM edge f WHERE f.i4 = e.i4 AND f.k < 6) ORDER BY k
SELECT k FROM edge WHERE s IN (SELECT s FROM edge WHERE k > 5) ORDER BY k
SELECT k FROM edge WHERE d IN (SELECT day FROM trades) OR ts IN (SELECT ts FROM edge WHERE k = 3) ORDER BY k
SELECT k FROM ids WHERE u IN (SELECT u FROM ids WHERE b) ORDER BY k
SELECT k FROM ids WHERE b IN (SELECT ok FROM trades WHERE id = 2) ORDER BY k
SELECT k FROM edge WHERE i2 IN (SELECT i8 FROM edge WHERE k < 4) AND f8 IN (SELECT i4 FROM edge) ORDER BY k
SELECT k, (SELECT s FROM edge WHERE k = 99), (SELECT i8 FROM edge WHERE k = 99), (SELECT d FROM edge WHERE k = 99), (SELECT f8 FROM edge WHERE k = 99) FROM edge WHERE k = 1
SELECT k FROM edge WHERE i4 NOT IN (SELECT i4 FROM edge WHERE k < 3) AND k < 6 ORDER BY k
CREATE TABLE picks (k int, sym text)
INSERT INTO picks VALUES (1, 'AAPL'), (2, 'IBM'), (3, 'NONE')
UPDATE picks SET k = k + 10 WHERE sym IN (SELECT sym FROM trades WHERE qty > 50)
SELECT k, sym FROM picks ORDER BY k
DELETE FROM picks WHERE NOT EXISTS (SELECT 1 FROM trades WHERE trades.sym = picks.sym)
DELETE FROM picks WHERE k > (SELECT min(k) FROM picks)
SELECT k, sym FROM picks ORDER BY k
DROP TABLE picks
# Subqueries that name columns of the query around them.
SELECT id, (SELECT name FROM syms s WHERE s.sym = t.sym) FROM trades t ORDER BY id
SELECT id, (SELECT s.lot FROM syms s WHERE s.sym = t.sym) + 1, qty FROM trades t ORDER BY id
SELECT name, (SELECT count(*) FROM trades t WHERE t.sym = s.sym) FROM syms s ORDER BY name
SELECT name, (SELECT sum(qty) FROM trades t WHERE t.sym = s.sym), (SELECT max(px) FROM trades t WHERE t.sym = s.sym AND t.ok) FROM syms s ORDER BY name
SELECT name, (SELECT min(t.ts) FROM trades t WHERE t.sym = s.sym), (SELECT avg(t.px) FROM trades t WHERE s.sym = t.sym) FROM syms s ORDER BY name
SELECT id FROM trades t WHERE qty > (SELECT avg(u.qty) FROM trades u WHERE u.sym = t.sym) ORDER BY id
SELECT id FROM trades t WHERE px = (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym) ORDER BY id
SELECT id FROM trades t WHERE EXISTS (SELECT 1 FROM syms s WHERE s.sym = t.sym AND s.lot = t.qty) ORDER BY id
SELECT id FROM trades t WHERE NOT EXISTS (SELECT 1 FROM trades u WHERE u.sym = t.sym AND u.day = t.day AND u.ok) ORDER BY id
SELECT id FROM trades t WHERE EXISTS (SELECT 1 FROM trades u WHERE u.sym = t.sym AND u.day = t.day AND u.qty > 60) AND ok ORDER BY id
SELECT id FROM trades t WHERE qty IN (SELECT lot FROM syms s WHERE s.sym = t.sym) ORDER BY id
SELECT id FROM trades t WHERE qty NOT IN (SELECT lot FROM syms s WHERE s.sym = t.sym) ORDER BY id
SELECT id, EXISTS (SELECT 1 FROM syms s WHERE s.sym = t.sym AND s.lot = t.qty), (SELECT count(*) FROM syms s WHERE s.lot = t.qty) FROM trades t ORDER BY id
SELECT sym, count(*) FROM trades t WHERE (SELECT s.lot FROM syms s WHERE s.sym = t.sym) >= 50 GROUP BY sym ORDER BY sym
SELECT sym, sum(qty) FROM trades t WHERE qty > (SELECT min(u.qty) FROM trades u WHERE u.sym = t.sym) GROUP BY sym ORDER BY sym
SELECT t.id, s.name FROM trades t JOIN syms s ON s.sym = t.sym WHERE t.qty = (SELECT max(u.qty) FROM trades u WHERE u.sym = s.sym) ORDER BY t.id
SELECT k, (SELECT count(*) FROM edge f WHERE f.i4 = e.i4), (SELECT max(f.k) FROM edge f WHERE f.s = e.s) FROM edge e ORDER BY k
SELECT k FROM edge e WHERE EXISTS (SELECT 1 FROM edge f WHERE f.i2 = e.i2 AND f.i4 = e.i4) ORDER BY k
SELECT k, (SELECT f.s FROM edge f WHERE f.k = e.k), (SELECT f.d FROM edge f WHERE f.k = e.k), (SELECT f.f8 FROM edge f WHERE f.k = e.k AND f.k > 3) FROM edge e WHERE k < 6 ORDER BY k
SELECT k FROM ids i WHERE EXISTS (SELECT 1 FROM ids j WHERE j.u = i.u AND j.b = i.b) ORDER BY k
SELECT count(*), sum((SELECT s.lot FROM syms s WHERE s.lot = b.grp)) FROM big b
SELECT count(*) FROM big b WHERE v > (SELECT avg(c.v) FROM big c WHERE c.grp = b.grp AND c.sym = b.sym)
SELECT id, (SELECT name FROM syms s WHERE s.sym = t.sym LIMIT 1) FROM trades t WHERE id IN (SELECT max(id) FROM trades) ORDER BY id
SELECT t.id, (SELECT u.id FROM trades u WHERE u.sym = t.sym AND u.qty > 250) AS top FROM trades t ORDER BY t.id
SELECT t.id, (SELECT u.px FROM trades u WHERE u.day = t.day AND u.sym = t.sym AND u.id = t.id) FROM trades t WHERE NOT EXISTS (SELECT 1 FROM syms s WHERE s.sym = t.sym AND s.lot > 60) ORDER BY t.id
SELECT id FROM trades t WHERE (SELECT count(*) FROM trades u WHERE u.sym = t.sym) = 1 OR (SELECT count(*) FROM syms s WHERE s.sym = t.sym) = 0 ORDER BY id
SELECT s.name, (SELECT count(*) FROM trades t WHERE t.sym = s.sym) AS n FROM syms s WHERE (SELECT count(*) FROM trades t WHERE t.sym = s.sym) > 0 ORDER BY n DESC, s.name LIMIT 2
SELECT DISTINCT (SELECT s.name FROM syms s WHERE s.sym = t.sym) AS name FROM trades t WHERE ok ORDER BY name
SELECT id, CASE WHEN EXISTS (SELECT 1 FROM trades u WHERE u.sym = t.sym AND u.day = t.day AND u.id <> 1) THEN 'pair' ELSE 'one' END FROM trades t ORDER BY id
# The time is one all through a statement.
SELECT (SELECT now()) = now(), now() IN (SELECT now() FROM trades), now() = current_timestamp
SELECT count(*) FROM (SELECT DISTINCT now() AS n FROM trades) x
SELECT count(*) FROM trades a JOIN trades b ON a.id = b.id WHERE now() - interval '1 hour' = now() - interval '60 minutes'
WITH c AS (SELECT now() AS n) SELECT count(*) FROM c WHERE n = now()
SELECT count(*) FROM trades WHERE now() = now() AND current_date = now()::date
# A time goes round midnight however long the interval.
SELECT time '10:00' + interval '500 hours', time '10:00' + interval '590 hours', time '10:00' + interval '600 hours', time '10:00' - interval '25 days', interval '700 hours 5 minutes' + time '10:00'
SELECT k, t + interval '30 days', t - interval '30 days 1 second' FROM edge WHERE k < 6 ORDER BY k
# date_trunc where a column is named as a unit is.
SELECT id, date_trunc('day', ts) + interval '1 hour', date_trunc('day', ts) = day, ts - date_trunc('day', ts) FROM trades ORDER BY id
SELECT max(date_trunc('day', ts)), min(date_trunc('hour', ts - interval '10 hours')) FROM trades
SELECT day, count(*) FROM trades WHERE date_trunc('day', ts) = day::timestamp GROUP BY day ORDER BY day
SELECT date_trunc('month', ts) AS m, count(*) FROM trades GROUP BY date_trunc('month', ts) ORDER BY m
# What is taken from a timestamp or a date and has no type is one more.
SELECT timestamp '2026-07-11 10:00:00' - '2026-07-10 10:00:00' = interval '24 hours', date '2026-07-11' - '2026-07-10'
# A list as an array in text, as drivers send one.
SELECT id FROM trades WHERE id = ANY ('{1,2,9}') AND sym = ANY ('{AAPL,"MSFT"}'::text[]) ORDER BY id
SELECT id FROM trades WHERE id = ANY ('{}'::bigint[]) OR NOT (qty = ANY ('{100, 250}')) ORDER BY id
SELECT id FROM trades WHERE day = ANY ('{2026-07-10}'::date[]) AND px = ANY ('{190.25,1.5,410}') ORDER BY id
# A pattern put together of constants.
SELECT id FROM trades WHERE sym LIKE '%' || 'A' || '%' AND sym NOT LIKE 'M' || '%' ORDER BY id
# UNION ALL of numbers of two kinds.
SELECT id FROM trades WHERE id < 3 UNION ALL SELECT 7::int UNION ALL SELECT 8::smallint ORDER BY 1
SELECT px FROM trades WHERE id = 1 UNION ALL SELECT 0 UNION ALL SELECT qty FROM trades WHERE id = 2 ORDER BY 1
SELECT 'n' AS kind, lot FROM syms UNION ALL SELECT sym, qty FROM trades WHERE id = 1 ORDER BY 2, 1
# A transaction that reads, and one that writes and commits.
BEGIN; SELECT count(*) FROM big; COMMIT
START TRANSACTION ISOLATION LEVEL READ COMMITTED; SELECT min(id), max(id) FROM big; END
BEGIN READ ONLY; SELECT count(*) FROM big WHERE grp = 5; ROLLBACK
CREATE TABLE txd (a int); BEGIN; INSERT INTO txd VALUES (1), (2); COMMIT; SELECT a FROM txd ORDER BY a; DROP TABLE txd
BEGIN READ ONLY; CREATE TABLE txd (a int)
BEGIN READ ONLY; DELETE FROM big WHERE id = 1
BEGIN; SELECT 1; ROLLBACK; SELECT 2
CREATE TABLE txr (a int)
