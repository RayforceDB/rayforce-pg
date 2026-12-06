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


/* The catalog: its tables set in a runtime, and read through the translator. */

#include "rpg_catalog.h"
#include "rpg_types.h"

#include <rayforce.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static rpg_schema_t schema;
static int failures;

/* The rows `sql` gives, as a|b lines, are `want`; or its error is, when
 * `want` starts with "ERROR". */
static void expect(const char *sql, const char *want) {
  rpg_sql_t stmt;
  rpg_buf_t got = {0};
  if (!rpg_sql_translate(sql, &schema, &stmt)) {
    rpg_put_bytes(&got, "ERROR ", 6);
    rpg_put_bytes(&got, stmt.sqlstate, 5);
    rpg_put_bytes(&got, " ", 1);
    rpg_put_bytes(&got, stmt.error, strlen(stmt.error));
  } else if (!stmt.catalog) {
    rpg_put_bytes(&got, "not the catalog", 15);
  } else {
    ray_t *tbl = ray_eval_str(stmt.rayfall);
    if (RAY_IS_ERR(tbl) || tbl->type != RAY_TABLE) {
      rpg_put_bytes(&got, "not a table: ", 13);
      rpg_put_bytes(&got, stmt.rayfall, strlen(stmt.rayfall));
    } else {
      for (int64_t r = 0; r < ray_table_nrows(tbl); r++) {
        for (int c = 0; c < stmt.ncols; c++) {
          rpg_buf_t v = {0};
          rpg_put_text(&v, ray_table_col_idx(tbl, c), r);
          if (c > 0)
            rpg_put_bytes(&got, "|", 1);
          if (v.len > 4)
            rpg_put_bytes(&got, v.data + 4, v.len - 4);
          rpg_buf_free(&v);
        }
        rpg_put_bytes(&got, "\n", 1);
      }
    }
    if (!RAY_IS_ERR(tbl))
      ray_release(tbl);
  }
  rpg_put_bytes(&got, "", 1);
  bool error = strncmp(want, "ERROR", 5) == 0;
  if (error ? strncmp((char *)got.data, want, strlen(want)) != 0
            : strcmp((char *)got.data, want) != 0) {
    fprintf(stderr, "catalog: %s\n  got:\n%s\n  want:\n%s\n", sql, got.data, want);
    failures++;
  }
  rpg_buf_free(&got);
  rpg_sql_free(&stmt);
}

