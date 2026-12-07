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
#define A RAY_LIST /* an array: a column that is always NULL */
#define COLS(...) (const rpg_column_t[]){__VA_ARGS__}, \
                  sizeof((const rpg_column_t[]){__VA_ARGS__}) / sizeof(rpg_column_t)

#define EMPTY(name, ...) {name, COLS(__VA_ARGS__), "pg_catalog", true}
#define EMPTY_IS(name, ...) {name, COLS(__VA_ARGS__), "information_schema", true}

/* In the order of the enum below. */
const rpg_table_t rpg_catalog_tables[] = {
    {"pg_namespace", COLS({"oid", I}, {"nspname", S}, {"nspowner", I}), "pg_catalog", false},
    {"pg_class",
     COLS({"oid", I}, {"relname", S}, {"relnamespace", I}, {"reltype", I},
          {"reloftype", I}, {"relowner", I}, {"relam", I}, {"reltablespace", I},
          {"reltoastrelid", I}, {"relhasindex", B}, {"relpersistence", S},
          {"relkind", S}, {"relnatts", I}, {"relchecks", I}, {"relhasrules", B},
          {"relhastriggers", B}, {"relrowsecurity", B}, {"relforcerowsecurity", B},
          {"relispartition", B}, {"relreplident", S}, {"relpartbound", S},
          {"reloptions", A}),
     "pg_catalog", false},
    {"pg_attribute",
     COLS({"attrelid", I}, {"attname", S}, {"atttypid", I}, {"attlen", I},
          {"attnum", I}, {"atttypmod", I}, {"attnotnull", B}, {"atthasdef", B},
          {"attidentity", S}, {"attgenerated", S}, {"attisdropped", B},
          {"attcollation", I}, {"attstorage", S}, {"attcompression", S},
          {"attstattarget", I}),
     "pg_catalog", false},
    {"pg_type",
     COLS({"oid", I}, {"typname", S}, {"typnamespace", I}, {"typowner", I},
          {"typlen", I}, {"typtype", S}, {"typrelid", I}, {"typelem", I},
          {"typbasetype", I}, {"typtypmod", I}, {"typnotnull", B},
          {"typcollation", I}, {"typinput", S}, {"typcategory", S}),
     "pg_catalog", false},
    {"pg_am", COLS({"oid", I}, {"amname", S}), "pg_catalog", false},
    {"pg_database",
     COLS({"oid", I}, {"datname", S}, {"datdba", I}, {"encoding", I},
          {"datlocprovider", S}, {"datistemplate", B}, {"datallowconn", B},
          {"datcollate", S}, {"datctype", S}, {"datlocale", S}, {"daticulocale", S}, {"daticurules", S}, {"datacl", A}),
     "pg_catalog", false},
    {"pg_roles",
     COLS({"oid", I}, {"rolname", S}, {"rolsuper", B}, {"rolcanlogin", B},
          {"rolinherit", B}, {"rolcreaterole", B}, {"rolcreatedb", B},
          {"rolconnlimit", I}, {"rolvaliduntil", S}, {"rolreplication", B},
          {"rolbypassrls", B}),
     "pg_catalog", false},
    {"pg_tables", COLS({"schemaname", S}, {"tablename", S}, {"tableowner", S}),
     "pg_catalog", false},
    {"tables",
     COLS({"table_catalog", S}, {"table_schema", S}, {"table_name", S},
          {"table_type", S}),
     "information_schema", false},
    {"columns",
     COLS({"table_catalog", S}, {"table_schema", S}, {"table_name", S},
          {"column_name", S}, {"ordinal_position", I}, {"is_nullable", S},
          {"data_type", S}, {"udt_name", S}, {"udt_schema", S}, {"column_default", S},
          {"is_identity", S}, {"is_generated", S}),
     "information_schema", false},
    {"schemata", COLS({"catalog_name", S}, {"schema_name", S}, {"schema_owner", S}),
     "information_schema", false},
    {"pg_settings", COLS({"name", S}, {"setting", S}), "pg_catalog", false},
    /* What rayforce has none of. */
    EMPTY_IS("key_column_usage", {"constraint_schema", S}, {"constraint_name", S},
             {"table_schema", S}, {"table_name", S}, {"column_name", S},
             {"ordinal_position", I}),
    EMPTY_IS("table_constraints", {"constraint_schema", S}, {"constraint_name", S},
             {"table_schema", S}, {"table_name", S}, {"constraint_type", S}),
    EMPTY("pg_attrdef", {"oid", I}, {"adrelid", I}, {"adnum", I}, {"adbin", S}),
    EMPTY("pg_collation", {"oid", I}, {"collname", S}, {"collnamespace", I}),
    EMPTY("pg_constraint", {"oid", I}, {"conname", S}, {"connamespace", I},
          {"contype", S}, {"conrelid", I}, {"confrelid", I}, {"conparentid", I},
          {"conindid", I}),
    EMPTY("pg_default_acl", {"oid", I}, {"defaclrole", I}, {"defaclnamespace", I},
          {"defaclobjtype", S}),
    EMPTY("pg_depend", {"classid", I}, {"objid", I}, {"objsubid", I},
          {"refclassid", I}, {"refobjid", I}, {"refobjsubid", I}, {"deptype", S}),
    EMPTY("pg_description", {"objoid", I}, {"classoid", I}, {"objsubid", I},
          {"description", S}),
    EMPTY("pg_enum", {"oid", I}, {"enumtypid", I}, {"enumlabel", S}),
    EMPTY("pg_extension", {"oid", I}, {"extname", S}, {"extversion", S}),
    EMPTY("pg_index", {"indexrelid", I}, {"indrelid", I}, {"indisprimary", B},
          {"indisunique", B}),
    EMPTY("pg_inherits", {"inhrelid", I}, {"inhparent", I}, {"inhseqno", I},
          {"inhdetachpending", B}),
    EMPTY("pg_matviews", {"schemaname", S}, {"matviewname", S}, {"matviewowner", S},
          {"definition", S}),
    EMPTY("pg_policy", {"oid", I}, {"polname", S}, {"polrelid", I}, {"polcmd", S},
          {"polpermissive", B}),
    EMPTY("pg_proc", {"oid", I}, {"proname", S}, {"pronamespace", I}, {"prokind", S},
          {"prorettype", I}),
    EMPTY("pg_publication", {"oid", I}, {"pubname", S}, {"puballtables", B}),
    EMPTY("pg_publication_namespace", {"oid", I}, {"pnpubid", I}, {"pnnspid", I}),
    EMPTY("pg_publication_rel", {"oid", I}, {"prpubid", I}, {"prrelid", I}),
    EMPTY("pg_shdescription", {"objoid", I}, {"classoid", I}, {"description", S}),
    EMPTY("pg_stat_user_tables", {"relid", I}, {"schemaname", S}, {"relname", S},
          {"n_live_tup", I}),
    EMPTY("pg_statistic_ext", {"oid", I}, {"stxrelid", I}, {"stxname", S},
          {"stxnamespace", I}, {"stxstattarget", I}),
    EMPTY("pg_tablespace", {"oid", I}, {"spcname", S}, {"spcowner", I}),
    EMPTY("pg_trigger", {"oid", I}, {"tgrelid", I}, {"tgname", S}),
    EMPTY("pg_views", {"schemaname", S}, {"viewname", S}, {"viewowner", S},
          {"definition", S}),
};
enum {
  PG_NAMESPACE, PG_CLASS, PG_ATTRIBUTE, PG_TYPE, PG_AM, PG_DATABASE, PG_ROLES,
  PG_TABLES, IS_TABLES, IS_COLUMNS, IS_SCHEMATA, PG_SETTINGS, NFILLED
};
#define NTABLES ((int)(sizeof rpg_catalog_tables / sizeof *rpg_catalog_tables))
const int rpg_catalog_ntables = NTABLES;

