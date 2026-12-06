/*
 * Copyright (c) 2026 RayforceDB Team
 * All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */


#include "rpg_catalog.h"
#include "rpg_types.h"

#include <rayforce.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  NS_CATALOG = 11,
  NS_PUBLIC = 2200,
  NS_INFORMATION = 13000,
  ROLE = 10,          /* the one role, which owns everything */
  DATABASE = 16000,
  FIRST_TABLE = 16384, /* the oid of the first of rayforce's tables */
  AM_HEAP = 2,
};
#define ROLE_NAME "rayforce"
#define DATABASE_NAME "rayforce"

#define I RAY_I32
#define S RAY_STR
#define B RAY_BOOL
#define COLS(...) (const rpg_column_t[]){__VA_ARGS__}, \
                  sizeof((const rpg_column_t[]){__VA_ARGS__}) / sizeof(rpg_column_t)

/* In the order of the enum below. */
const rpg_table_t rpg_catalog_tables[] = {
    {"pg_namespace", COLS({"oid", I}, {"nspname", S}, {"nspowner", I}), "pg_catalog"},
    {"pg_class",
     COLS({"oid", I}, {"relname", S}, {"relnamespace", I}, {"reltype", I},
          {"reloftype", I}, {"relowner", I}, {"relam", I}, {"reltablespace", I},
          {"reltoastrelid", I}, {"relhasindex", B}, {"relpersistence", S},
          {"relkind", S}, {"relnatts", I}, {"relchecks", I}, {"relhasrules", B},
          {"relhastriggers", B}, {"relrowsecurity", B}, {"relforcerowsecurity", B},
          {"relispartition", B}, {"relreplident", S}),
     "pg_catalog"},
    {"pg_attribute",
     COLS({"attrelid", I}, {"attname", S}, {"atttypid", I}, {"attlen", I},
          {"attnum", I}, {"atttypmod", I}, {"attnotnull", B}, {"atthasdef", B},
          {"attidentity", S}, {"attgenerated", S}, {"attisdropped", B},
          {"attcollation", I}),
     "pg_catalog"},
    {"pg_type",
     COLS({"oid", I}, {"typname", S}, {"typnamespace", I}, {"typowner", I},
          {"typlen", I}, {"typtype", S}, {"typrelid", I}, {"typelem", I},
          {"typbasetype", I}, {"typtypmod", I}, {"typnotnull", B},
          {"typcollation", I}),
     "pg_catalog"},
    {"pg_am", COLS({"oid", I}, {"amname", S}), "pg_catalog"},
    {"pg_database",
     COLS({"oid", I}, {"datname", S}, {"datdba", I}, {"encoding", I},
          {"datlocprovider", S}, {"datistemplate", B}, {"datallowconn", B},
          {"datcollate", S}, {"datctype", S}, {"datlocale", S}, {"daticurules", S}),
     "pg_catalog"},
    {"pg_roles", COLS({"oid", I}, {"rolname", S}, {"rolsuper", B}, {"rolcanlogin", B}),
     "pg_catalog"},
    {"pg_tables", COLS({"schemaname", S}, {"tablename", S}, {"tableowner", S}),
     "pg_catalog"},
    {"tables",
     COLS({"table_catalog", S}, {"table_schema", S}, {"table_name", S},
          {"table_type", S}),
     "information_schema"},
    {"columns",
     COLS({"table_catalog", S}, {"table_schema", S}, {"table_name", S},
          {"column_name", S}, {"ordinal_position", I}, {"is_nullable", S},
          {"data_type", S}, {"udt_name", S}),
     "information_schema"},
    {"schemata", COLS({"catalog_name", S}, {"schema_name", S}, {"schema_owner", S}),
     "information_schema"},
};
enum {
  PG_NAMESPACE, PG_CLASS, PG_ATTRIBUTE, PG_TYPE, PG_AM, PG_DATABASE, PG_ROLES,
  PG_TABLES, IS_TABLES, IS_COLUMNS, IS_SCHEMATA, NTABLES
};
const int rpg_catalog_ntables = NTABLES;

/* The types a column of rayforce can be shown as. */
static const struct {
  uint32_t oid;
  const char *name; /* pg_type.typname */
  const char *sql;  /* information_schema's data_type */
} types[] = {
    {RPG_OID_BOOL, "bool", "boolean"},
    {RPG_OID_INT2, "int2", "smallint"},
    {RPG_OID_INT4, "int4", "integer"},
    {RPG_OID_INT8, "int8", "bigint"},
    {RPG_OID_FLOAT4, "float4", "real"},
    {RPG_OID_FLOAT8, "float8", "double precision"},
    {RPG_OID_TEXT, "text", "text"},
    {RPG_OID_DATE, "date", "date"},
    {RPG_OID_TIME, "time", "time without time zone"},
    {RPG_OID_TIMESTAMP, "timestamp", "timestamp without time zone"},
    {RPG_OID_INTERVAL, "interval", "interval"},
    {RPG_OID_UUID, "uuid", "uuid"},
    {RPG_OID_UNKNOWN, "unknown", "unknown"}, /* a type PostgreSQL has none for */
};
#define NTYPES ((int)(sizeof types / sizeof *types))

