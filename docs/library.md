# Library

The service is a thin program over `lib/`: sockets, TLS and a loop. What
it knows of PostgreSQL is in four modules, each a `.c` file and a header,
that a program of your own can use without the service: to speak the
protocol, to turn rayforce values into PostgreSQL's, or to translate SQL
to Rayfall and run it in a rayforce of its own.

| Module | What it does | Needs |
| --- | --- | --- |
| `rpg_wire` | the protocol's messages, written to and read from byte buffers | nothing but the C library |
| `rpg_types` | values of rayforce as PostgreSQL values, in text and binary; the SQLSTATE of a rayforce error | `rpg_wire`, `librayforce.a` |
| `rpg_sql` | SQL statements as Rayfall source | `rpg_wire`, `libpg_query.a`; of rayforce its header alone |
| `rpg_catalog` | the tables of `pg_catalog` and `information_schema` | `rpg_wire`, `rpg_types`, `rpg_sql`, and what those need |

None of them opens a socket, starts a thread or keeps state between
calls. The headers are the reference; this page tells what each promises.

## Building against it

There is no library file to install: the Makefile compiles the sources
of `lib/` into each program, and a program of your own does the same.
After `make deps` the dependencies are in `deps/`.

```sh
cc -std=c17 -Ilib -Ideps/rayforce/include -Ideps/libpg_query -Ideps/libpg_query/vendor \
  -o translate translate.c lib/rpg_sql.c lib/rpg_wire.c \
  deps/libpg_query/libpg_query.a -lm
```

A program that uses `rpg_types` or `rpg_catalog`, or that evaluates what
it translated, adds `lib/rpg_types.c`, `lib/rpg_catalog.c` and
`deps/rayforce/librayforce.a`; on Linux `-lpthread` as well. The
Makefile's own flags are `-std=c17 -Wall -Wextra -Werror`.

## Translating a statement

The translator must be told what tables there are, for it resolves names
and types itself: an `rpg_schema_t` of `rpg_table_t`, each a name and its
columns with their rayforce types. It gives back Rayfall source, the
names of the result's columns, and the command tag.

```c
#include "rpg_sql.h"

#include <rayforce.h>
#include <stdio.h>

int main(void) {
  /* The tables a statement may name: the host tells the translator. */
  static const rpg_column_t cols[] = {
      {"Sym", RAY_SYM}, {"Qty", RAY_I64}, {"Px", RAY_F64}};
  static const rpg_table_t tables[] = {{"Trades", cols, 3, NULL, false}};
  static const rpg_schema_t schema = {tables, 1};

  rpg_sql_t r;
  const char *sql = "SELECT sym, sum(qty) AS total FROM trades "
                    "WHERE px > 1 GROUP BY sym ORDER BY total DESC";
  if (!rpg_sql_translate(sql, &schema, &r)) {
    fprintf(stderr, "%s: %s\n", r.sqlstate, r.error);
    rpg_sql_free(&r);
    return 1;
  }
  printf("%s\n", r.rayfall);
  for (int i = 0; i < r.ncols; i++)
    printf("column %d: %s\n", i + 1, r.names[i]);
  printf("tag: %s\n", r.tag);
  rpg_sql_free(&r);

  /* What is refused says why. */
  if (!rpg_sql_translate("SELECT sum(qty) OVER () FROM trades", &schema, &r))
    printf("%s: %s\n", r.sqlstate, r.error);
  rpg_sql_free(&r);
  return 0;
}
```

```
(select {from: (select {from: Trades by: {_g0: Sym} _a0: (sum Qty) where: (> Px 1)}) _c0: _g0 _c1: _a0 desc: _c1})
column 1: Sym
column 2: total
tag: SELECT
0A000: a window function is not supported
```

To run the statement, give `r.rayfall` to rayforce: `ray_eval_str()` in
a runtime of the program's own, as `test/sql_test.c` does, or
`ray_ipc_send()` to a server, as the service does.

## rpg_sql

`lib/rpg_sql.h`.

### The schema

```c
typedef struct {
  const char *name;
  int8_t type; /* rayforce vector type: RAY_I64, ... */
} rpg_column_t;

typedef struct {
  const char *name;
  const rpg_column_t *cols;
  int ncols;
  const char *schema; /* NULL: a table of rayforce */
  bool empty;
} rpg_table_t;

typedef struct {
  const rpg_table_t *tables;
  int ntables;
} rpg_schema_t;
```

