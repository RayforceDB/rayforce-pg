# One statement per line. Each answers otherwise than PostgreSQL does, for a
# reason given here and in the README; divergent.out has the answers.
#
# NULL is a value like another: it equals itself, is less than any other and
# is counted.
SELECT k FROM edge WHERE i2 = i2 ORDER BY k
SELECT k FROM edge WHERE i2 < 0 ORDER BY k
SELECT k FROM edge WHERE d < '1970-01-01' ORDER BY k
SELECT count(i2), count(s), count(*) FROM edge
SELECT k FROM edge WHERE i2 <> 1 ORDER BY k
SELECT a.k, b.k FROM edge a JOIN edge b ON a.i2 = b.i2 AND a.k < b.k WHERE a.k > 5 ORDER BY 1, 2
SELECT k FROM edge ORDER BY i2, k
SELECT k FROM edge ORDER BY i2 DESC, k
# An empty string is NULL.
SELECT '' IS NULL, octet_length('')
INSERT INTO edge (k, s) VALUES (30, ''); SELECT k, s IS NULL FROM edge WHERE k = 30
# bool has no NULL. The uuid of all zeros is a uuid's NULL, and is refused.
INSERT INTO ids VALUES (9, '00000000-0000-0000-0000-000000000000', true)
INSERT INTO ids (k, u) VALUES (9, 'e49a3eb4-5a61-488a-a195-b430d0cce14d')
# Integers do not overflow into an error: int2 and int4 widen, int8 runs
# into NULL.
SELECT i2 + i2, i4 + 1, i8 + 1 FROM edge WHERE k = 1
# The least value of an integer type is its NULL, and is refused.
INSERT INTO edge (k, i2) VALUES (20, -32768)
INSERT INTO edge (k, i4) VALUES (20, -2147483648)
INSERT INTO edge (k, i8) VALUES (20, -9223372036854775808)
# Division by zero is NULL.
SELECT k, 1 / i4, f8 / 0 FROM edge WHERE k = 3
# A number with a decimal point is float8, not numeric.
SELECT 0.1 + 0.2, 1.10, 10 / 4.0
SELECT avg(i2) FROM edge WHERE k < 6
# A time is kept to the millisecond, a timestamp between 1708 and 2292.
INSERT INTO edge (k, t) VALUES (20, '00:00:00.000001')
INSERT INTO edge (k, ts) VALUES (20, '1600-01-01 00:00:00')
INSERT INTO edge (k, ts) VALUES (20, '9999-12-31 00:00:00')
INSERT INTO edge (k, d) VALUES (20, '0044-03-15 BC')
# NaN and Infinity are refused.
INSERT INTO edge (k, f8) VALUES (20, 'NaN')
SELECT 'Infinity'::float8
# upper() and lower() change the letters of ASCII alone.
SELECT upper(s), lower('ЮНИКОД Abc') FROM edge WHERE k = 8
# Nothing of the above was stored.
SELECT count(*) FROM edge WHERE k = 20
# An interval is hours, minutes and seconds with no days of its own, and
# one of months or years is refused.
SELECT interval '1 day 02:00:00', ts - timestamp '2026-07-09 00:00:00' FROM trades WHERE id = 2
SELECT ts + interval '1 month' FROM trades WHERE id = 2
# extract gives double precision, as date_part does, where PostgreSQL gives
# numeric.
SELECT extract(second FROM ts) FROM trades WHERE id = 2
# There is no time zone: date_trunc of a date and to_timestamp give a
# timestamp without one.
SELECT date_trunc('month', day), to_timestamp(86400) FROM trades WHERE id = 1
# A time is kept to the millisecond.
SELECT ts::time FROM trades WHERE id = 1
# NOT IN takes a NULL of the subquery for a value like another, where
# PostgreSQL then finds no row at all.
SELECT k FROM edge WHERE k NOT IN (SELECT i2 FROM edge) AND k < 4 ORDER BY k
# A subquery names a column of the query around it as equal to one of its
# own, and stands in WHERE or among columns that are not grouped.
SELECT name, (SELECT count(*) FROM trades t WHERE t.sym = s.sym AND t.qty > s.lot) FROM syms s ORDER BY name
SELECT sym, count(*), (SELECT s.name FROM syms s WHERE s.sym = t.sym) FROM trades t GROUP BY sym ORDER BY sym
SELECT id, (SELECT max(u.qty) + 1 FROM trades u WHERE u.sym = t.sym) FROM trades t ORDER BY id
# Two rows of such a subquery for one key are refused though no row of the
# query asks for that key.
SELECT id, (SELECT u.id FROM trades u WHERE u.sym = t.sym) FROM trades t WHERE sym = 'IBM'
# EXISTS of an aggregate, true whatever it counts, is refused where it
# names the row around it.
SELECT id FROM trades t WHERE EXISTS (SELECT count(*) + 1 FROM syms s WHERE s.sym = t.sym) ORDER BY id
# A timestamp is not rounded to fewer digits.
SELECT ts::timestamp(0) FROM trades WHERE id = 5
# What a transaction wrote is there at once: a ROLLBACK after a write is an
# error, and the row stays.
BEGIN; INSERT INTO txr VALUES (1); ROLLBACK
SELECT count(*) FROM txr
# No more than READ COMMITTED is kept, and there are no savepoints.
BEGIN ISOLATION LEVEL REPEATABLE READ; SELECT 1; COMMIT
BEGIN; SAVEPOINT a; RELEASE a; COMMIT
