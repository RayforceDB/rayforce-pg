# Types

A column of rayforce is a vector of one type. Each type that has a
PostgreSQL type near it is shown as that type; the rest are not shown at
all. The mapping is in `lib/rpg_types.c`, and `test/types_test.c` holds it
to the values below.

## From rayforce to PostgreSQL

What a client is told a column is, and reads its values as:

| rayforce | PostgreSQL | OID | Size |
| --- | --- | --- | --- |
| `B8` | `boolean` | 16 | 1 |
| `U8`, `I16` | `smallint` | 21 | 2 |
| `I32` | `integer` | 23 | 4 |
| `I64` | `bigint` | 20 | 8 |
| `F32` | `real` | 700 | 4 |
| `F64` | `double precision` | 701 | 8 |
| `STR`, `SYM` | `text` | 25 | varying |
| `DATE` | `date` | 1082 | 4 |
| `TIME` | `time without time zone` | 1083 | 8 |
| `TIMESTAMP` | `timestamp without time zone` | 1114 | 8 |
| `TIMESPAN` | `interval` | 1186 | 16 |
| `GUID` | `uuid` | 2950 | 16 |

A `SYM` column, rayforce's interned text, and a `STR` column are both
`text`: a client cannot tell them apart.

## From PostgreSQL to rayforce

What a column made by `CREATE TABLE` is kept as, and what a cast or a
parameter of the type is read as:

| PostgreSQL | rayforce |
| --- | --- |
| `boolean` | `B8` |
| `smallint` | `I16` |
| `integer` | `I32` |
| `bigint` | `I64` |
| `real` | `F32` |
| `double precision` | `F64` |
| `text`, `varchar`, `char` | `STR` |
| `date` | `DATE` |
| `time` | `TIME` |
| `timestamp` | `TIMESTAMP` |
| `interval` | `TIMESPAN` |
| `uuid` | `GUID` |

`varchar(n)` and `char(n)` are taken and their length is not kept: the
column is `text`, and holds text of any length. No table made through the
service has a `SYM` or a `U8` column; those come from tables made in
rayforce.

## What has no pair

**Types of rayforce.** A column of any other type, a list of mixed values
for one, is shown in the catalog with the type `unknown`. To select it is
an error, and so is an `INSERT` into its table; the other columns of the
table can be read. With the table `Odd` of `test/e2e.rfl`, whose column
`b` is a list:

```
=> \d odd
                Table "public.Odd"
 Column |  Type   | Collation | Nullable | Default 
--------+---------+-----------+----------+---------
 a      | bigint  |           |          | 
 b      | unknown |           |          | 

=> SELECT * FROM odd;
ERROR:  column "b" has a type with no PostgreSQL type
=> SELECT a FROM odd;
 a 
---
 1
 2
(2 rows)

=> INSERT INTO odd (a) VALUES (1);
ERROR:  INSERT into a table whose column "b" has a type with no PostgreSQL type is not supported
```

**Types of PostgreSQL.** There is no `numeric`: a number with a decimal
point is `double precision`. There is no type with a time zone, no
`bytea`, `json`, array, enum or `serial`. Each is refused with `0A000`
where it is named, as the type of a column or of a cast.

## NULL

A null of rayforce is a NULL. What follows from how rayforce keeps its
nulls is told in [Differences](differences.md); in short:

- The empty string is the null of `STR` and `SYM`: `''` is NULL.
- `B8` has no null: a `boolean` column cannot hold a NULL.
- The uuid of all zeros is the null of `GUID`.
- The least value of each integer type is its null.

## Text format

How a value is written when the client asks for text, which is what
`psql` shows:

| Type | Written as | Examples |
| --- | --- | --- |
| `boolean` | `t` or `f` | `t` |
| `smallint`, `integer`, `bigint` | decimal digits | `-7`, `9223372036854775807` |
| `real`, `double precision` | the shortest text that reads back as the same value | `1.5`, `0.1`, `4`, `1e+300`, `5e-324` |
| `text` | its bytes, as they are | |
| `date` | `YYYY-MM-DD`; a year before 1 with ` BC` | `2026-07-10` |
| `time` | `HH:MM:SS`, with a fraction when there is one | `09:30:00.123`, `23:59:59.5`, `00:00:00` |
| `timestamp` | date, a space, time to the microsecond | `2026-07-10 09:30:00.123456` |
| `interval` | `HH:MM:SS` with a fraction, hours as many as there are, `-` before a negative one | `00:00:01`, `-00:00:01.5`, `100:00:00` |
| `uuid` | lower-case hexadecimal with hyphens | `e49a3eb4-5a61-488a-a195-b430d0cce14c` |

