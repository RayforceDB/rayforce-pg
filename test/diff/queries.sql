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
