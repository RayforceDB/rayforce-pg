# Catalog

A PostgreSQL client learns what tables there are by reading the system
catalog: `psql` for `\d`, a driver for its metadata, a tool for its tree
of tables. rayforce has no such catalog, so the service keeps one: tables
of `pg_catalog` and `information_schema`, filled from the tables of the
rayforce server each time a statement reads them. They are always
current: a table made a moment ago by another client is there.

The catalog is in `lib/rpg_catalog.c`, and `test/catalog_test.c` holds it
to what clients ask.

## How it is read

- A table of the catalog is written with its schema or without:
  `pg_catalog.pg_class` or `pg_class`, `information_schema.tables`. The
  tables of `information_schema` need their schema.
- A statement reads the catalog or the tables of rayforce, not both:
  `0A000` a statement that reads both the catalog and a table is not
  supported.
- The catalog is read with the same SQL as any table, and the same
  limits; see [SQL](sql.md).
- The catalog cannot be changed: an `INSERT`, `UPDATE` or `DELETE` on
  one of its tables, or a `DROP TABLE` of one, is `42501` permission
  denied.
- A catalog table that is not listed below does not exist: `SELECT * FROM
  pg_stat_activity` is `42P01`.
- The tables of the catalog do not list themselves: `pg_class` has the
  tables of rayforce and no row for `pg_class`.

The examples are over the two tables of `test/e2e.rfl`, `Trades` and
`Odd`.

## Tables with rows

| Table | Rows | Columns |
| --- | --- | --- |
| `pg_namespace` | `pg_catalog`, `public`, `information_schema` | `oid`, `nspname`, `nspowner` |
| `pg_class` | one for each table of rayforce | `oid`, `relname`, `relnamespace`, `reltype`, `reloftype`, `relowner`, `relam`, `reltablespace`, `reltoastrelid`, `relhasindex`, `relpersistence`, `relkind`, `relnatts`, `relchecks`, `relhasrules`, `relhastriggers`, `relrowsecurity`, `relforcerowsecurity`, `relispartition`, `relreplident`, `relpartbound`, `reloptions` |
| `pg_attribute` | one for each column of each table | `attrelid`, `attname`, `atttypid`, `attlen`, `attnum`, `atttypmod`, `attnotnull`, `atthasdef`, `attidentity`, `attgenerated`, `attisdropped`, `attcollation`, `attstorage`, `attcompression`, `attstattarget` |
| `pg_type` | the twelve types and `unknown` | `oid`, `typname`, `typnamespace`, `typowner`, `typlen`, `typtype`, `typrelid`, `typelem`, `typbasetype`, `typtypmod`, `typnotnull`, `typcollation`, `typinput`, `typcategory` |
| `pg_am` | `heap` | `oid`, `amname` |
| `pg_database` | `rayforce` | `oid`, `datname`, `datdba`, `encoding`, `datlocprovider`, `datistemplate`, `datallowconn`, `datcollate`, `datctype`, `datlocale`, `daticulocale`, `daticurules`, `datacl` |
| `pg_roles` | `rayforce` | `oid`, `rolname`, `rolsuper`, `rolcanlogin`, `rolinherit`, `rolcreaterole`, `rolcreatedb`, `rolconnlimit`, `rolvaliduntil`, `rolreplication`, `rolbypassrls` |
| `pg_tables` | one for each table | `schemaname`, `tablename`, `tableowner` |
| `pg_settings` | the settings `SHOW` knows | `name`, `setting` |
| `information_schema.tables` | one for each table | `table_catalog`, `table_schema`, `table_name`, `table_type` |
| `information_schema.columns` | one for each column | `table_catalog`, `table_schema`, `table_name`, `column_name`, `ordinal_position`, `is_nullable`, `data_type`, `udt_name`, `udt_schema`, `column_default`, `is_identity`, `is_generated` |
| `information_schema.schemata` | the three schemas | `catalog_name`, `schema_name`, `schema_owner` |

Each table has these columns and no others: a query that names another
column of the real catalog is `42703`.

What the rows say:

- Every table is in `public`, of kind `r`, permanent, owned by the role
  `rayforce`, with the access method `heap`, and has no index, rule,
  trigger, row security or partition.
- Every column is nullable (`attnotnull` false, `is_nullable` `YES`), has
  no default, and is neither an identity nor generated. This is so of a
  `boolean` column too, though it cannot hold a NULL.
- A column of a type with no PostgreSQL type has the type `unknown`.
- There is one database, `rayforce`, of encoding UTF8 (`6`) and collation
  `C`; one role, `rayforce`, a superuser that can log in.

The oids are fixed:

| What | oid |
| --- | --- |
| `pg_catalog`, `public`, `information_schema` | 11, 2200, 13000 |
| the role `rayforce` | 10 |
| the database `rayforce` | 16000 |
| the access method `heap` | 2 |
| the tables of rayforce | 16384, 16385, ... in the order rayforce lists them |
| the types | PostgreSQL's own: 16 `bool`, 20 `int8`, 21 `int2`, 23 `int4`, 25 `text`, 700 `float4`, 701 `float8`, 705 `unknown`, 1082 `date`, 1083 `time`, 1114 `timestamp`, 1186 `interval`, 2950 `uuid` |