static int type_index(int8_t ray_type) {
  uint32_t oid = rpg_type_oid(ray_type);
  for (int i = 0; i < NTYPES; i++)
    if (types[i].oid == oid)
      return i;
  return NTYPES - 1;
}

typedef struct {
  rpg_buf_t cols[NTABLES][24]; /* the values of each column so far */
} build_t;

static void put(rpg_buf_t *b, const char *s) { rpg_put_bytes(b, s, strlen(s)); }

/* One row of a table: an int for an integer or a boolean column, a string
 * for a text one. */
static void row(build_t *b, int table, ...) {
  const rpg_table_t *t = &rpg_catalog_tables[table];
  va_list ap;
  va_start(ap, table);
  for (int c = 0; c < t->ncols; c++) {
    rpg_buf_t *col = &b->cols[table][c];
    char num[16];
    put(col, " ");
    if (t->cols[c].type == RAY_STR) {
      put(col, "\"");
      for (const char *s = va_arg(ap, const char *); *s; s++) {
        if (*s == '"' || *s == '\\')
          put(col, "\\");
        rpg_put_bytes(col, s, 1);
      }
      put(col, "\"");
    } else if (t->cols[c].type == RAY_BOOL) {
      put(col, va_arg(ap, int) ? "true" : "false");
    } else {
      snprintf(num, sizeof num, "%d", va_arg(ap, int));
      put(col, num);
    }
  }
  va_end(ap);
}

void rpg_catalog_define(const rpg_schema_t *schema, rpg_buf_t *out) {
  build_t *b = calloc(1, sizeof *b);
  if (b == NULL) {
    out->oom = true;
    return;
  }
  row(b, PG_NAMESPACE, NS_CATALOG, "pg_catalog", ROLE);
  row(b, PG_NAMESPACE, NS_PUBLIC, "public", ROLE);
  row(b, PG_NAMESPACE, NS_INFORMATION, "information_schema", ROLE);
  row(b, IS_SCHEMATA, DATABASE_NAME, "pg_catalog", ROLE_NAME);
  row(b, IS_SCHEMATA, DATABASE_NAME, "public", ROLE_NAME);
  row(b, IS_SCHEMATA, DATABASE_NAME, "information_schema", ROLE_NAME);
  row(b, PG_AM, AM_HEAP, "heap");
  row(b, PG_DATABASE, DATABASE, DATABASE_NAME, ROLE, 6, "c", false, true, "C", "C",
      "", "");
  row(b, PG_ROLES, ROLE, ROLE_NAME, true, true);
  for (int i = 0; i < NTYPES; i++)
    row(b, PG_TYPE, (int)types[i].oid, types[i].name, NS_CATALOG, ROLE,
        (int)rpg_type_len(types[i].oid), types[i].oid == RPG_OID_UNKNOWN ? "p" : "b",
        0, 0, 0, -1, false, 0);

  for (int i = 0, oid = FIRST_TABLE; i < schema->ntables; i++) {
    const rpg_table_t *t = &schema->tables[i];
    if (t->schema != NULL)
      continue;
    row(b, PG_CLASS, oid, t->name, NS_PUBLIC, 0, 0, ROLE, AM_HEAP, 0, 0, false, "p",
        "r", t->ncols, 0, false, false, false, false, false, "d");
    row(b, PG_TABLES, "public", t->name, ROLE_NAME);
    row(b, IS_TABLES, DATABASE_NAME, "public", t->name, "BASE TABLE");
    for (int c = 0; c < t->ncols; c++) {
      int ty = type_index(t->cols[c].type);
      row(b, PG_ATTRIBUTE, oid, t->cols[c].name, (int)types[ty].oid,
          (int)rpg_type_len(types[ty].oid), c + 1, -1, false, false, "", "", false, 0);
      row(b, IS_COLUMNS, DATABASE_NAME, "public", t->name, t->cols[c].name, c + 1,
          "YES", types[ty].sql, types[ty].name);
    }
    oid++;
  }

  for (int i = 0; i < NTABLES; i++) {
    const rpg_table_t *t = &rpg_catalog_tables[i];
    put(out, "(set ");
    put(out, t->schema);
    put(out, "_");
    put(out, t->name);
    put(out, " (table [");
    for (int c = 0; c < t->ncols; c++) {
      put(out, c ? " " : "");
      put(out, t->cols[c].name);
    }
    put(out, "] (list");
    for (int c = 0; c < t->ncols; c++) {
      rpg_buf_t *col = &b->cols[i][c];
      int8_t ty = t->cols[c].type;
      put(out, ty == RAY_STR ? " (as 'STR [" : ty == RAY_BOOL ? " (as 'B8 [" : " (as 'I32 [");
      if (col->len > 0)
        rpg_put_bytes(out, col->data, col->len);
      put(out, "])");
      out->oom = out->oom || col->oom;
      rpg_buf_free(col);
    }
    put(out, ")))\n");
  }
  free(b);
}