For a table of rayforce `schema` is NULL and `empty` false. The other
two fields are for the catalog's tables; see [rpg_catalog](#rpg_catalog).
The translator keeps nothing of the schema after a call, and the schema
is the caller's to change between calls: the service reads it anew from
rayforce for every query.

### The result

```c
typedef struct {
  char *rayfall; /* NULL when the text holds no statement */
  rpg_kind_t kind;
  char tag[32]; /* command tag: "SELECT", "UPDATE", "INSERT 0 2" */
  bool ddl;     /* the statement changes the schema */
  bool catalog; /* the statement reads the catalog's tables */
  char **names; /* RPG_ROWS: the result's column names, in order */
  int8_t *types; /* and their rayforce types, 0 where none could be told */
  int ncols;
  int8_t *ptypes; /* rpg_sql_describe: the type of $1, $2, ..., 0 for none */
  int nparams;
  size_t next;      /* offset of the text after this statement, 0 at the end */
  char sqlstate[6]; /* set, with error, when the translation failed */
  char *error;
} rpg_sql_t;
```

`kind` says what the Rayfall evaluates to, and so how to answer:

| `kind` | The Rayfall evaluates to | The answer |
| --- | --- | --- |
| `RPG_ROWS` | a table of `ncols` columns | its rows; the tag is `tag`, a space and the number of rows |
| `RPG_COUNT` | an integer, the rows changed | the tag is `tag`, a space and that number: `UPDATE 2` |
| `RPG_DONE` | nothing of interest | `tag` as it is: `CREATE TABLE`, `INSERT 0 2`, `SET` |
| `RPG_DEALLOCATE` | nothing to evaluate | the host forgets the prepared statement `names[0]`, or all when `ncols` is 0 |
| `RPG_BEGIN` | nothing to evaluate | the host begins a transaction, one that only reads when `read_only` is set |
| `RPG_COMMIT`, `RPG_ROLLBACK` | nothing to evaluate | the host ends its transaction; rayforce has none, so what a host tells of one is its own to keep, as the service does |

An `INSERT`, `UPDATE` or `DELETE` with `RETURNING` is `RPG_ROWS`.

Every `rpg_sql_t` a function has filled is freed with `rpg_sql_free`,
whether the call succeeded or not.

### The functions

`bool rpg_sql_translate(sql, schema, out)` translates the first statement
of `sql`. True: `out` holds it. False: `out->sqlstate` and `out->error`
say why. When the text holds more statements, `out->next` is the offset
of the rest; a caller runs the statement and goes on from there, with the
schema read again if `out->ddl` says the statement changed it. Text with
no statement in it, as `" ; "`, translates to an `out->rayfall` of NULL.

`rpg_parsed_t *rpg_sql_parse(sql, out)` parses all the statements of a
text once. `rpg_sql_count(p)` tells how many there are, and
`rpg_sql_translate_at(p, at, schema, out)` translates statement `at`,
counted from 0. This is how a text of many statements is gone through
without parsing what is left of it again for each: the service does so
for every query. NULL when the text cannot be parsed; a syntax error
anywhere fails the whole text. Free with `rpg_sql_parsed_free`.

`bool rpg_sql_describe(sql, schema, out)` is for a statement that may
hold parameters, `$1`, `$2`, ...: `out->ptypes` tells the type each
stands for, by where it stands, and `out->types` the types of the
result's columns, 0 where the text does not tell. `out->rayfall` of a
described statement is not to be run: the parameters have no values in
it.

`char *rpg_sql_bind(sql, params, nparams, out)` gives `sql` with each
`$n` replaced by the literal `params[n - 1]`, to hand to
`rpg_sql_translate`. A parameter is its value as text in its type's input
syntax, NULL for a NULL, and the rayforce type it is known to be of, 0
when not known. The text is the caller's to free. NULL, with `out` set,
when a parameter has no value or the text does not scan.

