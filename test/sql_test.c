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


#include "rpg_sql.h"

#include <rayforce.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const rpg_column_t trades_cols[] = {
    {"Sym", RAY_SYM}, {"Qty", RAY_I64}, {"Px", RAY_F64}};
static const rpg_column_t dup_cols[] = {{"Ab", RAY_I64}, {"AB", RAY_I64}};
static const rpg_table_t tables[] = {
    {"Trades", trades_cols, 3}, {"dup", dup_cols, 2}};
static const rpg_schema_t schema = {tables, 2};

static int failures;

/* `sql` is one statement that translates to `rayfall`, names its columns
 * `names` (comma-separated), and evaluates to a table of that many. */
static void ok(const char *sql, const char *rayfall, const char *names) {
  rpg_sql_t r;
  char got[256] = "";
  if (!rpg_sql_translate(sql, &schema, &r) || r.nstmts != 1) {
    fprintf(stderr, "sql: %s: %s\n", sql, r.error ? r.error : "not one statement");
    failures++;
    rpg_sql_free(&r);
    return;
  }
  for (int i = 0; i < r.stmts[0].ncols; i++) {
    if (i)
      strcat(got, ",");
    strcat(got, r.stmts[0].names[i]);
  }
  ray_t *v = ray_eval_str(r.stmts[0].rayfall);
  int ran = v && !RAY_IS_ERR(v) && ray_table_ncols(v) == r.stmts[0].ncols;
  if (strcmp(r.stmts[0].rayfall, rayfall) != 0 || strcmp(got, names) != 0 ||
      strcmp(r.stmts[0].tag, "SELECT") != 0 || !ran) {
    fprintf(stderr, "sql: %s\n  got  %s  [%s]%s\n  want %s  [%s]\n", sql,
            r.stmts[0].rayfall, got, ran ? "" : "  (does not evaluate)",
            rayfall, names);
    failures++;
  }
  if (RAY_IS_ERR(v))
    ray_error_free(v);
  else
    ray_release(v);
  rpg_sql_free(&r);
}

/* `sql` is refused with `sqlstate` and a message containing `text`. */
static void bad(const char *sql, const char *sqlstate, const char *text) {
  rpg_sql_t r;
  if (rpg_sql_translate(sql, &schema, &r) || strcmp(r.sqlstate, sqlstate) != 0 ||
      strstr(r.error, text) == NULL) {
    fprintf(stderr, "sql: %s: got %s '%s', want %s '%s'\n", sql, r.sqlstate,
            r.error ? r.error : "(translated)", sqlstate, text);
    failures++;
  }
  rpg_sql_free(&r);
}

