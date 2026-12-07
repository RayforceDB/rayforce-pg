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

/* Fuzz target: any text is translated as SQL, described, and translated
 * again with values for its parameters. Nothing is run. */

#include "rpg_catalog.h"
#include "rpg_sql.h"

#include <rayforce.h>

#include <stdlib.h>
#include <string.h>

static const rpg_column_t trades_cols[] = {
    {"id", RAY_I32},  {"sym", RAY_SYM},  {"qty", RAY_I64},      {"px", RAY_F64},
    {"day", RAY_DATE}, {"tm", RAY_TIME}, {"ts", RAY_TIMESTAMP}, {"ok", RAY_BOOL},
    {"u", RAY_GUID},  {"h", RAY_I16},    {"e", RAY_F32},        {"s", RAY_STR}};
static const rpg_column_t syms_cols[] = {{"sym", RAY_SYM}, {"Name", RAY_STR}, {"lot", RAY_I64}};
static const rpg_column_t odd_cols[] = {{"id", RAY_I64}, {"b", RAY_LIST}};

static rpg_table_t *tables;
static rpg_schema_t schema;

static void once(void) {
  static const rpg_table_t user[] = {{"trades", trades_cols, 12, NULL, false},
                                     {"Syms", syms_cols, 3, NULL, false},
                                     {"odd", odd_cols, 2, NULL, false}};
  int n = (int)(sizeof user / sizeof *user);
  tables = malloc((size_t)(n + rpg_catalog_ntables) * sizeof *tables);
  memcpy(tables, user, sizeof user);
  memcpy(tables + n, rpg_catalog_tables, (size_t)rpg_catalog_ntables * sizeof *tables);
  schema = (rpg_schema_t){tables, n + rpg_catalog_ntables};
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static const rpg_param_t values[] = {
      {"1", 0},        {"x'y\\", 0},     {NULL, 0},        {"2026-07-10", 0},
      {"-2.5e3", 0},   {"true", 0},      {"", 0},          {"09:30:00.5", 0},
      {"e49a3eb4-5a61-488a-a195-b430d0cce14c", 0}, {"2026-07-10 09:30:00+02", 0}};
  if (tables == NULL)
    once();
  char *sql = malloc(size + 1);
  memcpy(sql, data, size);
  sql[size] = '\0';

  /* Every statement of the text, as the service goes through a Query. */
  size_t at = 0;
  for (int i = 0; i < 8; i++) {
    rpg_sql_t r;
    bool ok = rpg_sql_translate(sql + at, &schema, &r);
    size_t next = r.next;
    rpg_sql_free(&r);
    if (!ok || next == 0)
      break;
    at += next;
  }

  rpg_sql_t d;
  if (rpg_sql_describe(sql, &schema, &d) && d.nparams <= 10) {
    rpg_param_t params[10];
    for (int i = 0; i < d.nparams; i++)
      params[i] = (rpg_param_t){values[(size + (size_t)i) % 10].text, d.ptypes[i]};
    rpg_sql_t b = {0}, r;
    char *bound = rpg_sql_bind(sql, params, d.nparams, &b);
    if (bound != NULL) {
      rpg_sql_translate(bound, &schema, &r);
      rpg_sql_free(&r);
      free(bound);
    }
    rpg_sql_free(&b);
  }
  rpg_sql_free(&d);
  free(sql);
  return 0;
}