```c
const char *sql = "SELECT sym, qty FROM trades WHERE qty > $1 AND sym = $2";

rpg_sql_t d;
if (rpg_sql_describe(sql, &schema, &d))
  printf("%d parameters, %d columns; $1 is I64: %d, $2 is SYM: %d\n", d.nparams,
         d.ncols, d.ptypes[0] == RAY_I64, d.ptypes[1] == RAY_SYM);
rpg_sql_free(&d);

const rpg_param_t params[] = {{"150", RAY_I64}, {"it's", RAY_STR}};
rpg_sql_t r;
char *bound = rpg_sql_bind(sql, params, 2, &r);
if (bound != NULL)
  printf("%s\n", bound);
rpg_sql_free(&r);
if (bound != NULL && rpg_sql_translate(bound, &schema, &r))
  printf("%s\n", r.rayfall);
rpg_sql_free(&r);
free(bound);

rpg_parsed_t *p = rpg_sql_parse("SELECT sym FROM trades; DELETE FROM trades", &r);
for (int i = 0; p != NULL && i < rpg_sql_count(p); i++) {
  if (rpg_sql_translate_at(p, i, &schema, &r))
    printf("%d: %s [%s]\n", i, r.rayfall, r.tag);
  rpg_sql_free(&r);
}
rpg_sql_parsed_free(p);
```

```
2 parameters, 2 columns; $1 is I64: 1, $2 is SYM: 1
SELECT sym, qty FROM trades WHERE qty >  150  AND sym =  'it''s' 
(select {from: Trades _c0: Sym _c1: Qty where: (and (> Qty 150) (== Sym "it's"))})
0: (select {from: Trades _c0: Sym}) [SELECT]
1: (first (list (count Trades) (set Trades (take Trades 0)))) [DELETE]
```

A value is written bare when it is a plain number or a boolean of its
type, and in quotes otherwise, so that the translator reads it as a
constant and refuses what is not one: a float parameter of the text
`1-1` is bound as `'1-1'`, not worked out.

The header also has two tables the catalog is built from, and that a
host may read: `rpg_pg_types`, the PostgreSQL types a column is shown
as, and `rpg_settings`, the settings `SHOW` tells of.

## rpg_wire

`lib/rpg_wire.h`. PostgreSQL's protocol, version 3, as functions over
byte buffers. It has no dependencies and no global state.

**Writing.** An `rpg_buf_t` is a growing buffer: initialise it to zero,
append with the builders, free it with `rpg_buf_free`. A failed
allocation sets `oom` and turns every later write into nothing, so a
caller checks `oom` once, before it sends.

- A function for each backend message: `rpg_put_auth_ok`,
  `rpg_put_auth_cleartext`, `rpg_put_param_status`,
  `rpg_put_backend_key`, `rpg_put_ready`, `rpg_put_command_complete`,
  `rpg_put_empty_query`, `rpg_put_parse_complete`,
  `rpg_put_bind_complete`, `rpg_put_close_complete`, `rpg_put_no_data`,
  `rpg_put_portal_suspended`, `rpg_put_param_desc`, `rpg_put_error`.
- RowDescription: `rpg_row_desc_begin`, an `rpg_row_desc_field` for each
  column, `rpg_msg_end`.
- DataRow: `rpg_data_row_begin`, a value for each column
  (`rpg_value_begin` and `rpg_value_end` around its bytes, or
  `rpg_value_null`), `rpg_msg_end`.

**Reading.** A reader looks at the bytes that have come and answers
`RPG_OK`, with `*used` set to what the message took; `RPG_MORE` when the
message is not all there yet; or `RPG_INVALID` for bytes that are no
message. What it hands out points into the caller's buffer.

- `rpg_read_startup` for the first packet of a connection, which has no
  type byte: a startup, or a request for TLS, for GSS encryption or to
  cancel. `rpg_startup_param` finds a parameter of it, as `"user"`.
- `rpg_read_msg` for every later message, and `rpg_msg_cstr` for a body
  that is one string, as that of Query.
- `rpg_read_parse`, `rpg_read_bind`, `rpg_read_target` (Describe and
  Close) and `rpg_read_execute` for the bodies of the extended protocol,
  with `rpg_parse_oid`, `rpg_bind_param` and `rpg_bind_result_format` to
  read their parts.

A startup packet may be 10000 bytes at most (`RPG_MAX_STARTUP`), as in
PostgreSQL, and a message 256 MiB (`RPG_MAX_MSG`).