#define types rpg_pg_types
#define NTYPES rpg_npg_types

static int type_index(int8_t ray_type) {
  uint32_t oid = rpg_type_oid(ray_type);
  for (int i = 0; i < NTYPES; i++)
    if (types[i].oid == oid)
      return i;
  return NTYPES - 1;
}

typedef struct {
  rpg_buf_t cols[NFILLED][24]; /* the values of each column so far */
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
    if (t->cols[c].type == RAY_LIST) {
      put(col, "\"\"");
    } else if (t->cols[c].type == RAY_STR) {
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

/* pg_type.typcategory of a type, by its name. */
static const char *category(const char *name) {
  static const struct {
    const char *prefix, *category;
  } of[] = {{"bool", "B"}, {"interval", "T"}, {"int", "N"},     {"float", "N"},
            {"text", "S"}, {"date", "D"},     {"time", "D"},    {"unknown", "X"}};
  for (size_t i = 0; i < sizeof of / sizeof *of; i++)
    if (strncmp(name, of[i].prefix, strlen(of[i].prefix)) == 0)
      return of[i].category;
  return "U";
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
      "", "", "");
  row(b, PG_ROLES, ROLE, ROLE_NAME, true, true, true, true, true, -1, "", false, true);
  for (int i = 0; i < rpg_nsettings; i++)
    row(b, PG_SETTINGS, rpg_settings[i].name, rpg_settings[i].value);
  for (int i = 0; i < NTYPES; i++) {
    /* typinput, as PostgreSQL names it: int8in, but date_in */
    char input[32];
    const char *n = types[i].name;
    bool under = strcmp(n, "date") == 0 || strncmp(n, "time", 4) == 0 ||
                 strcmp(n, "interval") == 0 || strcmp(n, "uuid") == 0;
    snprintf(input, sizeof input, "%s%sin", n, under ? "_" : "");
    row(b, PG_TYPE, (int)types[i].oid, n, NS_CATALOG, ROLE,
        (int)rpg_type_len(types[i].oid), types[i].oid == RPG_OID_UNKNOWN ? "p" : "b",
        0, 0, 0, -1, false, 0, input, category(n));
  }

  for (int i = 0, oid = FIRST_TABLE; i < schema->ntables; i++) {
    const rpg_table_t *t = &schema->tables[i];
    if (t->schema != NULL)
      continue;
    row(b, PG_CLASS, oid, t->name, NS_PUBLIC, 0, 0, ROLE, AM_HEAP, 0, 0, false, "p",
        "r", t->ncols, 0, false, false, false, false, false, "d", "");
    row(b, PG_TABLES, "public", t->name, ROLE_NAME);
    row(b, IS_TABLES, DATABASE_NAME, "public", t->name, "BASE TABLE");
    for (int c = 0; c < t->ncols; c++) {
      int ty = type_index(t->cols[c].type);
      row(b, PG_ATTRIBUTE, oid, t->cols[c].name, (int)types[ty].oid,
          (int)rpg_type_len(types[ty].oid), c + 1, -1, false, false, "", "", false, 0,
          "p", "", INT32_MIN /* NULL: no target is set */);
      row(b, IS_COLUMNS, DATABASE_NAME, "public", t->name, t->cols[c].name, c + 1,
          "YES", types[ty].sql, types[ty].name, "pg_catalog", "", "NO", "NEVER");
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
      int8_t ty = t->cols[c].type;
      put(out, ty == RAY_BOOL ? " (as 'B8 [" : ty == RAY_I32 ? " (as 'I32 [" : " (as 'STR [");
      if (i < NFILLED) {
        rpg_buf_t *col = &b->cols[i][c];
        if (col->len > 0)
          rpg_put_bytes(out, col->data, col->len);
        out->oom = out->oom || col->oom;
        rpg_buf_free(col);
      }
      put(out, "])");
    }
    put(out, ")))\n");
  }
  free(b);
}