The oid of a table is its place in the list, not a name for it that
lasts: when a table is dropped, those behind it move up.

```
=> SELECT oid, relname, relkind, relnatts FROM pg_class ORDER BY oid;
  oid  | relname | relkind | relnatts 
-------+---------+---------+----------
 16384 | Trades  | r       |        8
 16385 | Odd     | r       |        2
(2 rows)

=> SELECT table_name, column_name, ordinal_position, is_nullable, data_type, udt_name
   FROM information_schema.columns WHERE table_name = 'Trades' ORDER BY ordinal_position;
 table_name | column_name | ordinal_position | is_nullable |          data_type          | udt_name  
------------+-------------+------------------+-------------+-----------------------------+-----------
 Trades     | Sym         |                1 | YES         | text                        | text
 Trades     | Qty         |                2 | YES         | bigint                      | int8
 Trades     | Px          |                3 | YES         | double precision            | float8
 Trades     | Day         |                4 | YES         | date                        | date
 Trades     | Ts          |                5 | YES         | timestamp without time zone | timestamp
 Trades     | Ok          |                6 | YES         | boolean                     | bool
 Trades     | Note        |                7 | YES         | text                        | text
 Trades     | Id          |                8 | YES         | integer                     | int4
(8 rows)
```

In the catalog a name is text like any other, and is compared exactly:
`WHERE table_name = 'Trades'` finds the table and `= 'trades'` does not.
A regular expression in lower case, which is how `psql` sends a name
typed without quotes, matches whatever the case: `relname ~ '^(trades)$'`
finds `Trades`.

## Tables that are always empty

For what rayforce has none of: constraints, indexes, views, comments and
the like. Each is there so that a client's question about them is
answered with no rows and not with an error.

| Schema | Tables |
| --- | --- |
| `pg_catalog` | `pg_attrdef`, `pg_collation`, `pg_constraint`, `pg_default_acl`, `pg_depend`, `pg_description`, `pg_enum`, `pg_extension`, `pg_index`, `pg_inherits`, `pg_matviews`, `pg_policy`, `pg_proc`, `pg_publication`, `pg_publication_namespace`, `pg_publication_rel`, `pg_shdescription`, `pg_stat_user_tables`, `pg_statistic_ext`, `pg_tablespace`, `pg_trigger`, `pg_views` |
| `information_schema` | `key_column_usage`, `table_constraints` |

Because no row is ever in such a table, a query that needs one of its
rows has none either, whatever else it says: it may name columns that
are not listed and functions that are not there, and is answered with no
rows. This is how the questions `psql` asks about the policies,
statistics and publications of a table are answered.

What is otherwise refused and taken with such a table:

- A subquery in an expression, when it is over a table that is always
  empty: it is NULL, and `EXISTS` of it false.

  ```sql
  SELECT relname FROM pg_class WHERE EXISTS (SELECT 1 FROM pg_index i WHERE
  i.indrelid = pg_class.oid) OR relname = 'notes'
  ```

- A `UNION` one side of which is always empty: it is the other side,
  each row once.
- An outer join onto one: every row of the other side, with NULLs.

  ```sql
  SELECT c.relname, d.adnum FROM pg_class c LEFT JOIN pg_attrdef d ON
  d.adrelid = c.oid WHERE c.relname = 'notes'
  ```

## Session functions

Each is a constant: there is one database, one schema to make tables in,
one role, and nothing is withheld from a client that has connected.

| Function | Answer |
| --- | --- |
| `version()` | `PostgreSQL 17.0 (rayforce-pg)` |
| `current_database()`, `current_catalog` | `rayforce` |
| `current_schema()`, `current_schema` | `public` |
| `current_user`, `session_user`, `user`, `current_role` | `rayforce`, whoever logged in |
| `pg_get_userbyid(oid)` | `rayforce` |
| `pg_encoding_to_char(n)` | `UTF8` |
| `pg_table_is_visible(oid)` | true |
| `has_table_privilege()`, `has_schema_privilege()`, `has_database_privilege()`, `has_any_column_privilege()`, of two or three arguments | true |
| `obj_description()`, `col_description()`, `shobj_description()` | NULL: nothing has a comment |
| `pg_get_expr()`, `pg_get_partkeydef()` | NULL: no expression is kept, nothing is partitioned |
| `pg_relation_size()`, `pg_total_relation_size()`, `pg_database_size()`, `pg_size_pretty()` | NULL: no size is known |
| `current_setting('name')` | the setting, as `SHOW` gives it |
| `format_type(oid, typmod)` | the name of the type: `format_type(20, -1)` is `bigint` |
| `(current_schemas(true))[n]` | `pg_catalog`, then `public`; with `false`, `public` alone |

```
=> SELECT current_user, session_user, user, current_role;
 current_user | session_user |   user   | current_role 
--------------+--------------+----------+--------------
 rayforce     | rayforce     | rayforce | rayforce
(1 row)
```