```c
/* What a client sent: a Query message. */
static const uint8_t in[] = "Q\0\0\0\x0dSELECT 1\0";
rpg_msg_t m;
size_t used;
if (rpg_read_msg(in, sizeof in - 1, &m, &used) == RPG_OK && m.type == 'Q')
  printf("query: %s (%zu bytes)\n", rpg_msg_cstr(&m), used);

/* The answer: one row of one int4 column, in text. */
rpg_buf_t out = {0};
size_t at = rpg_row_desc_begin(&out, 1);
rpg_row_desc_field(&out, "?column?", 23, 4, -1, 0);
rpg_msg_end(&out, at);
at = rpg_data_row_begin(&out, 1);
size_t v = rpg_value_begin(&out);
rpg_put_bytes(&out, "1", 1);
rpg_value_end(&out, v);
rpg_msg_end(&out, at);
rpg_put_command_complete(&out, "SELECT 1");
rpg_put_ready(&out, 'I');
if (!out.oom)
  printf("answer: %zu bytes\n", out.len);
rpg_buf_free(&out);
```

```
query: SELECT 1 (14 bytes)
answer: 66 bytes
```

## rpg_types

`lib/rpg_types.h`. The values of a rayforce vector as PostgreSQL values;
[Types](types.md) has the mapping.

| Function | What it does |
| --- | --- |
| `rpg_type_oid(ray_type)` | the OID of the PostgreSQL type a vector of this type is sent as, 0 when there is none |
| `rpg_type_len(oid)` | the size of that type in bytes, -1 for a varying one |
| `rpg_oid_type(oid)` | the rayforce type values of a PostgreSQL type are read as, 0 for none |
| `rpg_put_text(b, col, i)` | appends element `i` of `col` as one DataRow value in text; `col` must be of a type `rpg_type_oid` knows |
| `rpg_put_value(b, col, i, oid, format)` | the same as a value of type `oid`, in text (0) or binary (1); false, with nothing written, when the column cannot be given as that type |
| `rpg_binary_text(oid, data, len, out)` | appends the text, in the type's input syntax, of a value given in binary; false when the bytes are no such value |
| `rpg_error_sqlstate(ray_code)` | the SQLSTATE for a rayforce error code; `XX000` for one with none of its own |

`rpg_binary_text` is how a parameter sent in binary reaches the
translator: as text, through `rpg_sql_bind`.

## rpg_catalog

`lib/rpg_catalog.h`. The system catalog as tables of rayforce, to be kept
in a runtime of the host's, apart from the data.

```c
extern const rpg_table_t rpg_catalog_tables[];
extern const int rpg_catalog_ntables;

void rpg_catalog_define(const rpg_schema_t *schema, rpg_buf_t *out);
```

A host uses it in three steps, as the service and `test/catalog_test.c`
do:

1. It gives the translator a schema that has the tables of rayforce and,
   behind them, `rpg_catalog_tables`. Each of those has its `schema`
   field set, `"pg_catalog"` or `"information_schema"`, and those for
   what rayforce has none of have `empty` set.
2. When a translated statement has `catalog` set, it reads the catalog
   and no table of rayforce. Before it is run, `rpg_catalog_define`
   appends to `out` the Rayfall that sets every table of the catalog to
   describe the tables of `schema`. The host evaluates that in its own
   runtime; a table of the catalog is a global there named
   `<schema>_<name>`, as `pg_catalog_pg_class`.
3. It evaluates the statement in that same runtime, not in the server
   that has the data.

```c
rpg_buf_t def = {0};
rpg_put_bytes(&def, "(do ", 4);
rpg_catalog_define(&schema, &def);
rpg_put_bytes(&def, "0)", 3);
ray_t *set = ray_eval_str((char *)def.data);
```

Check `def.oom` before the text is used.

## How the service puts them together

`server/main.c`, for one statement of a simple query:

1. `rpg_read_msg` finds the Query message; `rpg_sql_parse` parses its
   text.
2. The tables of rayforce are asked of the server, and the catalog's
   are put behind them: the schema.
3. `rpg_sql_translate_at` translates the statement, or its error is sent
   with `rpg_put_error`.
4. The Rayfall goes to rayforce with `ray_ipc_send`, or, when
   `catalog` is set, is evaluated in the service's own runtime after
   `rpg_catalog_define`.
5. An error of rayforce is sent with the SQLSTATE of
   `rpg_error_sqlstate`. A table is sent as RowDescription, with
   `rpg_type_oid` for each column, and DataRows, with `rpg_put_value`
   for each value.

For the extended protocol, Parse keeps the text and calls
`rpg_sql_describe`; Bind turns each value to text, with
`rpg_binary_text` where it came in binary, and calls `rpg_sql_bind` and
`rpg_sql_translate`; Execute runs the result.
