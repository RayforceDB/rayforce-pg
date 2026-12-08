SELECT * FROM trades;
select sym, qty * 2 as dbl, px from trades where qty >= 200 and sym <> 'MSFT' order by qty desc limit 5;
SELECT id FROM trades WHERE note IS NULL; SELECT ok FROM trades ORDER BY id LIMIT 1 OFFSET 1;
select * from trades where qty > 1000;
SELECT nope FROM trades;
SELECT * FROM nope;
SELECT sym FROM trades FOR UPDATE;
SELEC;
\dt
\dn
\d trades
SELECT column_name, data_type FROM information_schema.columns WHERE table_name = 'Trades' AND ordinal_position < 3;
SHOW server_version;
SHOW TRANSACTION ISOLATION LEVEL;
SHOW TimeZone;
SELECT current_setting('server_version_num')::int/100 AS version;
CREATE TABLE names (id int, n int, r int, "where" bool, "from" int);
INSERT INTO names VALUES (1, 1, 5, false, 0), (2, 2, 6, false, 0), (3, 3, 7, false, 0), (4, 4, 8, false, 0);
DELETE FROM names WHERE n = 1;
UPDATE names SET n = n + 1 WHERE id < 3;
UPDATE names SET r = n WHERE id = 3;
DELETE FROM names WHERE r = 8 RETURNING id, n, r;
SELECT id, n, r FROM names ORDER BY id;
UPDATE names SET "where" = true WHERE id = 2;
UPDATE names SET "from" = 1;
DROP TABLE names;
CREATE TABLE n (a int);
INSERT INTO n VALUES (-7), (8);
DELETE FROM n WHERE a > 100;
SELECT a, (a + 1) / (a - 9), (a + 1) % 3, round((a + 1) / 4.0), coalesce(a + 1, a, 0), ((((a / 2) / 2) / 2) / 2) / 2 FROM n ORDER BY a;
DELETE FROM n;
SELECT count(*) FROM n;
DROP TABLE n;
BEGIN;
