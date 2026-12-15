# SQL

rayforce has no SQL: it has Rayfall. Each statement a client sends is
parsed by PostgreSQL's own parser (libpg_query), translated to Rayfall
source, and evaluated by the rayforce server. Because the parser is
PostgreSQL's, every statement PostgreSQL accepts is read; what cannot be
translated is refused with SQLSTATE `0A000` and a message naming the
construct. Nothing is half done: a statement is translated whole or not
at all.

This page goes through what is translated. The Rayfall shown for a
statement is the translation the unit test `test/sql_test.c` expects,
over its table `Trades` with the columns `Sym`, `Qty`, `Px`, `Day`, `Ts`,
`Tm` and `Ok`. The answers shown are those of `psql` over the table
`Trades` of `test/e2e.rfl`:

```
 Sym  | Qty |  Px  |    Day     |             Ts             | Ok |   Note    | Id 
------+-----+------+------------+----------------------------+----+-----------+----
 AAPL | 100 |  1.5 | 2026-07-10 | 2026-07-10 09:30:00.123456 | t  | first     |  1
 GOOG | 200 | 2.25 | 2026-07-11 | 2026-07-11 00:00:00        | f  |           |  2
      |     |      |            |                            | t  | third row |  3
 MSFT | 400 |    4 | 2000-01-01 | 1999-12-31 23:59:59        | f  | x         |  4
```

Where an answer is not the one PostgreSQL would give, it is by rayforce's
nature: [Differences from PostgreSQL](differences.md) has each case.

## Names

Every global table of the rayforce server is a table of the schema
`public`, and may be written `trades` or `public.trades`.

A name in lower case, which is what PostgreSQL makes of a name written
without quotes, matches a table or column of any case when exactly one
does. A name quoted with capitals matches only as it is written.

```sql
select sym, QTY as q, qty from "Trades" t
```

```
(select {from: Trades _c0: Sym _c1: Qty _c2: Qty})
```

The columns of the result are named `Sym`, `q` and `Qty`: a column is
named as the table has it, and an alias as it is written.

| Statement | Answer |
| --- | --- |
| `SELECT nope FROM trades` | `42703` column "nope" does not exist |
| `SELECT * FROM nope` | `42P01` relation "nope" does not exist |
| `SELECT "QTY" FROM trades` | `42703` column "QTY" does not exist |
| `SELECT ab FROM dup`, where `dup` has the columns `Ab` and `AB` | `42702` column reference "ab" is ambiguous |
| `SELECT x.sym FROM trades` | `42P01` missing FROM-clause entry for table "x" |

## SELECT

### Columns and WHERE

```sql
SELECT sym, qty * 2 AS dbl, px FROM trades WHERE qty >= 200 ORDER BY qty DESC LIMIT 5;
```

```
 Sym  | dbl |  Px  
------+-----+------
 MSFT | 800 |    4
 GOOG | 400 | 2.25
(2 rows)
```

`*`, `t.*`, columns with or without their table or its alias, expressions
and aliases are taken. A `SELECT` with no `FROM` gives one row:

```sql
SELECT 1, 'a' AS s
```

```
(select {from: (table [_] (list [0])) _c0: 1 _c1: "a"})
```

