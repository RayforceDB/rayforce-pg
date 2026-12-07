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
-- Values at the edges of their types, and text that needs care.
CREATE TABLE edge (k int, i2 smallint, i4 int, i8 bigint, f4 real, f8 float8, d date, t time, ts timestamp, s text);
INSERT INTO edge VALUES
  (1, 32767, 2147483647, 9223372036854775807, 1.5, 1.7976931348623157e308, '9999-12-31', '23:59:59.999', '2262-04-11 23:47:16.854775', 'z'),
  (2, -32767, -2147483647, -9223372036854775807, -1.5, -1.7976931348623157e308, '0001-01-01', '00:00:00', '1708-01-01 00:00:00', 'a'),
  (3, 0, 0, 0, 0, 0, '1970-01-01', '12:00:00', '1970-01-01 00:00:00', ' '),
  (4, 1, 1, 1, 0.1, 5e-324, '1999-12-31', '00:00:00.001', '1999-12-31 23:59:59.999999', E'tab\there'),
  (5, -1, -1, -1, 3.4028235e38, 0.1, '2000-01-01', '01:02:03', '2000-01-01 00:00:00', E'line\nbreak');
INSERT INTO edge (k, s) VALUES
  (6, E'back\\slash "quoted" it''s'),
  (7, E'cr\rhere'),
  (8, 'юникод ✓ 日本'),
  (9, '(paren) [brack] {brace} ;semi');
CREATE TABLE ids (k int, u uuid, b bool);
INSERT INTO ids VALUES
  (1, 'ffffffff-ffff-ffff-ffff-ffffffffffff', true),
  (2, '00000000-0000-0000-0000-000000000001', false),
  (3, 'E49A3EB4-5A61-488A-A195-B430D0CCE14D', true);
