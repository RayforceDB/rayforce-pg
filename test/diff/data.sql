CREATE TABLE trades (id int, sym text, qty bigint, px float8, day date, ts timestamp, ok bool);
INSERT INTO trades VALUES
  (1, 'AAPL', 100, 1.5,  '2026-07-10', '2026-07-10 09:30:00.123456', true),
  (2, 'GOOG', 200, 2.25, '2026-07-11', '2026-07-11 00:00:00',        false),
  (3, 'AAPL', 300, 3.5,  '2026-07-12', '2026-07-12 12:00:00',        true),
  (4, 'MSFT', 400, 4.0,  '2000-01-01', '1999-12-31 23:59:59',        false),
  (5, 'GOOG', 50,  0.75, '2026-07-10', '2026-07-10 16:00:00.5',      true),
  (6, 'IBM',  7,   10.0, '2025-01-31', '2025-01-31 08:15:00',        false);
CREATE TABLE syms (sym text, name text, lot bigint);
INSERT INTO syms VALUES
  ('AAPL', 'Apple',     100),
  ('GOOG', 'Alphabet',  50),
  ('IBM',  'IBM',       7),
  ('ORCL', 'Oracle',    10);
