SELECT * FROM trades;
select sym, qty * 2 as dbl, px from trades where qty >= 200 and sym <> 'MSFT' order by qty desc limit 5;
SELECT id FROM trades WHERE note IS NULL; SELECT ok FROM trades ORDER BY id LIMIT 1 OFFSET 1;
select * from trades where qty > 1000;
SELECT nope FROM trades;
SELECT * FROM nope;
SELECT sym FROM trades GROUP BY sym;
SELEC;
BEGIN;