int main(void) {
  ray_runtime_t *rt = ray_runtime_create(0, NULL);
  ray_t *t = ray_eval_str(
      "(set Trades (table [Sym Qty Px] (list (as 'SYM [\"a\" \"b\"]) [10 20] "
      "[1.5 2.5])))");
  if (rt == NULL || t == NULL || RAY_IS_ERR(t)) {
    fprintf(stderr, "sql: no test table\n");
    return 1;
  }
  ray_release(t);

  ok("SELECT * FROM trades", "(select {from: Trades _c0: Sym _c1: Qty _c2: Px})",
     "Sym,Qty,Px");
  ok("select sym, QTY as q, qty from \"Trades\" t",
     "(select {from: Trades _c0: Sym _c1: Qty _c2: Qty})", "Sym,q,Qty");
  ok("SELECT t.px, T.Qty FROM trades t", "(select {from: Trades _c0: Px _c1: Qty})",
     "Px,Qty");
  ok("SELECT trades.qty FROM trades", "(select {from: Trades _c0: Qty})", "Qty");
  ok("SELECT qty * 2 + 1, -qty, 'it''s \"x\"\\', 1.5, 5000000000, 1e3, true "
     "FROM trades",
     "(select {from: Trades _c0: (+ (* Qty 2) 1) _c1: (neg Qty) _c2: \"it's "
     "\\\"x\\\"\\\\\" _c3: 1.5 _c4: 5000000000 _c5: 1000.0 _c6: true})",
     "?column?,?column?,?column?,?column?,?column?,?column?,?column?");
  ok("SELECT sym FROM trades WHERE qty >= 10 AND (px < 2 OR NOT sym = 'b') "
     "AND px IS NOT NULL AND sym IS NULL AND qty <> 3",
     "(select {from: Trades _c0: Sym where: (and (>= Qty 10) (or (< Px 2) "
     "(not (== Sym \"b\"))) (not (nil? Px)) (nil? Sym) (!= Qty 3))})",
     "Sym");
  ok("SELECT sym AS s, qty FROM trades ORDER BY s DESC, px, 2 ASC NULLS FIRST",
     "(select {from: Trades _c0: Sym _c1: Qty desc: _c0 asc: Px asc: _c1})",
     "s,Qty");
  ok("SELECT sym FROM trades LIMIT 5", "(select {from: Trades _c0: Sym take: 5})",
     "Sym");
  ok("SELECT sym FROM trades ORDER BY qty LIMIT 5 OFFSET 2",
     "(select {from: Trades _c0: Sym asc: Qty take: [2 5]})", "Sym");

  bad("SELEC 1", "42601", "syntax error");
  bad("SELECT * FROM nope", "42P01", "relation \"nope\" does not exist");
  bad("SELECT nope FROM trades", "42703", "column \"nope\" does not exist");
  bad("SELECT \"sym\" FROM \"Trades\" WHERE \"QTY\" = 1", "42703", "\"QTY\"");
  bad("SELECT ab FROM dup", "42702", "ambiguous");
  bad("SELECT x.sym FROM trades", "42P01", "missing FROM-clause entry");
  bad("SELECT sym FROM trades t WHERE trades.qty = 1", "42P01", "missing FROM");
  bad("SELECT sym FROM trades ORDER BY 4", "42P10", "position 4");
  bad("SELECT sym FROM trades ORDER BY qty NULLS LAST", "0A000", "NULLS LAST");
  bad("SELECT sym FROM trades ORDER BY qty + 1", "0A000", "ORDER BY an expr");
  bad("SELECT sym FROM trades OFFSET 2", "0A000", "OFFSET without LIMIT");
  bad("SELECT sym FROM trades LIMIT qty", "0A000", "LIMIT takes");
  bad("SELECT 1", "0A000", "SELECT without FROM");
  bad("SELECT qty / 2 FROM trades", "0A000", "operator /");
  bad("SELECT upper(sym) FROM trades", "0A000", "FuncCall");
  bad("SELECT NULL FROM trades", "0A000", "NULL literal");
  bad("SELECT sym, count(*) FROM trades GROUP BY sym", "0A000", "GROUP BY");
  bad("SELECT DISTINCT sym FROM trades", "0A000", "DISTINCT");
  bad("SELECT * FROM trades, dup", "0A000", "more than one table");
  bad("SELECT * FROM trades JOIN dup ON true", "0A000", "JoinExpr");
  bad("INSERT INTO trades VALUES (1)", "0A000", "InsertStmt");
  bad("BEGIN", "0A000", "TransactionStmt");

  rpg_sql_t r;
  if (!rpg_sql_translate("", &schema, &r) || r.nstmts != 0)
    failures++, fprintf(stderr, "sql: empty text is not zero statements\n");
  rpg_sql_free(&r);
  if (!rpg_sql_translate("SELECT sym FROM trades; SELECT qty FROM trades", &schema,
                         &r) ||
      r.nstmts != 2)
    failures++, fprintf(stderr, "sql: two statements are not two\n");
  rpg_sql_free(&r);

  ray_runtime_destroy(rt);
  if (failures)
    return 1;
  printf("sql: ok\n");
  return 0;
}
