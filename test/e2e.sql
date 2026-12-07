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
BEGIN;