rayforce keeps a `TIMESTAMP` and a `TIMESPAN` to the nanosecond.
PostgreSQL has microseconds, so the last three digits are cut off when a
value is sent: `2026.07.10D09:30:00.123456789` is read as
`2026-07-10 09:30:00.123456`. An interval has hours, minutes and seconds
alone; days and months are never used.

## Binary format

A driver may ask for results in binary, column by column, and send
parameters in binary. The forms are PostgreSQL's:

| Type | Bytes | Meaning |
| --- | --- | --- |
| `boolean` | 1 | 0 or 1 |
| `smallint`, `integer`, `bigint` | 2, 4, 8 | big-endian, two's complement |
| `real`, `double precision` | 4, 8 | IEEE 754, big-endian |
| `text` | as many as it has | its bytes |
| `date` | 4 | days from 2000-01-01 |
| `time` | 8 | microseconds from midnight |
| `timestamp` | 8 | microseconds from 2000-01-01 00:00:00 |
| `interval` | 16 | microseconds, then days and months, both 0 |
| `uuid` | 16 | its bytes |

As a parameter each of these is read in binary but `interval`. Bytes of
the wrong length, a `time` past the end of the day, or text with a zero
byte in it are refused with SQLSTATE `22P03`.

### A column sent as another type

When a statement is described before it is run, the client is told the
types of its columns from the text of the statement, and the rows must
then come as those types. The result rayforce gives may be of a near type:
the sum of an `integer` column was told as `bigint`, and comes from
rayforce as `I32`. So a column is sent as the type that was told when it
can be:

- an integer as any integer type that holds the value, or as a float;
- a float as either float type;
- anything as `text`.

A value that does not fit, 70000 told as `smallint`, is an error:
`XX000` column is not of the type described.

## Ranges

What a constant or a parameter may be. One outside its range is refused,
where rayforce by itself would cut it to fit or take it for a null.

| Type | From | To | Outside |
| --- | --- | --- | --- |
| `smallint` | -32767 | 32767 | `22003` |
| `integer` | -2147483647 | 2147483647 | `22003` |
| `bigint` | -9223372036854775807 | 9223372036854775807 | `22003` |
| `real` | -3.4028235e38 | 3.4028235e38 | `22003` |
| `double precision` | -1.7976931348623157e308 | 1.7976931348623157e308 | `22003` |
| `date` | `0001-01-01` | `9999-12-31` | `22007` |
| `time` | `00:00:00` | `23:59:59.999` | `22007` |
| `timestamp` | `1707-09-23` | `2292-04-10` | `42601`, from rayforce |
| `uuid` | any but `00000000-0000-0000-0000-000000000000` | | `22003` |

Notes:

- The least value of each integer type, -32768 for `smallint`, is that
  type's null in rayforce, and is refused as a constant so that it does
  not become one unasked.
- `NaN`, `Infinity` and `-Infinity` are refused with `0A000`. A number
  too great for `double precision`, as `1e400`, is `22003` wherever it is
  written.
- A `date` must be a day its month has: `'2024-02-31'` and `'2023-02-29'`
  are `22007`. A date written with `BC` is refused.
- A `time` is kept to the millisecond. One written more precisely, as
  `'09:30:00.0001'`, is refused with `0A000`, not rounded.
- A `timestamp` is kept as nanoseconds from 2000-01-01, which reach some
  292 years either way. `'1707-09-23 00:00:00'` and `'2292-04-10
  00:00:00'` are taken; a day before the one and a day after the other
  are not. It is rayforce that refuses them, when it reads the
  translated statement, so the error is its own, and its SQLSTATE that of
  a syntax error: `42601` parse: parse: timestamp year out of
  representable range at byte 72.
- A timestamp may be written with `T` or a space between its date and its
  time, and with a time zone behind it, which is set aside.