int main(void) {
  ray_runtime_t *rt = ray_runtime_create(0, NULL);
  static const rpg_column_t trades[] = {
      {"Sym", RAY_SYM}, {"Qty", RAY_I64}, {"Px", RAY_F64}, {"Day", RAY_DATE},
      {"Ts", RAY_TIMESTAMP}, {"Ok", RAY_BOOL}, {"Blob", RAY_LIST}};
  static const rpg_column_t notes[] = {{"id", RAY_I32}, {"it's \"x\"", RAY_STR}};
  rpg_table_t tables[2 + 16] = {{"Trades", trades, 7, NULL}, {"notes", notes, 2, NULL}};
  memcpy(tables + 2, rpg_catalog_tables, (size_t)rpg_catalog_ntables * sizeof *tables);
  schema = (rpg_schema_t){tables, 2 + rpg_catalog_ntables};

  rpg_buf_t def = {0};
  rpg_put_bytes(&def, "(do ", 4);
  rpg_catalog_define(&schema, &def);
  rpg_put_bytes(&def, "0)", 3);
  ray_t *set = ray_eval_str((char *)def.data);
  if (def.oom || RAY_IS_ERR(set)) {
    fprintf(stderr, "catalog: cannot set the tables:\n%s\n", def.data);
    return 1;
  }
  rpg_buf_free(&def);

  expect("SELECT relname, relkind, relnatts FROM pg_class ORDER BY oid",
         "Trades|r|7\nnotes|r|2\n");
  expect("SELECT relname FROM pg_catalog.pg_class WHERE relname = 'notes'", "notes\n");
  expect("SELECT n.nspname, c.relname FROM pg_class c JOIN pg_namespace n ON "
         "n.oid = c.relnamespace ORDER BY c.relname",
         "public|Trades\npublic|notes\n");
  expect("SELECT a.attname, t.typname, a.attnum FROM pg_attribute a JOIN pg_type t "
         "ON t.oid = a.atttypid JOIN pg_class c ON c.oid = a.attrelid WHERE "
         "c.relname = 'Trades' ORDER BY a.attnum",
         "Sym|text|1\nQty|int8|2\nPx|float8|3\nDay|date|4\nTs|timestamp|5\n"
         "Ok|bool|6\nBlob|unknown|7\n");
  expect("SELECT table_schema, table_name, table_type FROM information_schema.tables "
         "ORDER BY table_name",
         "public|Trades|BASE TABLE\npublic|notes|BASE TABLE\n");
  expect("SELECT column_name, ordinal_position, data_type, is_nullable FROM "
         "information_schema.columns WHERE table_name = 'notes' ORDER BY 2",
         "id|1|integer|YES\nit's \"x\"|2|text|YES\n");
  expect("SELECT schema_name FROM information_schema.schemata ORDER BY 1",
         "information_schema\npg_catalog\npublic\n");
  expect("SELECT tablename, tableowner FROM pg_tables ORDER BY 1",
         "Trades|rayforce\nnotes|rayforce\n");
  expect("SELECT datname, pg_encoding_to_char(encoding) FROM pg_database",
         "rayforce|UTF8\n");
  expect("SELECT count(*) FROM pg_type WHERE typtype = 'b'", "12\n");

  /* What psql asks for \dt, in short. */
  expect("SELECT n.nspname, c.relname, CASE c.relkind WHEN 'r' THEN 'table' END, "
         "pg_catalog.pg_get_userbyid(c.relowner) FROM pg_catalog.pg_class c LEFT JOIN "
         "pg_catalog.pg_namespace n ON n.oid = c.relnamespace LEFT JOIN "
         "pg_catalog.pg_am am ON am.oid = c.relam WHERE c.relkind IN ('r','p','') "
         "AND n.nspname <> 'pg_catalog' AND n.nspname !~ '^pg_toast' AND "
         "pg_catalog.pg_table_is_visible(c.oid) ORDER BY 1,2",
         "public|Trades|table|rayforce\npublic|notes|table|rayforce\n");
  /* A name as psql sends it: folded, it matches whatever the case. */
  expect("SELECT c.relname FROM pg_catalog.pg_class c WHERE c.relname "
         "OPERATOR(pg_catalog.~) '^(trades)$' COLLATE pg_catalog.default",
         "Trades\n");
  expect("SELECT relname FROM pg_class WHERE relname ~ '^(Notes)$'", "");
  expect("SELECT relname FROM pg_class WHERE relname ~ '^(n.*)$'", "notes\n");
  expect("SELECT relname FROM pg_class WHERE relname ~ 'rad'", "Trades\n");
  expect("SELECT relname FROM pg_class WHERE relname !~ 's$'", "");
  expect("SELECT relname FROM pg_class WHERE relname ~ '^(a|b)$'",
         "ERROR 0A000 the regular expression");

  expect("SELECT relname FROM pg_class c JOIN notes n ON n.id = c.oid",
         "ERROR 0A000 a statement that reads both the catalog and a table");
  expect("DELETE FROM pg_class WHERE oid = 1", "ERROR 42501 permission denied");
  expect("SELECT * FROM tables", "ERROR 42P01 relation \"tables\" does not exist");
  expect("SELECT * FROM public.pg_class", "ERROR 42P01 relation \"public.pg_class\"");

  ray_runtime_destroy(rt);
  if (failures == 0)
    printf("catalog: ok\n");
  return failures != 0;
}
