# Differences from PostgreSQL

rayforce-pg is not a PostgreSQL. Where it can, it answers as PostgreSQL
does: `make diff` runs the statements of `test/diff/queries.sql` against
both and wants the same rows from each. Where it cannot, by the nature of
rayforce and not by mistake, the difference is kept on record:
`test/diff/divergent.sql` has a statement for each, and
`test/diff/divergent.out` what rayforce-pg answers to it. The test fails
when one of them comes to answer as PostgreSQL does, so the list is
current.

This page goes through them. Each example was run against PostgreSQL 17
and against rayforce-pg, and shows both answers. Most use this table:

```sql
CREATE TABLE n (k int, v int, s text);
INSERT INTO n VALUES (1, 10, 'a'), (2, NULL, NULL), (3, -5, 'b'), (4, NULL, '');
```

What is refused outright, a savepoint or a window function, is not a
different answer but none; [SQL](sql.md#what-is-refused) has those.

## NULL is a value like another

In rayforce a null is a value of its type: the least one. It is not
"unknown", and there is no three-valued logic. So a NULL equals itself,
is less than any other value, sorts first, and is counted.

It equals itself, and differs from what it is not:

```sql
SELECT k FROM n WHERE v = v ORDER BY k;
-- PostgreSQL:   1, 3
-- rayforce-pg:  1, 2, 3, 4

SELECT k FROM n WHERE v <> 10 ORDER BY k;
-- PostgreSQL:   3
-- rayforce-pg:  2, 3, 4

SELECT k FROM n WHERE v IN (10, NULL) ORDER BY k;
-- PostgreSQL:   1
-- rayforce-pg:  1, 2, 4
```

It is less than any other value:

```sql
SELECT k FROM n WHERE v < 0 ORDER BY k;
-- PostgreSQL:   3
-- rayforce-pg:  2, 3, 4

SELECT k FROM n WHERE NOT (v > 0) ORDER BY k;
-- PostgreSQL:   3
-- rayforce-pg:  2, 3, 4
```

It sorts first in ascending order and last in descending, where
PostgreSQL has it last and first:

```sql
SELECT k FROM n ORDER BY v, k;
-- PostgreSQL:   3, 1, 2, 4
-- rayforce-pg:  2, 4, 3, 1

SELECT k FROM n ORDER BY v DESC, k;
-- PostgreSQL:   2, 4, 1, 3
-- rayforce-pg:  1, 3, 2, 4
```

`NULLS FIRST` and `NULLS LAST` are taken where they ask for this order
and refused where they ask for the other.

It joins to itself:

```sql
SELECT a.k, b.k FROM n a JOIN n b ON a.v = b.v AND a.k < b.k;
-- PostgreSQL:   no rows
-- rayforce-pg:  2 | 4
```

It is counted by `count(x)`:

```sql
SELECT count(v), count(*) FROM n;
-- PostgreSQL:   2 | 4
-- rayforce-pg:  4 | 4
```

These meet in an outer join, where the side that has no row is NULL.
The usual count of what each row is joined to is then 1 and not 0, and a
comparison in `WHERE` keeps the rows it drops in PostgreSQL:

```sql
SELECT d.name, count(e.id) FROM dept d LEFT JOIN emp e ON e.dept_id = d.id
GROUP BY d.name;
-- PostgreSQL:   empty | 0
-- rayforce-pg:  empty | 1

SELECT d.name FROM dept d LEFT JOIN emp e ON e.dept_id = d.id
WHERE e.salary < 100;
-- PostgreSQL:   no row for a department without employees
-- rayforce-pg:  a row for each of them
```

`count(*)` over an inner join, and `WHERE e.id IS NOT NULL`, answer as
PostgreSQL does.

`IS NULL`, `IS NOT NULL` and `coalesce` find it as in PostgreSQL, and
`min`, `max` and `avg` pass over it as in PostgreSQL: `SELECT min(v),
max(v), avg(v) FROM n` is -5, 10 and 2.5 from both.

`NOT IN` of a subquery follows: a NULL the subquery gives is one more
value the row is not, where in PostgreSQL it leaves `NOT IN` unknown for
every row, and so true of none.

```sql
SELECT k FROM edge WHERE k NOT IN (SELECT i2 FROM edge) AND k < 4;
-- PostgreSQL:   no rows: i2 is NULL in some row
-- rayforce-pg:  2, 3
```

`IN` and `EXISTS` answer as PostgreSQL's do: a NULL is in nothing.

A subquery that [names the row around it](sql.md#subqueries) and is asked
for its value is computed for every key before the query: two rows for
one key are refused with `21000` though the query has no row of that key,
where PostgreSQL would then not have looked.

```sql
SELECT id, (SELECT u.id FROM trades u WHERE u.sym = t.sym) FROM trades t WHERE sym = 'IBM';
-- PostgreSQL:   the one IBM row
-- rayforce-pg:  21000, another sym has two rows
```

## sum() of nothing is 0

`sum()` of no rows, or of NULLs alone, is 0 where PostgreSQL gives NULL.

```sql
SELECT sum(v) FROM n WHERE k > 9;
-- PostgreSQL:   NULL
-- rayforce-pg:  0

SELECT sum(v) FROM n WHERE v IS NULL;
-- PostgreSQL:   NULL
-- rayforce-pg:  0
```

## An empty string is NULL

rayforce has one value for the empty string and for the null of text.

```sql
SELECT '' IS NULL, octet_length('');
-- PostgreSQL:   f | 0
-- rayforce-pg:  t | NULL

SELECT k, s IS NULL FROM n ORDER BY k;
-- PostgreSQL:   1 f, 2 t, 3 f, 4 f
-- rayforce-pg:  1 f, 2 t, 3 f, 4 t
```

Both rows are found by `s = ''` and by `s IS NULL` alike, and `count(s)`
counts them. Joined to other text, a NULL adds nothing where in
PostgreSQL it makes the whole NULL:

```sql
SELECT s || 'x' FROM n ORDER BY k;
-- PostgreSQL:   ax, NULL, bx, x
-- rayforce-pg:  ax, x, bx, x
```

## bool has no NULL

A `boolean` column of rayforce holds true or false. An `INSERT` that
gives it a NULL, or leaves the column out, is refused, and so is an
`UPDATE` to NULL.

```sql
CREATE TABLE f (k int, b bool, u uuid);
INSERT INTO f (k) VALUES (1);
-- PostgreSQL:   INSERT 0 1
-- rayforce-pg:  ERROR 0A000: column "b" cannot hold a NULL
```

A `boolean` read from the side of an outer join that has no row is
therefore `false`, and not NULL:

```sql
SELECT d.name, e.active FROM dept d LEFT JOIN emp e ON e.dept_id = d.id;
-- PostgreSQL:   empty | NULL
-- rayforce-pg:  empty | f
```

`WHERE NOT e.active` then finds the row, and `WHERE e.active IS NULL`
does not.

## The uuid of all zeros is a uuid's NULL

A NULL given to a `uuid` column is stored as the uuid of all zeros and
read back as NULL. So that uuid cannot be told from NULL, and is refused
as a constant, however it is written.

```sql
INSERT INTO f VALUES (3, true, '00000000-0000-0000-0000-000000000000');
-- PostgreSQL:   INSERT 0 1
-- rayforce-pg:  ERROR 22003: value "00000000-0000-0000-0000-000000000000"
--               is out of range for type uuid
```

## Integers do not overflow into an error

The sum, the difference and the product of `smallint` and `integer`
values are a `bigint`, and so do not overflow; a `bigint` runs into its
null.

```sql
CREATE TABLE w (h smallint, i int, l bigint);
INSERT INTO w VALUES (32767, 2147483647, 9223372036854775807);
SELECT h + h, i + 1, l + 1 FROM w;
-- PostgreSQL:   ERROR 22003: smallint out of range
-- rayforce-pg:  65534 | 2147483648 | NULL

SELECT 2147483647 + 1;
-- PostgreSQL:   ERROR 22003: integer out of range
-- rayforce-pg:  2147483648

SELECT 9223372036854775807 + 1;
-- PostgreSQL:   ERROR 22003: bigint out of range
-- rayforce-pg:  NULL
```

A value that does not fit the type it is cast to, or the column it is
stored in, is refused as PostgreSQL refuses it:

```sql
SELECT (h + h)::smallint FROM w;
-- both:  ERROR 22003: smallint out of range
```

## The least integer is refused

The least value of each integer type is that type's null in rayforce.
Written as a constant it would be stored as a NULL unasked, so it is
refused.

```sql
INSERT INTO w (h) VALUES (-32768);
-- PostgreSQL:   INSERT 0 1
-- rayforce-pg:  ERROR 22003: value "-32768" is out of range for type smallint
```

The same holds for -2147483648 in an `integer` column and for
-9223372036854775808 in a `bigint` one.

## Division by zero is NULL

```sql
SELECT 1 / 0;
-- PostgreSQL:   ERROR 22012: division by zero
-- rayforce-pg:  NULL
```

So are `1.5 / 0` and `5 % 0`.

## There is no numeric

A number with a decimal point is `double precision`. It has the digits
and the errors of binary floating point, and `avg()` of integers is a
`double precision` too.

```sql
SELECT 0.1 + 0.2, 1.10, 10 / 4.0;
-- PostgreSQL:   0.3 | 1.10 | 2.5000000000000000
-- rayforce-pg:  0.30000000000000004 | 1.1 | 2.5

SELECT avg(k) FROM n;
-- PostgreSQL:   2.5000000000000000
-- rayforce-pg:  2.5
```

Integer arithmetic is the same in both: `10 / 4` is 2 and `10 % 4` is 2.

## One half rounds to the even neighbour

Because a number with a fraction is `double precision`, it is made whole
as PostgreSQL makes a `double precision` whole: one half goes to the even
neighbour. PostgreSQL reads the same constants as `numeric`, and rounds
one half away from zero.

```sql
SELECT 2.5::int, 3.5::int, (-2.5)::int;
-- PostgreSQL:   3 | 4 | -3
-- rayforce-pg:  2 | 4 | -2

SELECT round(2.5), round(3.5);
-- PostgreSQL:   3 | 4
-- rayforce-pg:  2 | 4
```

A fraction given to a column of whole numbers is rounded the same way:

```sql
CREATE TABLE r (a int);
INSERT INTO r VALUES (2.5), (3.5), (-2.5);
SELECT a FROM r;
-- PostgreSQL:   3, 4, -3
-- rayforce-pg:  2, 4, -2
```

## Times, timestamps and dates have narrower ranges

A `time` is kept to the millisecond. One written more precisely is
refused, not rounded:

```sql
SELECT '09:30:00.0001'::time;
-- PostgreSQL:   09:30:00.0001
-- rayforce-pg:  ERROR 0A000: a time more precise than a millisecond
--               is not supported
```

A `timestamp` reaches some 292 years either side of the year 2000, where
PostgreSQL's reaches from 4713 BC to the year 294276:

```sql
SELECT '1600-01-01 00:00:00'::timestamp;
-- PostgreSQL:   1600-01-01 00:00:00
-- rayforce-pg:  ERROR 22008: timestamp out of range: "1600-01-01 00:00:00"
```

A `date` before the year 1 is refused:

```sql
SELECT '0044-03-15 BC'::date;
-- PostgreSQL:   0044-03-15 BC
-- rayforce-pg:  ERROR 22007: invalid input syntax for type date:
--               "0044-03-15 BC"
```

A date whose month has no such day is refused by both, with another
SQLSTATE:

```sql
SELECT '2024-02-31'::date;
-- PostgreSQL:   ERROR 22008: date/time field value out of range: "2024-02-31"
-- rayforce-pg:  ERROR 22007: invalid input syntax for type date: "2024-02-31"
```

What is computed is not held to the range as a constant is. A timestamp
moved past it, or an interval grown past some 292 years, comes round to
the other end with no error; and a `date` outside the range of a
timestamp, which a date may be, is no timestamp: cast to one, moved by an
interval or given to `date_trunc` or `extract(epoch ...)`, it answers
wrongly.

```sql
SELECT timestamp '2026-07-11 00:00:00' + interval '100000 days';
-- PostgreSQL:   2300-04-26 00:00:00
-- rayforce-pg:  1715-10-06 00:25:26.290448

SELECT date '2500-06-15'::timestamp;
-- PostgreSQL:   2500-06-15 00:00:00
-- rayforce-pg:  2292-04-10 23:47:16.854775
```

[Types](types.md#ranges) has the range of each type.

## There is no time zone, and an interval is a length of time

`now()` and its kin are rayforce's clock in UTC, a `timestamp` where
PostgreSQL has a `timestamp with time zone` in the session's zone;
`date_trunc` of a `date` and `to_timestamp` give a `timestamp` likewise.

```sql
SELECT to_timestamp(86400);
-- PostgreSQL:   1970-01-02 00:00:00+00
-- rayforce-pg:  1970-01-02 00:00:00
```

An interval is so many nanoseconds. It keeps no days apart from its
hours, and none of months or years can be written, for a month is of no
one length:

```sql
SELECT interval '1 day 02:00:00';
-- PostgreSQL:   1 day 02:00:00
-- rayforce-pg:  26:00:00

SELECT ts + interval '1 month' FROM trades;
-- rayforce-pg:  ERROR 0A000: an interval of months or years is not supported
```

`extract` gives `double precision`, as `date_part` does, where PostgreSQL
gives `numeric`: the number is the same, and written without the zeros
that end it.

```sql
SELECT extract(second FROM timestamp '2026-07-11 00:00:00');
-- PostgreSQL:   0.000000
-- rayforce-pg:  0
```

## NaN and Infinity are refused

```sql
SELECT 'Infinity'::float8;
-- PostgreSQL:   Infinity
-- rayforce-pg:  ERROR 0A000: NaN or Infinity is not supported
```

A constant too great for `double precision` is refused where it is
written, for there is no `numeric` to hold it:

```sql
SELECT 1e400;
-- PostgreSQL:   1 followed by 400 zeros
-- rayforce-pg:  ERROR 22003: "1e400" is out of range for type double precision
```

## upper() and lower() change the letters of ASCII alone

With the row of `test/diff/data.sql` whose `s` is `юникод ✓ 日本`, and a
PostgreSQL in a UTF-8 locale:

```sql
SELECT upper(s), lower('ЮНИКОД Abc') FROM edge WHERE k = 8;
-- PostgreSQL:   ЮНИКОД ✓ 日本 | юникод abc
-- rayforce-pg:  юникод ✓ 日本 | ЮНИКОД abc
```

## Text is counted and compared in bytes

`substr` counts bytes and not characters, the `_` of `LIKE` stands for
one byte, and `ILIKE` folds the letters of ASCII alone. Of text in
ASCII the answers are PostgreSQL's; of other text they are not, and a
`substr` may cut a character in two, which a client then refuses to read
as UTF-8.

```sql
SELECT substr('日本語', 1, 2);
-- PostgreSQL:   日本
-- rayforce-pg:  two bytes of the three of 日

SELECT 'ünï' LIKE '_nï';
-- PostgreSQL:   t
-- rayforce-pg:  f
```

Text is ordered and compared by its bytes, as PostgreSQL does under the
collation `C`: every capital letter of ASCII is before every small one.

## Names keep their case

PostgreSQL folds a name written without quotes to lower case, and then
wants an exact match. rayforce-pg lets such a name match a table or a
column of any case when exactly one does, for the tables of rayforce are
often named with capitals.

```sql
CREATE TABLE "Mixed" ("Id" int);
SELECT id FROM mixed;
-- PostgreSQL:   ERROR 42P01: relation "mixed" does not exist
-- rayforce-pg:  no rows, in a column named Id
```

The column of a result is named as the table has it, `Id` here, where
PostgreSQL names it as the query wrote it. An alias is the name to count
on.

## A transaction cannot be undone

rayforce has no transactions: every statement takes effect when it is
run, and nothing undoes it. `BEGIN`, `COMMIT` and `ROLLBACK` are answered
all the same, so that a client which opens a transaction by itself works.
The service keeps what PostgreSQL would tell the client of its
transaction: whether it is in one, and whether that one has failed.

Reading is as in PostgreSQL at its default level, `READ COMMITTED`: each
statement sees what is there when it runs. Writing is where it differs.
What a transaction writes is there at once, for every client, before
`COMMIT`; and a `ROLLBACK` after a write cannot do what it says, so it is
an error. The transaction is ended, and what was written stays.

```sql
BEGIN;
INSERT INTO n VALUES (5, 50, 'e');
ROLLBACK;
-- PostgreSQL:   ROLLBACK
-- rayforce-pg:  ERROR 0A000: the transaction is ended, but what it changed
--               is not undone: a statement takes effect when it is run
SELECT count(*) FROM n WHERE k = 5;
-- PostgreSQL:   0
-- rayforce-pg:  1
```

A `ROLLBACK` with nothing written before it is answered `ROLLBACK`. So
is the end of a transaction that failed before it wrote: after an error
every statement is refused with `25P02` until `COMMIT` or `ROLLBACK`, as
in PostgreSQL, and that `COMMIT` is answered `ROLLBACK`.

A write that fails is taken to have written nothing. A statement is as
whole as rayforce makes it, inside a transaction as outside one.

`BEGIN READ ONLY` refuses a write with `25006`, as PostgreSQL does. An
isolation level above `READ COMMITTED` is refused in `BEGIN` and in
`SET` (`0A000`), where PostgreSQL takes it: there is no snapshot to
keep. There are no savepoints, and a
second `BEGIN` or a `COMMIT` outside a transaction is answered without
PostgreSQL's warning.

Of several statements sent at once, outside a transaction, those before
a failing one stay done.

## Other things that are not PostgreSQL's

- The service reports the server version `17.0`, and `version()` is
  `PostgreSQL 17.0 (rayforce-pg)`.
- The current database is always `rayforce` and the current user always
  `rayforce`, whatever the connection asked for.
- The time zone is UTC and cannot be set to another; there is no type
  with a time zone.
- The message of an error that rayforce itself raised begins with
  rayforce's code for it, as in `domain: ...` or `parse: ...`; see
  [Errors](errors.md).