The name a client logged in with is the name rayforce checked its
password for. It is not a role of the catalog, and no function tells it.

Some forms clients write are read for what they mean here:

- `oid::regtype` is the name of the type, as `format_type` gives it.
- `'pg_class'::regclass` and `c.oid::regclass`, as clients write them
  in joins on the tables that are always empty.
- `'pg_catalog.array_in'::regproc` is the name of the function, to be
  compared with `pg_type.typinput`.
- `row_number() OVER (PARTITION BY a.attrelid ORDER BY a.attnum)`, by
  which pgjdbc numbers the columns of each table, is `attnum` itself. No
  other window function is taken.
- `array_length()` and `array_to_string()` of `reloptions` or `datacl`,
  columns that are always NULL, are NULL.

`current_schemas()` is answered only with a subscript. `pg_backend_pid()`,
`txid_current()` and the functions that tell of time are not answered.

## psql

`psql` turns each backslash command into queries over the catalog, and
the queries differ from version to version. What versions 15 to 19 each
send is kept in `test/psql/`, a file to a version and a statement to a
line, as `psql -E` shows them; `make e2e` replays every file and expects
each statement to be answered without an error, whichever `psql` is
installed.

| Command | psql 15 | 16 | 17 | 18 | 19 |
| --- | --- | --- | --- | --- | --- |
| `\d`, `\dt`, `\dt *.*` | yes | yes | yes | yes | yes |
| `\d table` | yes | yes | yes | yes | yes |
| `\dn` | yes | yes | yes | yes | yes |
| `\l` | yes | yes | yes | yes | yes |
| `\df` | yes, empty | yes, empty | yes, empty | yes, empty | yes, empty |
| `\d+`, `\dt+`, `\d+ table` | yes | yes | yes | yes | yes |
| `\du` | no | yes | yes | yes | yes |

`\du` of psql 15 asks with a subquery in an expression and is refused.

```
=> \dt
           List of tables
 Schema |  Name  | Type  |  Owner   
--------+--------+-------+----------
 public | Odd    | table | rayforce
 public | Trades | table | rayforce
(2 rows)

=> \d trades
                         Table "public.Trades"
 Column |            Type             | Collation | Nullable | Default 
--------+-----------------------------+-----------+----------+---------
 Sym    | text                        |           |          | 
 Qty    | bigint                      |           |          | 
 Px     | double precision            |           |          | 
 Day    | date                        |           |          | 
 Ts     | timestamp without time zone |           |          | 
 Ok     | boolean                     |           |          | 
 Note   | text                        |           |          | 
 Id     | integer                     |           |          | 

=> \du
                       List of roles
 Role name |                  Attributes                   
-----------+-----------------------------------------------
 rayforce  | Superuser, Create role, Create DB, Bypass RLS
```

`\dt+` has no size to show, and `\d+ table` no description.

Other commands are not in the tests. Tried by hand with each of the five
versions: `\dv`, `\di`, `\ds`, `\dm`, `\dE`, `\dx` and `\db` answer that
there is nothing; `\dn+` and `\l+` answer; `\dT` and `\dp` are refused.
`\d pg_class` finds no relation, for the catalog does not list itself.

## pgjdbc

`test/drivers/JdbcTest.java` calls these of `DatabaseMetaData`:

| Call | Answer |
| --- | --- |
| `getDatabaseProductName()`, `getDatabaseMajorVersion()` | `PostgreSQL`, 17 |
| `getCatalogs()` | `rayforce` |
| `getSchemas()` | `information_schema`, `pg_catalog`, `public` |
| `getTableTypes()` | has rows |
| `getTables(null, "public", "%", null)` | the tables of rayforce: `Odd`, `Trades`, each `public`, of type `TABLE` |
| `getColumns(null, null, "Trades", null)` | the columns in their order, with `TYPE_NAME` (`text`, `int8`, `float8`, `date`, `timestamp`, `bool`, `int4`), the JDBC `DATA_TYPE`, `ORDINAL_POSITION`, and `IS_NULLABLE` `YES` |
| `getTypeInfo()` | the types, `bool`, `int2`, `int4`, `int8`, `float4`, `float8`, `text`, `date`, `time`, `timestamp` and `uuid` among them |
| `getPrimaryKeys()`, `getIndexInfo()`, `getImportedKeys()`, `getExportedKeys()` | empty, not an error |

The patterns of `getTables` and `getColumns` are compared as `LIKE`
compares: `getColumns(null, "public", "%", "Q%")` finds the column `Qty`.

`ResultSetMetaData` tells the types of a result: `INTEGER`, `VARCHAR`,
`BIGINT`, `DOUBLE`, `DATE`, `TIMESTAMP` and `BIT` for the columns of
`Trades`.

## Other clients

What Metabase 0.65 and DBeaver 26.3.0 ask of the catalog to begin with is
kept in `test/clients/` and replayed by `make e2e` as `psql`'s is. See
[Clients](clients.md#metabase) for what that does and does not show.