`WHERE` takes any expression of [those below](#expressions):

```sql
SELECT sym FROM trades WHERE qty >= 10 AND (px < 2 OR NOT sym = 'b')
  AND px IS NOT NULL AND sym IS NULL AND qty <> 3
```

```
(select {from: Trades _c0: Sym where: (and (>= Qty 10) (or (< Px 2)
(not (== Sym "b"))) (not (nil? Px)) (nil? Sym) (!= Qty 3))})
```

### ORDER BY

`ORDER BY` takes a column of the result by its name, its alias or its
place, with `ASC` or `DESC`. It also takes a column of the table that is
not selected, when the query is neither grouped nor `DISTINCT`.

```sql
SELECT sym AS s, qty FROM trades ORDER BY s DESC, px, 2 ASC NULLS FIRST
```

```
(select {from: Trades _c0: Sym _c1: Qty desc: _c0 asc: Px asc: _c1})
```

An expression is taken when the select list has it too:

```sql
SELECT sym, qty * 2 FROM trades ORDER BY qty * 2 DESC
```

NULL sorts first in ascending order and last in descending. `NULLS FIRST`
and `NULLS LAST` are taken where they say the same, and refused where they
would change the order: `ASC NULLS LAST` and `DESC NULLS FIRST`.

### LIMIT and OFFSET

Either may come without the other. Each takes a constant that is not
negative, or a parameter.

```sql
SELECT sym FROM trades ORDER BY qty LIMIT 5 OFFSET 2
```

```
(select {from: Trades _c0: Sym asc: Qty take: [2 5]})
```

`FETCH FIRST n ROWS ONLY` is read as `LIMIT n`. `LIMIT ALL` is refused.

### DISTINCT

```sql
SELECT DISTINCT sym, ok FROM trades ORDER BY 1 LIMIT 3
```

```
(select {from: (distinct (select {from: Trades _c0: Sym _c1: Ok})) asc:
_c0 take: 3})
```

`DISTINCT ON (...)` is refused.

### Aggregates, GROUP BY and HAVING

The aggregates are `count(*)`, `count(x)`, `count(DISTINCT x)`, `sum`,
`avg`, `min` and `max`.

```sql
SELECT ok, count(*), sum(qty), avg(px) FROM trades
GROUP BY ok HAVING count(*) > 1 ORDER BY ok;
```

```
 Ok | count | sum |  avg  
----+-------+-----+-------
 f  |     2 | 600 | 3.125
 t  |     2 | 100 |   1.5
(2 rows)
```

A grouped query becomes two selects: the inner one groups and aggregates,
the outer one computes the select list, filters by `HAVING` and sorts.

```sql
SELECT sum(qty) + 1, sym, sum(qty) FROM trades GROUP BY sym
HAVING sum(qty) > 10 AND count(*) > 0 ORDER BY sum(qty) DESC, sym LIMIT 2
```

```
(select {from: (select {from: Trades by: {_g0: Sym} _a0: (sum Qty) _a1:
(count Sym)}) _c0: (+ _a0 1) _c1: _g0 _c2: _a0 where: (and (> _a0 10) (>
_a1 0)) desc: _c2 asc: _c1 take: 2})
```

`GROUP BY` takes columns, expressions, aliases of the select list and
places in it (`GROUP BY 1, d`). `ORDER BY` of a grouped query takes a
group key, an aggregate, or what is in the select list.

| Statement | Answer |
| --- | --- |
| `SELECT sym, qty, count(*) FROM trades GROUP BY sym` | `42803` column "Qty" must appear in the GROUP BY clause or be used in an aggregate function |
| `SELECT sym FROM trades WHERE sum(qty) > 1` | `42803` aggregate functions are not allowed here |
| `SELECT sym FROM trades GROUP BY 3` | `42P10` GROUP BY position 3 is not in select list |
| `SELECT sum(qty) OVER () FROM trades` | `0A000` a window function is not supported |
| `SELECT sum(qty) FILTER (WHERE ok) FROM trades` | `0A000` this aggregate form is not supported |
| `SELECT *, count(*) FROM trades` | `0A000` * in a grouped query is not supported |

## Joins

`JOIN`, `LEFT JOIN`, `RIGHT JOIN` and `FULL JOIN` are taken when the `ON`
condition has an equality between a column of one side and a column of
the other. Several joins may follow one another.

```sql
SELECT t.id, s.name FROM trades t LEFT JOIN syms s ON s.sym = t.sym ORDER BY t.id;
```

```
 Id | name  
----+-------
  1 | Apple
  2 | 
  3 | 
  4 | 
(4 rows)
```

(`syms` here holds `('AAPL', 'Apple')` and `('IBM', 'IBM')`.)

An inner join may have more in its `ON` than the equality; the rest
becomes a filter over the joined rows:

```sql
SELECT b.qty, a.* FROM dup a JOIN trades b ON a."Ab" = b.qty AND b.px > 1
ORDER BY b.px
```

```
(select {from: (select {from: (inner-join [_j0_0] (select {from: dup _j0_0:
Ab _s1_0: Ab _s1_1: AB}) (select {from: Trades _j0_0: Qty _s2_0: Sym _s2_1:
Qty _s2_2: Px _s2_3: Day _s2_4: Ts _s2_5: Tm _s2_6: Ok})) where: (> _s2_2
1)}) _c0: _s2_1 _c1: _s1_0 _c2: _s1_1 asc: _s2_2})
```

An outer join may have, beside its equalities, conditions on the side
that may be missing; those rows are picked before they are joined. Any
other condition between the two sides is refused.

Two tables in `FROM` with a comma are a join when `WHERE` has the
equality between them:

```sql
SELECT t.id, s.name FROM trades t, syms s WHERE s.sym = t.sym AND t.qty > 100
```

A table may be joined to itself under two aliases. A table of rayforce
cannot be joined to a table of the catalog.

| Statement | Answer |
| --- | --- |
| `SELECT * FROM trades, dup` | `0A000` CROSS JOIN is not supported |
| `SELECT * FROM trades CROSS JOIN dup` | `0A000` CROSS JOIN is not supported |
| `SELECT * FROM trades JOIN dup ON true` | `0A000` a join with no equality between columns of its sides is not supported |
| `SELECT * FROM trades a JOIN trades b USING (sym)` | `0A000` JOIN ... USING is not supported |
| `SELECT * FROM trades NATURAL JOIN odd` | `0A000` NATURAL JOIN is not supported |
| `SELECT * FROM trades a LEFT JOIN trades b ON a.qty = b.qty AND a.px > 1` | `0A000` an outer join on a condition between its sides ... is not supported |
| `SELECT * FROM trades, dup, dup d2 WHERE ...` | `0A000` more than two items in FROM |
| `SELECT qty FROM trades a JOIN trades b ON a.qty = b.qty` | `42702` column reference "qty" is ambiguous |

## A query in FROM, and WITH

A subquery may stand in `FROM`, under an alias or without one. Its
columns are read by the names it gives them.

```sql
SELECT * FROM (SELECT ok, sum(qty) AS total FROM trades GROUP BY ok) x
WHERE total > 100 ORDER BY ok;
```

```
 Ok | total 
----+-------
 f  |   600
(1 row)
```

```sql
SELECT s.q + 1, s.* FROM (SELECT qty AS q, sym FROM trades WHERE ok) s
WHERE q > 5 ORDER BY sym
```

```
(select {from: (xcol (select {from: Trades _c0: Qty _c1: Sym where: Ok}) [_s0 _s1])
_c0: (+ _s0 1) _c1: _s0 _c2: _s1 where: (> _s0 5) asc: _c2})
```

`WITH` names a query for the statement that follows; a later one may read
an earlier one, and each may be joined like a table:

```sql
WITH big AS (SELECT sym, sum(qty) AS total FROM trades GROUP BY sym)
SELECT t.sym, big.total FROM trades t JOIN big ON big.sym = t.sym
```

Refused: `WITH RECURSIVE`, `LATERAL`, a list of column names behind the
alias (`AS x (k)`), and a function in `FROM` (`generate_series(...)`).

## UNION ALL

The rows of both sides, sorted and cut as one. The sides must have as
many columns, of the same types.

```sql
SELECT sym, qty FROM trades WHERE ok UNION ALL SELECT sym, qty FROM trades
ORDER BY qty DESC, 1 LIMIT 3
```

```
(select {from: (union-all (select {from: Trades _c0: Sym _c1: Qty where: Ok})
(select {from: Trades _c0: Sym _c1: Qty})) desc: _c1 asc: _c0 take: 3})
```

Where a column is a number of one kind on one side and of another on the
other (`integer` and `bigint`, either and `double precision`), the
narrower side is made the wider; `text` of rayforce's two kinds is text.
Anything else must be cast by hand.

| Statement | Answer |
| --- | --- |
| `SELECT sym FROM trades UNION ALL SELECT qty FROM trades` | `42804` UNION types of column 1 cannot be matched: a cast on one side makes them one |
| `SELECT sym FROM trades UNION ALL SELECT sym, qty FROM trades` | `42601` each UNION query must have the same number of columns |
| `SELECT sym FROM trades UNION SELECT sym FROM trades` | `0A000` a set operation is not supported |

`UNION` without `ALL`, `INTERSECT` and `EXCEPT` are refused. The one
exception is a `UNION` in a query over the catalog, one side of which is
a table that is always empty; see
[Catalog](catalog.md#tables-that-are-always-empty).

## Expressions

| Kind | What is taken |
| --- | --- |
| Comparison | `=`, `<>`, `!=`, `<`, `<=`, `>`, `>=` |
| Arithmetic | `+`, `-`, `*`, `/`, `%`, unary `-` |
| Logic | `AND`, `OR`, `NOT` |
| Text | `\|\|` of text, `LIKE`, `NOT LIKE`, `ILIKE`, `~`, `!~` |
| Sets | `IN (...)`, `NOT IN (...)`, `= ANY (ARRAY[...])`, `BETWEEN`, `NOT BETWEEN` |
| Tests | `IS NULL`, `IS NOT NULL`, `IS TRUE`, `IS NOT TRUE`, `IS FALSE`, `IS NOT FALSE` |
| Choice | `CASE`, `coalesce`, `nullif` |
| Conversion | `CAST(x AS type)`, `x::type` |

### Constants

A number without a decimal point is an integer; one with a point or an
exponent is `float8`, for there is no `numeric`. A constant in quotes is
read as the type of what it stands next to:

```sql
SELECT sym FROM trades WHERE day > '2026-07-10' AND '2026-07-10 09:30' < ts
  AND ts = '2026-07-10T09:30:00.5' AND ts <> '2026-07-10' AND tm = '09:30'
  AND qty = '5' AND px < '1.50' AND ok = 'yes' AND sym = 'a'
```

```
(select {from: Trades _c0: Sym where: (and (> Day 2026.07.10) (<
2026.07.10D09:30:00.000000000 Ts) (== Ts 2026.07.10D09:30:00.500000000)
(!= Ts 2026.07.10D00:00:00.000000000) (== Tm 09:30:00.000) (== Qty 5)
(< Px 1.5) (== Ok true) (== Sym "a"))})
```

A constant that is not of its type is an error where PostgreSQL has one:

| Statement | Answer |
| --- | --- |
| `... WHERE qty = '1.5'` | `22P02` invalid input syntax for type integer: "1.5" |
| `... WHERE ok = 'maybe'` | `22P02` invalid input syntax for type boolean: "maybe" |
| `... WHERE day = 'tomorrow'` | `22007` invalid input syntax for type date: "tomorrow" |
| `... WHERE day = '2024-02-31'` | `22007` invalid input syntax for type date: "2024-02-31" |
| `... WHERE ts = '2026-07-10 25:00'` | `22007` invalid input syntax for type timestamp |
| `SELECT 1e400` | `22003` "1e400" is out of range for type double precision |

A date must be a day its month has: `'2024-02-29'` is taken and
`'2023-02-29'` is not. A time zone written behind a date or a timestamp
(`'2026-07-10 09:30:00+05:30'`, a trailing `Z`) is read and set aside:
the types have no zone. [Types](types.md) has the ranges.

### Arithmetic

`/` of two integers is an integer, cut toward zero, and `%` has the sign
of its left side, as in PostgreSQL:

```sql
SELECT qty / 3, qty % 3, px / 2 FROM trades WHERE id = 1;
```

```
 ?column? | ?column? | ?column? 
----------+----------+----------
       33 |        1 |     0.75
(1 row)
```

`%` of a `float8` is refused, and so is arithmetic on text. `^` is
refused. Division by zero and integer overflow give no error; see
[Differences](differences.md#integers-do-not-overflow-into-an-error).

### LIKE and regular expressions

`LIKE` and `ILIKE` take a pattern that is a constant or a parameter, with
`%`, `_` and `\` to escape them.

```sql
SELECT id FROM trades WHERE sym LIKE '%O%' OR sym ILIKE 'aa%' ORDER BY id;
```

```
 Id 
----
  1
  2
(2 rows)
```

`~` and `!~` take a pattern, constant or parameter, made of literal text,
`.` and `.*`, anchored by `^` and `$` or not; or several such apart by
`|`, with or without parentheses around them: `'^A|OG$'`, `'^(a|b)$'`.

```sql
SELECT sym FROM trades WHERE sym ~ '^A|B$|C' AND sym !~ '^(x|y.*)$'
```

```
(select {from: Trades _c0: Sym where: (and (or (like Sym "A*") (or (like Sym "*B")
(like Sym "*C*"))) (not (or (like Sym "x") (like Sym "y*"))))})
```

There is no `~*`, and a regular expression has no brackets, classes or
repetition but `.*`: `'[A-Z]+'` is refused with `0A000`.

### IN, ANY, BETWEEN

```sql
SELECT id FROM trades WHERE qty IN (100, 400) AND px BETWEEN 1 AND 2;
SELECT id FROM trades WHERE sym = ANY (ARRAY['AAPL', 'MSFT']);
```

`IN` takes a list of expressions or a [subquery](#subqueries). `ANY` is
taken with `=`, and an `ARRAY[...]`, a subquery, or an array as drivers
send a list: one parameter, `= ANY($1)`, in text (`'{1,2,3}'`) or in
binary, of one dimension. Its elements are read as the type of what is
compared with them; an array of nothing has nothing in it. Asked what
the parameter is, the service says `text`.

### Subqueries

A subquery may stand in an expression, anywhere one may: in `WHERE`, among
the columns, in `HAVING`, in `CASE`, in an `UPDATE` or a `DELETE`.

- `x IN (SELECT ...)`, `x NOT IN (SELECT ...)` and `x = ANY (SELECT ...)`,
  of one column.
- `EXISTS (SELECT ...)` and `NOT EXISTS (SELECT ...)`.
- `(SELECT ...)` for its value: of one column and one row. Of no rows it
  is NULL; of more, `21000` more than one row returned by a subquery used
  as an expression.

A subquery is run once, before the query it stands in, and given to it
under a name: inside a `select` rayforce would take a quoted name for a
column.

```sql
SELECT sym FROM trades WHERE qty IN (SELECT qty FROM trades WHERE ok)
```

```
((fn [_q0] (select {from: Trades _c0: Sym where: (in Qty _q0)}))
 (at (select {from: Trades _c0: Qty where: Ok}) '_c0))
```

So it does not see the columns of the query around it as it stands. A
subquery that names them is rewritten, when its `WHERE` holds each of them
equal to an expression of its own tables, and the rest of the `WHERE`
speaks of those tables alone.

`EXISTS` by one such equality is the outer column `IN` the subquery:

```sql
SELECT sym FROM trades t
WHERE EXISTS (SELECT 1 FROM trades u WHERE u.sym = t.sym AND u.ok)
```

```
((fn [_q0] (select {from: Trades _c0: Sym where: (in Sym _q0)}))
 (at (select {from: Trades _c0: Sym where: Ok}) '_c0))
```

Any other is grouped by the columns it is tied by, one row for each of
their values, and the rows of the query are joined to it by a left join:
the subquery is then a column of the join, NULL where no row was joined.

```sql
SELECT sym, (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym) FROM trades t
```

```
((fn [_q0]
   (select {from: (left-join [_e5_0] (update {from: Trades _e5_0: Sym})
                             (select {from: _q0 _e5_0: _c0 _d5_v: _c1}))
            _c0: Sym _c1: _d5_v}))
 (select {from: (select {from: Trades by: {_g0: Sym} _a0: (max Px)
                         where: (not (nil? Sym))})
          _c0: _g0 _c1: _a0}))
```

Written so are:

- `(SELECT agg(...) FROM u WHERE u.k = t.k AND ...)`, one aggregate alone;
  `count` of no rows is 0, any other NULL.
- `(SELECT u.x FROM u WHERE u.k = t.k AND ...)`, a value of the one row
  there is for the key, with `LIMIT 1` of any of them.
- `EXISTS` and `NOT EXISTS` by several equalities.
- `x IN (SELECT u.x FROM u WHERE u.k = t.k)` and `NOT IN`.

The outer side of each equality is a column, up to eight of them; where
the two sides are of two kinds of number, or of text, both are made one.
A NULL key is joined to nothing, as in PostgreSQL.

Such a subquery stands in `WHERE` or among the columns of a `SELECT`
that is not grouped and has one item in `FROM` (a table, a join, a
subquery); not in `GROUP BY` queries' columns, `HAVING`, `ORDER BY`,
`UPDATE` or `DELETE`. A `LIMIT` in `EXISTS`, which some write to end it
early, is left out.

One difference from PostgreSQL: where a subquery asked for its value has
two rows for a key, the statement is refused with `21000` though no row of
the query asks for that key; PostgreSQL refuses only when one does.

| Statement | Answer |
| --- | --- |
| `SELECT sym, (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym AND u.qty > t.qty) FROM trades t` | `42P01` missing FROM-clause entry for table "t"; a subquery may name a column of the query around it as equal to one of its own, in its WHERE |
| `... (SELECT max(u.px) + 1 FROM trades u WHERE u.sym = t.sym)` | the same: more than an aggregate alone |
| `... (SELECT u.px FROM trades u WHERE u.sym = t.sym ORDER BY u.ts DESC LIMIT 1)` | the same: the first of a sorted subquery |
| `SELECT sym, count(*), (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym) FROM trades t GROUP BY sym` | the same: among grouped columns |
| `UPDATE trades t SET qty = (SELECT max(u.qty) FROM trades u WHERE u.sym = t.sym)` | the same |
| `... WHERE (qty, px) IN (SELECT qty, px FROM trades)` | `0A000` this subquery is not supported |
| `... WHERE qty > ALL (SELECT qty FROM trades)`, `qty < ANY (SELECT ...)` | `0A000` this subquery is not supported |
| `... WHERE qty IN (SELECT qty, px FROM trades)` | `42601` subquery has too many columns |
| `... WHERE day IN (SELECT qty FROM trades)` | `0A000` IN of a subquery of another type is not supported |
| `... WHERE qty IN (WITH w AS (SELECT 1) SELECT * FROM w)` | `0A000` WITH in a subquery of an expression is not supported |

Subqueries go eight deep, one inside another (`54001` beyond).

### CASE, coalesce, nullif

```sql
SELECT id, CASE WHEN qty > 150 THEN 'big' ELSE 'small' END,
       coalesce(note, '-'), nullif(qty, 400) FROM trades ORDER BY id;
```

```
 Id | case  | coalesce  | nullif 
----+-------+-----------+--------
  1 | small | first     |    100
  2 | big   | -         |    200
  3 | small | third row |       
  4 | big   | x         |       
(4 rows)
```

Both forms of `CASE` are taken: `CASE WHEN cond THEN ...` and
`CASE x WHEN value THEN ...`.

### Casts

The types a cast may name are `smallint`, `integer`, `bigint`, `real`,
`double precision`, `text`, `varchar`, `char`, `boolean`, `date`, `time`,
`timestamp`, `interval` and `uuid`.

| From | To |
| --- | --- |
| an integer | any integer type, `real`, `double precision`, `text` |
| `real`, `double precision` | each other; an integer type, rounding half to even |
| `boolean` | `text` |
| `timestamp` | `date`, `time` |
| `date` | `timestamp` |
| text | text |
| a constant in quotes | the type named, read in its input syntax |

```sql
SELECT px::int, qty::float8, id::text, ts::date FROM trades WHERE id = 2;
```

```
 Px | Qty | Id |     Ts     
----+-----+----+------------
  2 | 200 | 2  | 2026-07-11
(1 row)
```

Any other conversion is refused (`day::text`: `0A000` this conversion is
not supported), and so is a type not in the list (`qty::numeric`: `0A000`
this type is not supported).

## Functions

| Function | Notes |
| --- | --- |
| `upper(text)`, `lower(text)` | of ASCII letters alone |
| `trim(text)`, `btrim(text)` | of spaces at both ends; no `ltrim`, `rtrim` |
| `substr(text, from, count)`, `substring(text from n for count)` | `from` a constant of 1 or more; the count is required; both count bytes |
| `replace(text, from, to)` | |
| `octet_length(text)` | the length in bytes; there is no `length()` |
| `format(template, text...)` | `%s` and `%%` alone, of text |
| `abs(x)` | |
| `floor(x)`, `ceil(x)`, `ceiling(x)`, `sqrt(x)` | give `double precision` |
| `round(x)` | of one argument; one half goes to the even neighbour |
| `coalesce(...)`, `nullif(a, b)` | |
| `current_setting('name')` | of the settings `SHOW` knows |

```sql
SELECT id, upper(sym), lower(sym), sym || '!', substr(sym, 2, 2),
       octet_length(sym), replace(sym, 'A', 'a')
FROM trades WHERE sym IS NOT NULL ORDER BY id;
```

```
 Id | upper | lower | ?column? | substr | octet_length | replace 
----+-------+-------+----------+--------+--------------+---------
  1 | AAPL  | aapl  | AAPL!    | AP     |            4 | aaPL
  2 | GOOG  | goog  | GOOG!    | OO     |            4 | GOOG
  4 | MSFT  | msft  | MSFT!    | SF     |            4 | MSFT
(3 rows)
```

```sql
SELECT format('%s', sym), format('<%s|%s>%%', sym, 'x') FROM trades
```

```
(select {from: Trades _c0: Sym _c1: (concat (concat (concat (concat "<" Sym) "|")
"x") ">%")})
```

The functions that tell of the session, `version()`, `current_user`,
`current_database()` and the rest, are in
[Catalog](catalog.md#session-functions).

Any other function is refused: `0A000` function length with these
arguments is not supported.

## Dates and times

**The clock.** `now()`, `current_timestamp`, `localtimestamp`,
`transaction_timestamp()`, `statement_timestamp()` and `clock_timestamp()`
are the time it is, a `timestamp`; `current_date` is its date, and
`current_time` and `localtime` its time of day. The clock is rayforce's,
in UTC: there is no time zone, and `SET TIME ZONE` changes nothing. It is
read once for a statement: every `now()` in it, in each of its rows and
subqueries, is the same instant, `clock_timestamp()` too.

**Intervals.** `interval '1 day 02:03:04.5'`, `'90 minutes'::interval`,
`interval '3 hours ago'`: weeks, days, hours, minutes, seconds,
milliseconds and microseconds, by their names and short names, and
`HH:MM:SS`; a number alone is seconds. An interval is a length of time,
kept as rayforce's `TIMESPAN`, so one of months or years, which are of no
one length, is refused. It is added to and taken from a `timestamp`, a
`date` (the answer is a `timestamp`) and a `time` (which goes round
midnight), and from another interval; multiplied and divided by a number;
and compared. Text of no type added to a timestamp or a time is read as
one: `ts + '1 day'`.

**Parts.** `date_trunc('unit', x)` of a `timestamp` or a `date` is a
`timestamp`, the unit one of `year`, `quarter`, `month`, `week` (which
begins on Monday), `day`, `hour`, `minute`, `second`.
`extract(field FROM x)` and `date_part('field', x)` are the same thing and
give `double precision`: `year`, `quarter`, `month`, `day`, `doy`, `dow`
(Sunday 0), `isodow` (Monday 1), `hour`, `minute`, `second` with its
fraction, and `epoch`, the seconds from 1970; of a `time`, the last four.
`to_timestamp(seconds)` is `epoch` the other way.

```sql
SELECT sym, date_trunc('month', ts), extract(dow FROM day) FROM trades
WHERE ts > now() - interval '30 days'
```

```
((fn [_clk]
   ((fn [_q0] (select {from: Trades _c0: Sym _c1: (trunc _q0 Ts)
                       _c2: (as 'F64 (% (dow Day) 7))
                       where: (> Ts (- _clk (as 'TIMESPAN 2592000000000000)))}))
    'month))
 (.time.utc))
```

The clock is read once, outside, and so is the unit named: inside a
`select` rayforce would take `'month` for a column of that name.

| Statement | Answer |
| --- | --- |
| `SELECT interval '1 month'` | `0A000` an interval of months or years is not supported |
| `SELECT interval '1' day` | `0A000` an interval of named fields or of a precision is not supported |
| `SELECT interval 'soon'` | `22007` invalid input syntax for type interval: "soon" |
| `SELECT date_trunc('decade', ts) FROM trades` | `0A000` date_trunc to "decade" is not supported |
| `SELECT extract(year FROM localtime)` | `0A000` extract of "year" is not supported for this type |

## INSERT

```sql
INSERT INTO dup VALUES (1, 2), (-3, NULL)
```

```
(do (insert 'dup (list (as 'I64 [1 -3]) (as 'I64 [2 0Nl]))) 0)
```

The tag is `INSERT 0 2`. `INSERT ... VALUES` takes rows of constants and
parameters, with or without a list of columns. A column that is left out
is NULL:

```sql
INSERT INTO trades (day, sym, ok) VALUES ('2026-07-10', 'a', true)
```

```
(do (insert 'Trades (list (as 'SYM ["a"]) (as 'I64 [0Nl]) (as 'F64
[0Nl]) (as 'DATE [2026.07.10]) (as 'TIMESTAMP [0Nl]) (as 'TIME [0Nl]) (as
'B8 [true]))) 0)
```

Each value is read as the type of its column and held to that type's
range, where rayforce by itself would cut it to fit:

| Statement | Answer |
| --- | --- |
| `INSERT INTO dup VALUES ('x', 2)` | `22P02` invalid input syntax for type integer: "x" |
| `INSERT INTO narrow (h) VALUES (32768)`, `h` a `smallint` | `22003` value "32768" is out of range for type smallint |
| `INSERT INTO narrow (e) VALUES (1e39)`, `e` a `real` | `22003` ... out of range for type real |
| `INSERT INTO dup VALUES (1, 2, 3)` | `42601` INSERT has more expressions than target columns |
| `INSERT INTO trades (sym, sym) VALUES ('a', 'b')` | `42701` column "sym" specified more than once |
| `INSERT INTO trades (sym) VALUES ('a')`, `Ok` a `boolean` | `0A000` column "Ok" cannot hold a NULL |
| `INSERT INTO dup VALUES (1 + 1, 2)` | `0A000` INSERT of a value that is neither a constant nor the time it is is not supported |
| `INSERT INTO trades (qty) VALUES (now())` | `42804` column "Qty" is of a type that holds no date or time |
| `INSERT INTO trades (ts) VALUES (now()) RETURNING ts` | `0A000` RETURNING where a value is the time it is is not supported |
| `INSERT INTO dup SELECT * FROM dup` | `0A000` INSERT ... SELECT is not supported |

A number with a fraction given to a column of whole numbers is rounded as
a cast rounds it, one half to the even neighbour:

```sql
INSERT INTO narrow (h, i) VALUES (2.5, 3.5), (-2.5, 2.6)
```

stores `2` and `-2` in `h`, `4` and `3` in `i`.

`ON CONFLICT` is refused. An `INSERT` into a table that has a column of a
type with no PostgreSQL type is refused, for the column could not be
filled.

## UPDATE

```sql
UPDATE trades SET qty = qty + 1, px = 2, sym = 'z' WHERE qty > 5
```

```
(first (list (count (select {from: Trades where: (> Qty 5)})) (update
{Qty: (+ Qty 1) Px: (as 'F64 2) Sym: "z" from: 'Trades where: (> Qty
5)})))
```

The rows the `WHERE` picks are counted first, and the count follows the
tag: `UPDATE 2`. A value is an expression over the row, converted to the
type of its column; a constant is held to the column's range as in
`INSERT`. Without `WHERE` every row is changed.

A column of any type but `boolean` may be set to NULL:

```sql
UPDATE narrow SET h = NULL, e = NULL WHERE i = 1
```

```
(first (list (count (select {from: narrow where: (== i 1)})) (update {h:
0Nh e: 0Ne from: 'narrow where: (== i 1)})))
```

Refused: `UPDATE ... FROM`, `SET x = DEFAULT`, an assignment to a part of
a column, and a value that cannot be converted to the column's type
(`UPDATE trades SET day = qty`). So is the setting of a column named
`from`, `where` or `by`, which rayforce's `update` reads as its own
words: `0A000` UPDATE of a column named "where" is not supported.

A value that is checked on its way to a narrower type (`v::smallint`, or
`SET v = v + 1` of an `integer` column, whose sum is a `bigint`) is
refused in a table with a column named `max`, `min`, `if`, `or`, `and`,
`not`, `abs`, `as` or `raise`: the check calls rayforce's functions of
those names, and rayforce would read the column. A constant that fits
needs no check, and is taken.

## DELETE

```sql
DELETE FROM trades WHERE ok
```

```
(first (list (count (select {from: Trades where: Ok})) (delete {from:
'Trades where: Ok})))
```

Without `WHERE` the table is emptied and keeps its columns:

```
(first (list (count Trades) (set Trades (take Trades 0))))
```

`DELETE ... USING` is refused.

## RETURNING

Each of the three may end in `RETURNING` with columns of the table, `*`,
and aliases; an expression is refused.

- An `INSERT` returns the rows as it wrote them.
- An `UPDATE` returns the rows as they are after it, read back by its
  `WHERE`. So it may not set a column its `WHERE` names: the rows could
  not be found again.
- A `DELETE` returns the rows as they were, read before they go.

```
=> INSERT INTO t VALUES (1, 'x', 1.5), (2, 'y', 2.5) RETURNING a, b AS name;
 a | name 
---+------
 1 | x
 2 | y
(2 rows)

INSERT 0 2
=> UPDATE t SET c = c * 2, b = 'u' WHERE a < 3 RETURNING a, c;
 a | c 
---+---
 1 | 3
 2 | 5
(2 rows)

UPDATE 2
=> DELETE FROM t WHERE a = 1 RETURNING *;
 a | b | c 
---+---+---
 1 | u | 3
(1 row)

DELETE 1
```

```sql
UPDATE narrow SET i = i + 1 WHERE h < 3 RETURNING h, i
```

```
(do (update {i: (as 'I32 (+ i 1)) from: 'narrow where: (< h 3)})
(select {from: narrow _c0: h _c1: i where: (< h 3)}))
```

| Statement | Answer |
| --- | --- |
| `INSERT INTO dup VALUES (1, 2) RETURNING "Ab" + 1` | `0A000` RETURNING of what is not a column of the table is not supported |
| `UPDATE narrow SET h = 9 WHERE h = 1 RETURNING h` | `0A000` UPDATE ... RETURNING that sets a column of its WHERE is not supported |

## CREATE TABLE and DROP TABLE

```sql
CREATE TABLE t2 (a int, b text, c float8, d timestamp, e bool)
```

```
(if (in 't2 (key (env 0))) (raise "\"t2\" is already a name in rayforce, and
not of a table") (do (set t2 (table [a b c d e] (list (as 'I32 []) (as 'STR [])
(as 'F64 []) (as 'TIMESTAMP []) (as 'B8 [])))) 0))
```

A table is a list of columns and their types, and nothing else.

| Column type | Kept as |
| --- | --- |
| `smallint` | `I16` |
| `integer` | `I32` |
| `bigint` | `I64` |
| `real` | `F32` |
| `double precision` | `F64` |
| `text`, `varchar(n)`, `char(n)` | `STR`; the length is not kept |
| `boolean` | `B8` |
| `date`, `time`, `timestamp` | `DATE`, `TIME`, `TIMESTAMP` |
| `interval` | `TIMESPAN` |
| `uuid` | `GUID` |

Rules:

- The table is made in `public`, written or not. `CREATE TABLE foo.bar`
  is `3F000` schema "foo" does not exist; a table in `pg_catalog` or
  `information_schema` is `42501` permission denied for schema.
- The names of the table and of its columns are of ASCII letters, digits
  and `_`, and do not begin with a digit. Any other is `0A000` the name
  "my table" is not supported.
- A name a table already has is `42P07` relation "t2" already exists.
  With `IF NOT EXISTS` the statement then does nothing and answers
  `CREATE TABLE`.
- A name rayforce already holds for something that is no table is
  refused, so that the table does not take the name from it. The
  functions of Rayfall are such names: `count`, `type`, `sum` and the
  like. It is found out in rayforce, when the statement runs: `42710`
  "count" is already a name in rayforce, and not of a table.
- No constraint and no default: `PRIMARY KEY`, `NOT NULL`, `UNIQUE`,
  `REFERENCES`, `CHECK`, `DEFAULT`, identity and generated columns are
  each `0A000`.
- No `TEMP` or `UNLOGGED` table, no `INHERITS`, no partitions, no
  `WITH (...)` options.
- A type not in the table above is `0A000` the type of column "a" is not
  supported: `numeric`, `serial`, `timestamptz`, `json` and arrays among
  them.

`DROP TABLE` takes one table or several, with `IF EXISTS`:

```sql
DROP TABLE IF EXISTS trades, nope
```

```
(do (del Trades) 0)
```

A table that is not there is `42P01` table "nope" does not exist. A table
of the catalog is `42501` permission denied. Nothing but a table is
created or dropped: `CREATE VIEW`, `CREATE INDEX`, `ALTER TABLE` and
`TRUNCATE` are refused.

## SET, SHOW, RESET and DEALLOCATE

The service has settings to tell of and none to change.

`SHOW name` and `current_setting('name')` answer for these:

| Setting | Value |
| --- | --- |
| `server_version` | `17.0` |
| `server_version_num` | `170000` |
| `server_encoding`, `client_encoding` | `UTF8` |
| `DateStyle` | `ISO, MDY` |
| `integer_datetimes` | `on` |
| `standard_conforming_strings` | `on` |
| `search_path` | `"$user", public` |
| `max_identifier_length` | `63` |
| `max_index_keys` | `32` |
| `transaction_isolation`, `default_transaction_isolation` | `read committed` |
| `TimeZone` | `UTC` |

`SHOW TRANSACTION ISOLATION LEVEL` and `SHOW TIME ZONE` are read as the
settings they stand for. `SHOW ALL` is not answered. The same settings
are the rows of `pg_settings`.

`SET` and `RESET` are taken when they change nothing in what is answered,
and do nothing:

| Statement | Answer |
| --- | --- |
| `SET application_name = 'x'`, `SET extra_float_digits = 3`, `SET client_min_messages = warning` | `SET`: these have no say in an answer |
| `SET client_encoding = 'UTF8'`, `SET DateStyle = ISO, MDY`, `SET search_path = public` | `SET`: a setting given the value it has |
| `SET TRANSACTION ISOLATION LEVEL READ COMMITTED`, `SET SESSION CHARACTERISTICS AS TRANSACTION ISOLATION LEVEL READ UNCOMMITTED`, `SET transaction_isolation = 'read committed'` | `SET`: the level a client has |
| `SET TRANSACTION ISOLATION LEVEL SERIALIZABLE`, `SET default_transaction_isolation = 'repeatable read'` | `0A000` the isolation level SERIALIZABLE (REPEATABLE READ) is not supported |
| `RESET timezone`, `RESET ALL` | `RESET` |
| `SET TIME ZONE 'Europe/Kyiv'` | `0A000` timezone cannot be set to anything but UTC |
| `SET client_encoding = 'LATIN1'` | `0A000` client_encoding cannot be set to anything but UTF8 |
| `SET statement_timeout = 5` | `42704` unrecognized configuration parameter "statement_timeout" |
| `SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY` | `0A000` this SET form is not supported |

`DEALLOCATE name` forgets a prepared statement of the connection, and
`DEALLOCATE ALL` all of them. A name that is not there is `26000`.

## Transactions

`BEGIN` and `START TRANSACTION`, `COMMIT` and `END`, `ROLLBACK` and
`ABORT` are answered. rayforce has no transactions, so nothing is
translated: the service keeps where the client stands, and tells it with
each answer as PostgreSQL does.

```
=> BEGIN;
BEGIN
=> SELECT count(*) FROM trades;
 count 
-------
     4
(1 row)

=> COMMIT;
COMMIT
```

- **Reading** is as at `READ COMMITTED`, PostgreSQL's default: each
  statement sees what is there when it runs.
- **Writing** is done at once. What is written is there for every client
  before `COMMIT`, and `COMMIT` has nothing left to do.
- **`ROLLBACK`** after nothing was written is answered `ROLLBACK`. After a
  write it is an error, `0A000`: the transaction is ended, and what was
  written stays.
- **After an error** every statement is refused with `25P02` until
  `COMMIT` or `ROLLBACK`. That `COMMIT` is answered `ROLLBACK`; if
  something was written before the error, it is the same `0A000`.
- **`BEGIN READ ONLY`** refuses `INSERT`, `UPDATE`, `DELETE`, `CREATE
  TABLE` and `DROP TABLE` with `25006`.
- **Isolation.** `READ UNCOMMITTED` and `READ COMMITTED` are taken.
  `REPEATABLE READ` and `SERIALIZABLE` are refused with `0A000` wherever
  they are asked for: in `BEGIN` and `START TRANSACTION`, in `SET
  TRANSACTION`, `SET SESSION CHARACTERISTICS` and `SET
  transaction_isolation`, and in any one of several modes given together.
  There is no snapshot to keep.
- **Not there:** `SAVEPOINT`, `COMMIT AND CHAIN`, `PREPARE TRANSACTION`.

`DISCARD ALL`, which a connection pool sends to make a connection new,
forgets the prepared statements; `DISCARD PLANS`, `SEQUENCES` and `TEMP`
are taken and have nothing to do.

## Several statements at once

A query of several statements apart by `;` is parsed once, and each
statement is then translated and run in its turn, with its own answer.
The first that fails ends the query: those behind it are not run, and
those before it have taken effect, for nothing is undone.

```
=> SELECT 1; SELECT nope FROM trades; SELECT 2;
 ?column? 
----------
        1
(1 row)

ERROR:  column "nope" does not exist
```

A syntax error anywhere in the text fails the whole query before any of
it is run.

## Parameters and prepared statements

The extended protocol is served: Parse, Bind, Describe, Execute, Close,
Flush and Sync. A prepared statement holds one statement; more is `42601`
cannot insert multiple commands into a prepared statement.

A parameter is `$1`, `$2`, ... and may stand where a constant may: in an
expression, as a value of `INSERT` or `UPDATE`, as the pattern of `LIKE`
or `~`, as the count of `LIMIT` and `OFFSET`.

**The type of a parameter** is the one the client gives in Parse. When it
gives none, the type is told by where the parameter stands:

| Where | Type |
| --- | --- |
| `qty + $1`, `qty = $1`, `qty IN ($1, 5)`, `qty BETWEEN $1 AND $2` | that of the column |
| `INSERT INTO trades (sym, px) VALUES ($1, $2)`, `SET ts = $1` | that of the column written |
| `sym LIKE $1`, `sym !~ $1` | text |
| `LIMIT $1`, `OFFSET $1` | `bigint` |
| `$1::int4` | the type of the cast |
| nowhere that tells | text |

**The types of the result** are told from the text as well, when the
client has the statement described before it is run, as pgx does:

```sql
SELECT sym, qty + $1, px, day, ok, count(*) FROM trades WHERE sym = $2
  AND day > $3 AND sym LIKE $4 GROUP BY sym, qty, px, day, ok LIMIT $5
```

is described with the parameters `bigint`, `text`, `date`, `text`,
`bigint` and the columns `text`, `bigint`, `double precision`, `date`,
`boolean`, `bigint`. A column whose type the text does not tell, as the
`$1` of `SELECT $1 FROM trades`, is refused, not guessed: `42P18` could
not determine the data type of column.

**Values** come in text or in binary, each parameter in its own format.
In binary these types are read: `boolean`, `smallint`, `integer`,
`bigint`, `real`, `double precision`, `date`, `time`, `timestamp`, `uuid`
and text. Bytes that are no value of the type are `22P03`.

When a statement is bound, the values are written into its text as
constants, and the statement is translated then, against the tables as
they are at that moment. A statement prepared over a table that has since
been dropped fails when it is bound. A value is checked as a constant
would be:

```python
cur.execute("SELECT id FROM trades WHERE qty = %s", ("abc",))   # 22P02
cur.execute("SELECT id FROM trades WHERE px = %s", (float("nan"),))  # 0A000
```

**Results** come in text or in binary, each column in the format the
client asks for; see [Types](types.md#binary-format).

**Rows a few at a time.** Execute with a row limit sends that many rows
and suspends the portal; the next Execute goes on where it stopped. The
statement is run once, whole, at the first Execute. A portal lasts until
the next Sync, inside a transaction as outside one; a named statement
lasts until it is closed or deallocated.

`PREPARE` and `EXECUTE` written as SQL are refused; `DEALLOCATE` is taken.

## What is refused

Unless said otherwise the SQLSTATE is `0A000`, and the message names the
construct and ends in "is not supported".

**Transactions.** `SAVEPOINT`, `RELEASE` and `ROLLBACK TO`; `BEGIN` at
`REPEATABLE READ` or `SERIALIZABLE`; `COMMIT AND CHAIN`; `PREPARE
TRANSACTION`. A `ROLLBACK` after a write is an error as well: see
[Transactions](#transactions).

**Queries.**

- Window functions, and `FILTER` on an aggregate.
- A subquery that names a column of the query around it
  [otherwise than as equal to one of its own](#subqueries), or in a
  grouped query's columns, `UPDATE` or `DELETE`; a row `IN` a subquery; `ALL`, and
  `ANY` with an operator other than `=`, of a subquery; `WITH` inside
  one.
- `UNION` without `ALL`, `INTERSECT`, `EXCEPT`.
- `CROSS JOIN`, `NATURAL JOIN`, `JOIN ... USING`, a join with no equality
  between columns of its sides, an outer join with another condition
  between its sides, more than two items in `FROM`.
- `WITH RECURSIVE`, `LATERAL`, a function in `FROM`, column aliases in
  `FROM`.
- `DISTINCT ON`, `FOR UPDATE`, `LIMIT ALL`.
- `ORDER BY` an expression that is not in the select list; `ASC NULLS
  LAST` and `DESC NULLS FIRST`.
- A statement that reads both the catalog and a table of rayforce.
- Selecting a column of a type with no PostgreSQL type.

**Expressions.**

- Functions other than [those above](#functions).
- `IS DISTINCT FROM`, `IS UNKNOWN`, `^`, `~*`, `%` of a float, `||` of
  what is not text.
- `ANY` and `ALL` in any form but `= ANY (ARRAY[...])`.
- `LIKE` and `~` with a pattern that is neither a constant nor a
  parameter; a regular expression with brackets, classes or repetition.
- A cast to a type or a conversion not listed under [Casts](#casts).
- An interval of months or years, `INTERVAL '1' DAY` and `interval(3)`;
  `timestamp(p)` of fewer than six digits and `time(p)` of fewer than
  three, which would round; a bit-string constant, `NaN` and `Infinity`.
- `date_trunc` to, and `extract` of, a unit not listed under
  [Dates and times](#dates-and-times); `age`, `to_char`, `date_bin`,
  `make_date` and `AT TIME ZONE`.
- A time more precise than a millisecond.

**Changes.**

- `INSERT ... SELECT`, `ON CONFLICT`, an expression as a value of
  `INSERT`.
- `UPDATE ... FROM`, `DELETE ... USING`.
- `RETURNING` an expression; an `UPDATE ... RETURNING` that sets a column
  of its `WHERE`.
- A NULL for a `boolean` column.
- Any change to a table of the catalog: `42501`.

**Other statements.** `COPY`, `LISTEN`, `NOTIFY`, `EXPLAIN`, `VACUUM`,
`TRUNCATE`, `ALTER TABLE`, `CREATE VIEW`, `CREATE INDEX`, `DECLARE`,
`PREPARE`, `EXECUTE` and every other statement not on this page. The
message names the statement as the parser does: `CopyStmt is not
supported`.

**Size.** An expression nested more than 400 deep, or a statement with
more than 3000 tokens between two commas, is `54001`. A chain of 300
additions is taken; one of 1000 is not. The tokens are counted inside each
pair of brackets apart, so the commas of `f(a, b) + f(a, b) + ...` end no
run. Brackets go 200 deep, and a statement has at most 200 `UNION`s; more
is `54001` as well. A result has at most 1600 columns, and so has a table
(`54011`), as in PostgreSQL.

[Errors](errors.md) has every SQLSTATE in one table.
