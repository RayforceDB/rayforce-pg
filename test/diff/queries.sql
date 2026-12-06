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
