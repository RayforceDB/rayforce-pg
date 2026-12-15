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
    {"Sym", RAY_SYM},       {"Qty", RAY_I64}, {"Px", RAY_F64}, {"Day", RAY_DATE},
    {"Ts", RAY_TIMESTAMP}, {"Tm", RAY_TIME}, {"Ok", RAY_BOOL}};
static const rpg_column_t dup_cols[] = {{"Ab", RAY_I64}, {"AB", RAY_I64}};
static const rpg_column_t blob_cols[] = {{"id", RAY_I64}, {"b", RAY_LIST}};
static const rpg_column_t narrow_cols[] = {
    {"h", RAY_I16}, {"i", RAY_I32}, {"e", RAY_F32}, {"u", RAY_GUID}};
static const rpg_table_t tables[] = {
    {"Trades", trades_cols, 7, NULL, false},
    {"dup", dup_cols, 2, NULL, false},
    {"blobs", blob_cols, 2, NULL, false},
    {"narrow", narrow_cols, 4, NULL, false}};
static const rpg_schema_t schema = {tables, 4};

static int failures;

/* `sql` is one statement that translates to `rayfall`, names its columns
 * `names` (comma-separated), and evaluates to a table of that many. */
static void ok(const char *sql, const char *rayfall, const char *names) {
  rpg_sql_t r;
  char got[256] = "";
  if (!rpg_sql_translate(sql, &schema, &r) || r.rayfall == NULL) {
    fprintf(stderr, "sql: %s: %s\n", sql, r.error ? r.error : "no statement");
    failures++;
    rpg_sql_free(&r);
    return;
  }
  for (int i = 0; i < r.ncols; i++) {
    if (i)
      strcat(got, ",");
    strcat(got, r.names[i]);
  }
  ray_t *v = ray_eval_str(r.rayfall);
  int ran = v && !RAY_IS_ERR(v) && ray_table_ncols(v) == r.ncols;
  if (strcmp(r.rayfall, rayfall) != 0 || strcmp(got, names) != 0 ||
      r.kind != RPG_ROWS || strcmp(r.tag, "SELECT") != 0 || !ran) {
    fprintf(stderr, "sql: %s\n  got  %s  [%s]%s\n  want %s  [%s]\n", sql,
            r.rayfall, got, ran ? "" : "  (does not evaluate)",
            rayfall, names);
    failures++;
  }
  if (RAY_IS_ERR(v))
    ray_error_free(v);
  else
    ray_release(v);
  rpg_sql_free(&r);
}

/* SELECT 1+1+...+1 of n additions translates, or fails with `sqlstate`. */
static void chain(int n, const char *sqlstate) {
  char *sql = malloc(16 + (size_t)n * 2);
  rpg_sql_t r;
  char *p = sql + snprintf(sql, 16, "SELECT 1");
  for (int i = 0; i < n; i++, p += 2)
    memcpy(p, "+1", 3);
  bool ok = rpg_sql_translate(sql, &schema, &r);
  if (ok != (sqlstate == NULL) || (!ok && strcmp(r.sqlstate, sqlstate) != 0)) {
    fprintf(stderr, "sql: a chain of %d additions: got %s, want %s\n", n,
            ok ? "a translation" : r.sqlstate, sqlstate ? sqlstate : "a translation");
    failures++;
  }
  rpg_sql_free(&r);
  free(sql);
}

/* `sql` is a statement that changes something: it translates to `rayfall`
 * with command tag `tag`. */
static void does(const char *sql, const char *rayfall, const char *tag) {
  rpg_sql_t r;
  if (!rpg_sql_translate(sql, &schema, &r) || r.kind == RPG_ROWS ||
      strcmp(r.rayfall, rayfall) != 0 || strcmp(r.tag, tag) != 0) {
    fprintf(stderr, "sql: %s\n  got  %s  [%s]\n  want %s  [%s]\n", sql,
            r.error ? r.error : r.rayfall, r.tag, rayfall, tag);
    failures++;
  }
  rpg_sql_free(&r);
}

/* `sql` is a statement that changes something and answers with rows: it
 * translates to `rayfall`, names its columns `names`, with tag `tag`. */
static void returns(const char *sql, const char *rayfall, const char *names, const char *tag) {
  rpg_sql_t r;
  char got[256] = "";
  bool done = rpg_sql_translate(sql, &schema, &r) && r.rayfall != NULL;
  for (int i = 0; done && i < r.ncols; i++) {
    if (i)
      strcat(got, ",");
    strcat(got, r.names[i]);
  }
  if (!done || r.kind != RPG_ROWS || strcmp(r.rayfall, rayfall) != 0 ||
      strcmp(got, names) != 0 || strcmp(r.tag, tag) != 0) {
    fprintf(stderr, "sql: %s\n  got  %s  [%s] [%s]\n  want %s  [%s] [%s]\n", sql,
            done ? r.rayfall : r.error ? r.error : "no statement", got, r.tag, rayfall, names, tag);
    failures++;
  }
  rpg_sql_free(&r);
}

/* `sql`, which holds parameters, is described: `ptypes` and `types` are the
 * rayforce types of the parameters and of the result's columns. */
static void describes(const char *sql, const int8_t *ptypes, int nparams,
                      const int8_t *types, int ncols) {
  rpg_sql_t r;
  bool ok = rpg_sql_describe(sql, &schema, &r) && r.nparams == nparams &&
            r.ncols == ncols;
  for (int i = 0; ok && i < nparams; i++)
    ok = r.ptypes[i] == ptypes[i];
  for (int i = 0; ok && i < ncols; i++)
    ok = r.types[i] == types[i];
  if (!ok) {
    fprintf(stderr, "sql: %s: described wrongly: %s\n", sql, r.error ? r.error : "");
    failures++;
  }
  rpg_sql_free(&r);
}

/* `sql` with `params` in place of its parameters is `want`. */
static void binds(const char *sql, const rpg_param_t *params, int n,
                  const char *want) {
  rpg_sql_t r;
  char *got = rpg_sql_bind(sql, params, n, &r);
  if (got == NULL ? want != NULL : want == NULL || strcmp(got, want) != 0) {
    fprintf(stderr, "sql: %s\n  bound %s\n  want  %s\n", sql,
            got ? got : r.error, want ? want : "(an error)");
    failures++;
  }
  free(got);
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

/* `head`, `part` n times, `tail`. */
static const char *repeated(const char *head, const char *part, int n, const char *tail) {
  static char sql[600000];
  size_t at = (size_t)snprintf(sql, sizeof sql, "%s", head);
  for (int i = 0; i < n && at < sizeof sql; i++)
    at += (size_t)snprintf(sql + at, sizeof sql - at, "%s", part);
  if (at < sizeof sql)
    snprintf(sql + at, sizeof sql - at, "%s", tail);
  return sql;
}

int main(void) {
  ray_runtime_t *rt = ray_runtime_create(0, NULL);
  ray_t *t = ray_eval_str(
      "(set Trades (table [Sym Qty Px Day Ts Tm Ok] (list (as 'SYM [\"a\" \"b\"]) "
      "[10 20] [1.5 2.5] [2026.07.10 2026.07.11] [2026.07.10D09:30:00.000000000 "
      "2026.07.11D00:00:00.000000000] [09:30:00.000 10:00:00.000] [true false])))"
      "(set dup (table [Ab AB] (list [10 30] [1 2])))"
      "(set narrow (table [h i e u] (list (as 'I16 [1]) (as 'I32 [1]) (as 'F32 [1.5]) "
      "(as 'GUID [\"e49a3eb4-5a61-488a-a195-b430d0cce14c\"]))))");
  if (rt == NULL || t == NULL || RAY_IS_ERR(t)) {
    fprintf(stderr, "sql: no test table\n");
    return 1;
  }
  ray_release(t);

  ok("SELECT * FROM trades", "(select {from: Trades _c0: Sym _c1: Qty _c2: Px _c3: Day _c4: Ts _c5: Tm "
     "_c6: Ok})",
     "Sym,Qty,Px,Day,Ts,Tm,Ok");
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

  ok("SELECT sym FROM trades WHERE day > '2026-07-10' AND '2026-07-10 09:30' < ts "
     "AND ts = '2026-07-10T09:30:00.5' AND ts <> '2026-07-10' AND tm = '09:30' "
     "AND qty = '5' AND px < '1.50' AND ok = 'yes' AND sym = 'a'",
     "(select {from: Trades _c0: Sym where: (and (> Day 2026.07.10) (< "
     "2026.07.10D09:30:00.000000000 Ts) (== Ts 2026.07.10D09:30:00.500000000) "
     "(!= Ts 2026.07.10D00:00:00.000000000) (== Tm 09:30:00.000) (== Qty 5) "
     "(< Px 1.5) (== Ok true) (== Sym \"a\"))})",
     "Sym");
  ok("SELECT px / 2, qty / 2.0, 1 / px FROM trades",
     "(select {from: Trades _c0: (/ Px 2) _c1: (/ Qty 2.0) _c2: (/ 1 Px)})",
     "?column?,?column?,?column?");

  ok("SELECT sym, qty * 2 FROM trades ORDER BY qty * 2 DESC",
     "(select {from: Trades _c0: Sym _c1: (* Qty 2) desc: _c1})", "Sym,?column?");
  ok("SELECT DISTINCT sym, ok FROM trades ORDER BY 1 LIMIT 3",
     "(select {from: (distinct (select {from: Trades _c0: Sym _c1: Ok})) asc: "
     "_c0 take: 3})",
     "Sym,Ok");
  ok("SELECT count(*), sum(qty), avg(px) AS a, min(day), max(ts), "
     "count(DISTINCT sym) FROM trades WHERE qty > 5",
     "(select {from: (select {from: Trades _a0: (count Sym) _a1: (sum Qty) _a2: "
     "(avg Px) _a3: (min Day) _a4: (max Ts) _a5: (count (distinct Sym)) where: "
     "(> Qty 5)}) _c0: _a0 _c1: _a1 _c2: _a2 _c3: _a3 _c4: _a4 _c5: _a5})",
     "count,sum,a,min,max,count");
  ok("SELECT sum(qty) + 1, sym, sum(qty) FROM trades GROUP BY sym "
     "HAVING sum(qty) > 10 AND count(*) > 0 ORDER BY sum(qty) DESC, sym LIMIT 2",
     "(select {from: (select {from: Trades by: {_g0: Sym} _a0: (sum Qty) _a1: "
     "(count Sym)}) _c0: (+ _a0 1) _c1: _g0 _c2: _a0 where: (and (> _a0 10) (> "
     "_a1 0)) desc: _c2 asc: _c1 take: 2})",
     "?column?,Sym,sum");
  ok("SELECT ok, qty * 2 AS d, count(*) FROM trades GROUP BY 1, d ORDER BY 3",
     "(select {from: (select {from: Trades by: {_g0: Ok _g1: (* Qty 2)} _a0: "
     "(count Sym)}) _c0: _g0 _c1: _g1 _c2: _a0 asc: _c2})",
     "Ok,d,count");
  ok("SELECT sym FROM trades GROUP BY sym",
     "(select {from: (select {from: Trades by: {_g0: Sym}}) _c0: _g0})", "Sym");

  bad("SELECT sym, qty, count(*) FROM trades GROUP BY sym", "42803", "\"Qty\" must");
  bad("SELECT sym FROM trades WHERE sum(qty) > 1", "42803", "not allowed here");
  bad("SELECT sum(count(*)) FROM trades", "42803", "not allowed here");
  bad("SELECT sym FROM trades GROUP BY 3", "42P10", "GROUP BY position 3");
  ok("SELECT sym FROM trades GROUP BY sym, ok ORDER BY max(px) DESC, ok",
     "(select {from: (select {from: Trades by: {_g0: Sym _g1: Ok} _a0: (max "
     "Px)}) _c0: _g0 desc: _a0 asc: _g1})",
     "Sym");
  bad("SELECT sym FROM trades GROUP BY sym ORDER BY max(px) + 1", "0A000",
      "not in the select list");
  bad("SELECT DISTINCT sym FROM trades GROUP BY sym ORDER BY max(px)", "0A000",
      "not in the select list");
  bad("SELECT sum(qty) OVER () FROM trades", "0A000", "window function");
  bad("SELECT sum(qty) FILTER (WHERE ok) FROM trades", "0A000", "aggregate form");
  bad("SELECT *, count(*) FROM trades", "0A000", "* in a grouped");
  ok("SELECT sym FROM trades WHERE sym LIKE 'a\\%_*%' AND sym NOT ILIKE 'B%' "
     "AND qty IN (1, 2) AND sym NOT IN ('a', sym) AND px BETWEEN 1 AND 2.5",
     "(select {from: Trades _c0: Sym where: (and (like Sym \"a%?[*]*\") (not "
     "(like (lower Sym) (lower \"B*\"))) (in Qty [1 2]) (not (or (== Sym \"a\") (== Sym "
     "Sym))) (and (>= Px 1) (<= Px 2.5)))})",
     "Sym");
  ok("SELECT CASE WHEN qty > 10 THEN 'big' ELSE 'small' END, CASE ok WHEN true "
     "THEN qty END, coalesce(qty, 0), nullif(qty, 10), CAST(px AS int), "
     "qty::float8, '2026-07-10'::date, sym || '!' FROM trades",
     "(select {from: Trades _c0: (if (> Qty 10) \"big\" \"small\") _c1: (if "
     "(== Ok true) Qty 0Nl) _c2: (if (nil? Qty) 0 Qty) _c3: (if (== Qty 10) 0Nl "
     "Qty) _c4: ((fn [_x] (if (or (> (max _x) 2147483647) (and (not (nil? (min _x))) (< (min _x) "
     "-2147483648))) (raise \"[22003] integer out of range\") (as 'I32 _x))) (if (== (- Px (floor Px)) 0.5) (* 2 "
     "(round (/ Px 2))) (round Px))) _c5: (as 'F64 Qty) _c6: 2026.07.10 _c7: (concat Sym "
     "\"!\")})",
     "case,case,coalesce,nullif,Px,Qty,date,?column?");
  ok("SELECT qty, qty FROM trades ORDER BY qty",
     "(select {from: Trades _c0: Qty _c1: Qty asc: _c0})", "Qty,Qty");
  bad("SELECT qty, qty::int4 FROM trades ORDER BY qty", "42702", "ambiguous");
  bad("SELECT qty, px AS qty FROM trades ORDER BY qty", "42702", "ambiguous");
  ok("SELECT sym FROM trades WHERE day = '2026-07-10 +02' AND ts > '2026-07-10 "
     "09:30:00+05:30' AND ts < '2026-07-11T00:00:00.5Z' AND ts <> '2026-07-10 -03'",
     "(select {from: Trades _c0: Sym where: (and (== Day 2026.07.10) (> Ts "
     "2026.07.10D09:30:00.000000000) (< Ts 2026.07.11D00:00:00.500000000) (!= Ts "
     "2026.07.10D00:00:00.000000000))})",
     "Sym");
  bad("SELECT sym FROM trades WHERE day = '2026-07-10 +2'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE day = 'tomorrow'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE day = '2026-13-01'", "22007", "type date");
  /* A day its month does not have is no day of the next. */
  bad("SELECT sym FROM trades WHERE day = '2024-02-31'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE day = '2023-02-29'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE day = '2026-04-31'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE ts = '2100-02-29 10:00'", "22007", "timestamp");
  /* There is no year 0, and a timestamp is within 292 years of 2000. */
  bad("SELECT sym FROM trades WHERE day = '0000-06-01'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE ts = '1600-01-01 00:00'", "22008", "out of range");
  bad("SELECT sym FROM trades WHERE ts = '2292-04-11 00:00'", "22008", "out of range");
  bad("SELECT sym FROM trades WHERE ts = '1707-09-22 23:00'", "22008", "out of range");
  ok("SELECT sym FROM trades WHERE ts = '2292-04-10 23:00' OR ts = '1707-09-23'",
     "(select {from: Trades _c0: Sym where: (or (== Ts 2292.04.10D23:00:00.000000000) (== Ts "
     "1707.09.23D00:00:00.000000000))})",
     "Sym");
  ok("SELECT sym FROM trades WHERE day = '2024-02-29'",
     "(select {from: Trades _c0: Sym where: (== Day 2024.02.29)})", "Sym");
  bad("SELECT sym FROM trades WHERE ts = '2026-07-10 25:00'", "22007", "timestamp");
  bad("SELECT sym FROM trades WHERE qty = '1.5'", "22P02", "type integer");
  bad("SELECT sym FROM trades WHERE px = 'x'", "22P02", "double precision");
  bad("SELECT sym FROM trades WHERE ok = 'maybe'", "22P02", "type boolean");
  ok("SELECT qty / 2, qty % 3 FROM trades",
     "(select {from: Trades _c0: (+ (div Qty 2) (as 'I64 (and (!= (% Qty 2) 0) "
     "(!= (< Qty 0) (< 2 0))))) _c1: (- (% Qty 3) (* 3 (as 'I64 (and (!= (% Qty "
     "3) 0) (!= (< Qty 0) (< 3 0))))))})",
     "?column?,?column?");
  bad("SELECT px % 2 FROM trades", "0A000", "operator % on these types");
  bad("SELECT sym / 2 FROM trades", "0A000", "operator / on these types");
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
  bad("SELECT DISTINCT sym FROM trades ORDER BY qty", "0A000", "ORDER BY an expr");
  ok("SELECT sym FROM trades OFFSET 2", "(select {from: Trades _c0: Sym take: [2 2147483647]})", "Sym");
  ok("SELECT sym FROM trades OFFSET 0", "(select {from: Trades _c0: Sym})", "Sym");
  bad("SELECT sym FROM trades LIMIT qty", "0A000", "LIMIT takes");
  ok("SELECT 1, 'a' AS s", "(select {from: (table [_] (list [0])) _c0: 1 _c1: \"a\"})",
     "?column?,s");
  bad("SELECT *", "42601", "no tables");
  bad("SELECT md5(sym) FROM trades", "0A000", "function md5");
  bad("SELECT length(sym) FROM trades", "0A000", "function length");
  bad("SELECT upper(sym, sym) FROM trades", "0A000", "function upper");
  ok("SELECT NULL FROM trades", "(select {from: Trades _c0: \"\"})", "?column?");
  bad("SELECT sym FROM trades WHERE sym LIKE sym", "0A000", "not a constant");
  bad("SELECT qty::numeric FROM trades", "0A000", "this type");
  bad("SELECT day::text FROM trades", "0A000", "this conversion");
  bad("SELECT sym || qty FROM trades", "0A000", "not text");
  bad("SELECT ok IS UNKNOWN FROM trades", "0A000", "IS UNKNOWN");
  ok("SELECT h FROM narrow WHERE u IN ('e49a3eb4-5a61-488a-a195-b430d0cce14c', "
     "'00000000-0000-0000-0000-000000000001') AND u NOT IN ('00000000-0000-0000-0000-000000000002')",
     "(select {from: narrow _c0: h where: (and (in u (as 'GUID "
     "[\"e49a3eb4-5a61-488a-a195-b430d0cce14c\" \"00000000-0000-0000-0000-000000000001\"])) "
     "(not (in u (as 'GUID [\"00000000-0000-0000-0000-000000000002\"]))))})",
     "h");
  bad("SELECT DISTINCT ON (sym) sym FROM trades", "0A000", "DISTINCT ON");
  bad("SELECT * FROM trades, dup", "0A000", "CROSS JOIN");
  bad("SELECT * FROM trades, dup, dup d2 WHERE trades.qty = dup.k", "0A000",
      "more than two items");
  bad("SELECT * FROM trades JOIN dup ON true", "0A000", "no equality");
  bad("SELECT * FROM trades CROSS JOIN dup", "0A000", "CROSS JOIN");
  bad("SELECT * FROM trades a JOIN trades b USING (sym)", "0A000", "USING");
  bad("SELECT * FROM trades a LEFT JOIN trades b ON a.qty = b.qty AND a.px > 1",
      "0A000", "outer join");
  bad("SELECT qty FROM trades a JOIN trades b ON a.qty = b.qty", "42702",
      "ambiguous");
  bad("SELECT a.qty FROM trades a JOIN trades b ON a.qty = c.qty", "42P01",
      "\"c\"");
  bad("SELECT x.sym FROM trades", "42P01", "\"x\"");
  bad("SELECT nope FROM (SELECT sym FROM trades) s", "42703", "\"nope\"");
  bad("WITH RECURSIVE r AS (SELECT 1) SELECT * FROM r", "0A000", "RECURSIVE");

  ok("SELECT b.qty, a.* FROM dup a JOIN trades b ON a.\"Ab\" = b.qty AND b.px > 1 "
     "ORDER BY b.px",
     "(select {from: (select {from: (inner-join [_j0_0] (select {from: dup _j0_0: "
     "Ab _s1_0: Ab _s1_1: AB}) (select {from: Trades _j0_0: Qty _s2_0: Sym _s2_1: "
     "Qty _s2_2: Px _s2_3: Day _s2_4: Ts _s2_5: Tm _s2_6: Ok})) where: (> _s2_2 "
     "1)}) _c0: _s2_1 _c1: _s1_0 _c2: _s1_1 asc: _s2_2})",
     "Qty,Ab,AB");
  ok("SELECT a.sym, c.px FROM trades a RIGHT JOIN trades b ON b.qty = a.qty "
     "FULL JOIN trades c ON c.sym = a.sym AND c.px = b.qty",
     "(select {from: (full-join [_j0_0 _j0_1] (select {from: (left-join [_j1_0] "
     "(select {from: Trades _j1_0: Qty _s3_0: Sym _s3_1: Qty _s3_2: Px _s3_3: Day "
     "_s3_4: Ts _s3_5: Tm _s3_6: Ok}) (select {from: Trades _j1_0: Qty _s2_0: Sym "
     "_s2_1: Qty _s2_2: Px _s2_3: Day _s2_4: Ts _s2_5: Tm _s2_6: Ok})) _j0_0: "
     "_s2_0 _j0_1: (as 'F64 _s3_1) _s2_0: _s2_0 _s2_1: _s2_1 _s2_2: _s2_2 _s2_3: "
     "_s2_3 _s2_4: _s2_4 _s2_5: _s2_5 _s2_6: _s2_6 _s3_0: _s3_0 _s3_1: _s3_1 "
     "_s3_2: _s3_2 _s3_3: _s3_3 _s3_4: _s3_4 _s3_5: _s3_5 _s3_6: _s3_6}) (select "
     "{from: Trades _j0_0: Sym _j0_1: Px _s4_0: Sym _s4_1: Qty _s4_2: Px _s4_3: "
     "Day _s4_4: Ts _s4_5: Tm _s4_6: Ok})) _c0: _s2_0 _c1: _s4_2})",
     "Sym,Px");
  ok("SELECT s.q + 1, s.* FROM (SELECT qty AS q, sym FROM trades WHERE ok) s "
     "WHERE q > 5 ORDER BY sym",
     "(select {from: (xcol (select {from: Trades _c0: Qty _c1: Sym where: Ok}) [_s0 _s1]) "
     "_c0: (+ _s0 1) _c1: _s0 _c2: _s1 where: (> _s0 5) asc: _c2})",
     "?column?,q,Sym");
  ok("WITH big AS (SELECT sym, sum(qty) AS total FROM trades GROUP BY sym) "
     "SELECT t.sym, big.total FROM trades t JOIN big ON big.sym = t.sym",
     "(select {from: (inner-join [_j1_0] (select {from: Trades _j1_0: Sym _s2_0: "
     "Sym _s2_1: Qty _s2_2: Px _s2_3: Day _s2_4: Ts _s2_5: Tm _s2_6: Ok}) (select "
     "{from: (xcol (select {from: (select {from: Trades by: {_g0: Sym} _a0: (sum "
     "Qty)}) _c0: _g0 _c1: _a0}) [_s0 _s1]) _j1_0: _s0 _s3_0: _s0 _s3_1: _s1})) _c0: _s2_0 "
     "_c1: _s3_1})",
     "Sym,total");
  does("CREATE TABLE t2 (a int, b text, c float8, d timestamp, e bool)",
       "(if (in 't2 (key (env 0))) (raise \"[42710] \\\"t2\\\" is already a name in rayforce, and "
       "not of a table\") (do (set t2 (table [a b c d e] (list (as 'I32 []) (as 'STR []) "
       "(as 'F64 []) (as 'TIMESTAMP []) (as 'B8 [])))) 0))",
       "CREATE TABLE");
  does("CREATE TABLE IF NOT EXISTS \"Trades\" (a int)", "0", "CREATE TABLE");
  /* Tables are made in public alone. */
  bad("CREATE TABLE foo.bar (a int)", "3F000", "foo");
  bad("CREATE TABLE pg_catalog.zz (a int)", "42501", "pg_catalog");
  does("CREATE TABLE IF NOT EXISTS public.\"Trades\" (a int)", "0", "CREATE TABLE");
  does("DROP TABLE IF EXISTS trades, nope", "(do (del Trades) 0)", "DROP TABLE");
  does("INSERT INTO dup VALUES (1, 2), (-3, NULL)",
       "(do (insert 'dup (list (as 'I64 [1 -3]) (as 'I64 [2 0Nl]))) 0)",
       "INSERT 0 2");
  does("INSERT INTO trades (day, sym, ok) VALUES ('2026-07-10', 'a', true)",
       "(do (insert 'Trades (list (as 'SYM [\"a\"]) (as 'I64 [0Nl]) (as 'F64 "
       "[0Nl]) (as 'DATE [2026.07.10]) (as 'TIMESTAMP [0Nl]) (as 'TIME [0Nl]) (as "
       "'B8 [true]))) 0)",
       "INSERT 0 1");
  does("UPDATE trades SET qty = qty + 1, px = 2, sym = 'z' WHERE qty > 5",
       "(first (list (count (select {from: Trades where: (> Qty 5)})) (update {Qty: "
       "(+ Qty 1) Px: (as 'F64 2) Sym: \"z\" from: 'Trades where: (> Qty 5)})))",
       "UPDATE");
  does("DELETE FROM trades WHERE ok",
       "(first (list (count (select {from: Trades where: Ok})) (delete {from: 'Trades "
       "where: Ok})))",
       "DELETE");
  does("DELETE FROM trades",
       "(first (list (count Trades) (set Trades (take Trades 0))))", "DELETE");

  does("DEALLOCATE ALL", "0", "DEALLOCATE ALL");
  does("DEALLOCATE s1", "0", "DEALLOCATE");
  bad("CREATE TABLE \"Trades\" (a int)", "42P07", "already exists");
  bad("CREATE TABLE t2 (a int PRIMARY KEY)", "0A000", "constraint or default");
  bad("CREATE TABLE t2 (a int DEFAULT 1)", "0A000", "constraint or default");
  bad("CREATE TABLE t2 (a serial)", "0A000", "type of column \"a\"");
  bad("CREATE TABLE t2 (a numeric(10,2))", "0A000", "type of column \"a\"");
  bad("CREATE TABLE t2 (a int, UNIQUE (a))", "0A000", "table constraint");
  bad("CREATE TEMP TABLE t2 (a int)", "0A000", "temporary");
  bad("CREATE TABLE \"my table\" (a int)", "0A000", "name \"my table\"");
  /* SET and RESET are taken where they change nothing in an answer. */
  does("SET application_name = 'a client'", "0", "SET");
  does("SET extra_float_digits TO 3", "0", "SET");
  does("SET client_encoding = 'utf8'", "0", "SET");
  does("SET DateStyle = ISO, MDY", "0", "SET");
  does("SET search_path = public", "0", "SET");
  does("RESET timezone", "0", "RESET");
  does("RESET ALL", "0", "RESET");
  bad("SET TIME ZONE 'Europe/Kyiv'", "0A000", "timezone cannot be set to anything but UTC");
  bad("SET client_encoding = 'LATIN1'", "0A000", "anything but UTF8");
  bad("SET statement_timeout = 5", "42704", "statement_timeout");
  /* An isolation level is taken or refused in SET as it is in BEGIN. */
  does("SET TRANSACTION ISOLATION LEVEL READ UNCOMMITTED", "0", "SET");
  does("SET TRANSACTION ISOLATION LEVEL READ COMMITTED", "0", "SET");
  does("SET SESSION CHARACTERISTICS AS TRANSACTION ISOLATION LEVEL READ COMMITTED", "0", "SET");
  does("SET transaction_isolation = 'read committed'", "0", "SET");
  does("SET default_transaction_isolation TO 'read uncommitted'", "0", "SET");
  does("RESET transaction_isolation", "0", "RESET");
  does("SET default_transaction_isolation TO DEFAULT", "0", "SET");
  bad("SET SESSION CHARACTERISTICS AS TRANSACTION ISOLATION LEVEL SERIALIZABLE", "0A000",
      "the isolation level SERIALIZABLE is not supported");
  bad("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ", "0A000",
      "the isolation level REPEATABLE READ is not supported");
  bad("SET transaction_isolation = 'serializable'", "0A000",
      "the isolation level SERIALIZABLE is not supported");
  bad("SET default_transaction_isolation TO 'repeatable read'", "0A000",
      "the isolation level REPEATABLE READ is not supported");
  bad("SET transaction_isolation = 'snapshot'", "22023",
      "invalid value for parameter \"transaction_isolation\": \"snapshot\"");
  /* Of several settings, every one is looked at, whichever comes first. */
  bad("SET TRANSACTION ISOLATION LEVEL READ COMMITTED, ISOLATION LEVEL SERIALIZABLE", "0A000",
      "the isolation level SERIALIZABLE is not supported");
  bad("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ, ISOLATION LEVEL READ COMMITTED",
      "0A000", "the isolation level REPEATABLE READ is not supported");
  bad("SET TRANSACTION ISOLATION LEVEL READ COMMITTED, READ ONLY", "0A000", "this SET form");
  bad("SET TRANSACTION READ ONLY, ISOLATION LEVEL SERIALIZABLE", "0A000", "this SET form");
  bad("SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY", "0A000", "this SET form");
  ok("SELECT current_catalog, current_schema",
     "(select {from: (table [_] (list [0])) _c0: \"rayforce\" _c1: \"public\"})",
     "current_catalog,current_schema");
  /* One role owns everything, and whoever has connected is it. */
  ok("SELECT current_user, session_user, user, current_role",
     "(select {from: (table [_] (list [0])) _c0: \"rayforce\" _c1: \"rayforce\" "
     "_c2: \"rayforce\" _c3: \"rayforce\"})",
     "current_user,session_user,user,current_role");
  /* The time it is, by rayforce's clock in UTC. */
  ok("SELECT now(), current_date, localtime, current_timestamp(3)",
     "((fn [_clk] (select {from: (table [_] (list [0])) _c0: _clk _c1: (as 'DATE _clk) _c2: "
     "(as 'TIME _clk) _c3: _clk})) (.time.utc))",
     "now,current_date,localtime,current_timestamp");
  /* date_trunc: a date is the timestamp of its midnight. */
  ok("SELECT date_trunc('month', ts), date_trunc('WEEK', day) FROM trades",
     "((fn [_q0 _q1] (select {from: Trades _c0: (trunc _q0 Ts) _c1: (trunc _q1 (as 'TIMESTAMP "
     "Day))})) 'month 'week)",
     "date_trunc,date_trunc");
  bad("SELECT date_trunc('decade', ts) FROM trades", "0A000", "date_trunc to \"decade\"");
  bad("SELECT date_trunc('day', qty) FROM trades", "0A000", "no date, time or timestamp");
  /* extract, and date_part which is the same: double precision. Sunday is
   * day 0 of the week; seconds have their fraction. */
  ok("SELECT extract(year FROM day), date_part('dow', ts), extract(second FROM ts), "
     "extract(epoch FROM tm), extract(quarter FROM day), extract(epoch FROM ts) FROM trades",
     "(select {from: Trades _c0: (as 'F64 (yyyy Day)) _c1: (as 'F64 (% (dow Ts) 7)) _c2: (/ "
     "(as 'F64 (div (% (as 'I64 Ts) 60000000000) 1000)) 1e6) _c3: (/ (as 'F64 (as 'I64 Tm)) 1000.0) "
     "_c4: (as 'F64 (+ 1 (div (- (mm Day) 1) 3))) _c5: (+ (/ (as 'F64 (div (as 'I64 Ts) "
     "1000)) 1e6) 946684800)})",
     "extract,date_part,extract,extract,extract,extract");
  bad("SELECT extract(year FROM tm) FROM trades", "0A000", "extract of \"year\"");
  bad("SELECT extract(century FROM ts) FROM trades", "0A000", "extract of \"century\"");
  /* An interval is so many nanoseconds. A time moved by one goes round
   * midnight; what is added to a timestamp and has no type is one. */
  ok("SELECT ts + interval '1 day 02:03:04.5', day - interval '1 week', tm + interval '90 min', "
     "interval '1 h' * 2, interval '1 h' / 4, ts + '3 hours ago' FROM trades",
     "(select {from: Trades _c0: (+ Ts (as 'TIMESPAN 93784500000000)) _c1: (- Day (as "
     "'TIMESPAN 604800000000000)) _c2: (as 'TIME (% (+ (as 'I64 Tm) (div (as 'I64 (as 'TIMESPAN "
     "5400000000000)) 1000000)) 86400000)) _c3: (as 'TIMESPAN (as 'I64 (* (as 'TIMESPAN 3600000000000) "
     "2))) _c4: (as 'TIMESPAN (as 'I64 (/ (as 'TIMESPAN 3600000000000) 4))) _c5: (+ Ts (as "
     "'TIMESPAN -10800000000000))})",
     "?column?,?column?,?column?,?column?,?column?,?column?");
  ok("SELECT interval '-1.5 h', interval '1:02', interval '-0:00:01.5', interval '1 d 1 us', "
     "interval '.5'",
     "(select {from: (table [_] (list [0])) _c0: (as 'TIMESPAN -5400000000000) _c1: (as "
     "'TIMESPAN 3720000000000) _c2: (as 'TIMESPAN -1500000000) _c3: (as 'TIMESPAN "
     "86400000001000) _c4: (as 'TIMESPAN 500000000)})",
     "interval,interval,interval,interval,interval");
  bad("SELECT interval '1 month'", "0A000", "an interval of months or years");
  bad("SELECT interval 'soon'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '1.5e3'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '1 2'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '1.x hours'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '.'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '1:02:.5'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '9999999999 weeks'", "22007", "invalid input syntax for type interval");
  bad("SELECT interval '1' day", "0A000", "an interval of named fields");
  ok("SELECT to_timestamp(qty), ts::time, day::timestamp FROM trades",
     "(select {from: Trades _c0: (as 'TIMESTAMP (as 'I64 (* (- Qty 946684800) 1000000000))) "
     "_c1: (as 'TIME Ts) _c2: (as 'TIMESTAMP Day)})",
     "to_timestamp,Ts,Day");
  describes("SELECT now(), current_date, localtime, date_trunc('day', day), extract(dow FROM "
            "day), ts - interval '1 h', day + interval '1 h', tm - interval '1 h', interval "
            "'1 h' / 2, to_timestamp(0), date_trunc('hour', $1), ts + $2, now() - $3 FROM trades",
            (int8_t[]){RAY_TIMESTAMP, RAY_TIMESPAN, RAY_TIMESTAMP}, 3,
            (int8_t[]){RAY_TIMESTAMP, RAY_DATE, RAY_TIME, RAY_TIMESTAMP, RAY_F64, RAY_TIMESTAMP,
                       RAY_TIMESTAMP, RAY_TIME, RAY_TIMESPAN, RAY_TIMESTAMP, RAY_TIMESTAMP,
                       RAY_TIMESTAMP, RAY_TIMESPAN},
            13);
  /* A subquery in an expression is run once, before the query, and given
   * to it under a name: a select would take its quoted names for columns. */
  ok("SELECT sym FROM trades WHERE qty IN (SELECT qty FROM trades WHERE ok)",
     "((fn [_q0] (select {from: Trades _c0: Sym where: (in Qty _q0)})) (at (select {from: "
     "Trades _c0: Qty where: Ok}) '_c0))",
     "Sym");
  ok("SELECT sym FROM trades WHERE qty NOT IN (SELECT qty FROM trades) AND EXISTS (SELECT 1 "
     "FROM trades WHERE qty > 5)",
     "((fn [_q0 _q1] (select {from: Trades _c0: Sym where: (and (not (in Qty _q0)) _q1)})) (at "
     "(select {from: Trades _c0: Qty}) '_c0) (> (count (select {from: Trades _c0: 1 where: (> "
     "Qty 5)})) 0))",
     "Sym");
  /* One for its value: NULL of no rows, refused of more than one. */
  ok("SELECT sym FROM trades WHERE px > (SELECT avg(px) FROM trades)",
     "((fn [_q0] (select {from: Trades _c0: Sym where: (> Px _q0)})) (as 'F64 ((fn [_x] (if (> "
     "(count _x) 1) (raise \"[21000] more than one row returned by a subquery used as an "
     "expression\") (first _x))) (at (select {from: (select {from: Trades _a0: (avg Px)}) _c0: "
     "_a0}) '_c0))))",
     "Sym");
  /* The same subquery twice is run once; one inside another stands by itself. */
  ok("SELECT sym FROM trades WHERE qty IN (SELECT qty FROM trades) OR qty + 1 IN (SELECT qty "
     "FROM trades)",
     "((fn [_q0] (select {from: Trades _c0: Sym where: (or (in Qty _q0) (in (+ Qty 1) _q0))})) "
     "(at (select {from: Trades _c0: Qty}) '_c0))",
     "Sym");
  ok("SELECT sym FROM trades WHERE qty IN (SELECT qty FROM trades WHERE px IN (SELECT px FROM "
     "trades))",
     "((fn [_q0] (select {from: Trades _c0: Sym where: (in Qty _q0)})) (at ((fn [_q0] (select "
     "{from: Trades _c0: Qty where: (in Px _q0)})) (at (select {from: Trades _c0: Px}) '_c0)) "
     "'_c0))",
     "Sym");
  /* EXISTS that names a column of the query around it by one equality is
   * that column IN the subquery; LIMIT 1 takes nothing from it. */
  ok("SELECT sym FROM trades t WHERE NOT EXISTS (SELECT 1 FROM trades u WHERE u.qty = t.qty AND "
     "u.ok LIMIT 1)",
     "((fn [_q0] (select {from: Trades _c0: Sym where: (not (in Qty _q0))})) (at (select {from: "
     "Trades _c0: Qty where: Ok}) '_c0))",
     "Sym");
  /* Text of rayforce's two kinds is compared as text. */
  ok("SELECT sym FROM trades WHERE sym IN (SELECT 'a')",
     "((fn [_q0] (select {from: Trades _c0: Sym where: (in (as 'STR Sym) _q0)})) (at (select "
     "{from: (table [_] (list [0])) _c0: \"a\"}) '_c0))",
     "Sym");
  does("DELETE FROM trades WHERE qty IN (SELECT qty FROM trades WHERE ok)",
       "((fn [_q0] (first (list (count (select {from: Trades where: (in Qty _q0)})) (delete "
       "{from: 'Trades where: (in Qty _q0)})))) (at (select {from: Trades _c0: Qty where: "
       "Ok}) '_c0))",
       "DELETE");
  describes("SELECT (SELECT max(px) FROM trades), (SELECT sym FROM trades WHERE qty = $1), "
            "qty IN (SELECT qty FROM trades WHERE px > $2), EXISTS (SELECT 1 FROM trades) FROM "
            "trades WHERE day > (SELECT min(day) FROM trades WHERE ts < $3)",
            (int8_t[]){RAY_I64, RAY_F64, RAY_TIMESTAMP}, 3,
            (int8_t[]){RAY_F64, RAY_SYM, RAY_BOOL, RAY_BOOL}, 4);
  bad("SELECT sym FROM trades WHERE qty = (SELECT qty, px FROM trades)", "42601",
      "subquery must return only one column");
  bad("SELECT sym FROM trades WHERE qty IN (SELECT qty, px FROM trades)", "42601",
      "subquery has too many columns");
  bad("SELECT sym FROM trades WHERE (qty, px) IN (SELECT qty, px FROM trades)", "0A000",
      "this subquery");
  bad("SELECT sym FROM trades WHERE qty > ALL (SELECT qty FROM trades)", "0A000", "this subquery");
  bad("SELECT sym FROM trades WHERE qty < ANY (SELECT qty FROM trades)", "0A000", "this subquery");
  bad("SELECT sym FROM trades WHERE day IN (SELECT qty FROM trades)", "0A000",
      "IN of a subquery of another type");
  bad("SELECT sym FROM trades WHERE qty IN (WITH w AS (SELECT 1) SELECT * FROM w)", "0A000",
      "WITH in a subquery");
  bad("SELECT sym FROM trades WHERE qty IN (SELECT nope FROM trades)", "42703",
      "column \"nope\" does not exist");
  /* Columns of the query around it, each held equal to one of the
   * subquery's own: the subquery is grouped by those and joined on. */
  ok("SELECT sym, (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym) FROM trades t",
     "((fn [_q0] (select {from: (left-join [_e5_0] (update {from: Trades _e5_0: Sym}) (select "
     "{from: _q0 _e5_0: _c0 _d5_v: _c1})) _c0: Sym _c1: _d5_v})) (select {from: (select {from: "
     "Trades by: {_g0: Sym} _a0: (max Px) where: (not (nil? Sym))}) _c0: _g0 _c1: _a0}))",
     "Sym,max");
  ok("SELECT sym FROM trades t WHERE EXISTS (SELECT 1 FROM trades u WHERE u.sym = t.sym AND "
     "u.qty = t.qty)",
     "((fn [_q0] (select {from: (left-join [_e11_0 _e11_1] (update {from: Trades _e11_0: Sym "
     "_e11_1: Qty}) (select {from: _q0 _e11_0: _c0 _e11_1: _c1 _d11_v: _c2})) _c0: Sym where: "
     "(not (nil? _d11_v))})) (select {from: (select {from: Trades by: {_g0: Sym _g1: Qty} _a0: "
     "(count Sym) where: (and (not (nil? Sym)) (not (nil? Qty)))}) _c0: _g0 _c1: _g1 _c2: "
     "_a0}))",
     "Sym");
  /* One value for each row: two rows of the subquery for one key are refused. */
  ok("SELECT sym, (SELECT u.px FROM trades u WHERE u.qty = t.qty) FROM trades t",
     "((fn [_q0] (select {from: (left-join [_e5_0] (update {from: Trades _e5_0: Qty}) (select "
     "{from: _q0 _e5_0: _c0 _d5_v: _c1})) _c0: Sym _c1: _d5_v})) ((fn [_r] (if (> (max (at _r "
     "'_c2)) 1) (raise \"[21000] more than one row returned by a subquery used as an "
     "expression\") _r)) (select {from: (select {from: Trades by: {_g0: Qty} _a0: (min Px) _a1: "
     "(count Sym) where: (not (nil? Qty))}) _c0: _g0 _c1: _a0 _c2: _a1})))",
     "Sym,px");
  describes("SELECT (SELECT count(*) FROM trades u WHERE u.sym = t.sym AND u.qty > $1), (SELECT "
            "u.day FROM trades u WHERE u.qty = t.qty) FROM trades t WHERE EXISTS (SELECT 1 FROM "
            "trades u WHERE u.sym = t.sym AND u.px = t.px AND u.ts < $2)",
            (int8_t[]){RAY_I64, RAY_TIMESTAMP}, 2, (int8_t[]){RAY_I64, RAY_DATE}, 2);
  /* Where it is held equal to nothing, or stands where no join can be added. */
  bad("SELECT sym FROM trades t WHERE EXISTS (SELECT count(*) + 1 FROM trades u WHERE u.sym = "
      "t.sym)",
      "42P01", "as equal to one of its own, in its WHERE");
  bad("SELECT ts::timestamp(0) FROM trades", "0A000", "rounded to fewer digits");
  /* LIMIT 2 of a subquery asked for its value leaves the check of one row. */
  ok("SELECT sym, (SELECT u.px FROM trades u WHERE u.qty = t.qty LIMIT 2) FROM trades t",
     "((fn [_q0] (select {from: (left-join [_e5_0] (update {from: Trades _e5_0: Qty}) (select "
     "{from: _q0 _e5_0: _c0 _d5_v: _c1})) _c0: Sym _c1: _d5_v})) ((fn [_r] (if (> (max (at _r "
     "'_c2)) 1) (raise \"[21000] more than one row returned by a subquery used as an "
     "expression\") _r)) (select {from: (select {from: Trades by: {_g0: Qty} _a0: (min Px) _a1: "
     "(count Sym) where: (not (nil? Qty))}) _c0: _g0 _c1: _a0 _c2: _a1})))",
     "Sym,px");
  describes("SELECT ts - $1, day - $2, ts - '2026-01-01', ts::timestamp(6), tm::time(3) FROM "
            "trades",
            (int8_t[]){RAY_TIMESTAMP, RAY_DATE}, 2,
            (int8_t[]){RAY_TIMESPAN, RAY_I32, RAY_TIMESPAN, RAY_TIMESTAMP, RAY_TIME}, 5);
  bad("SELECT sym FROM trades t WHERE EXISTS (SELECT count(*) FROM trades u WHERE u.sym = t.sym)",
      "42P01", "as equal to one of its own, in its WHERE");
  bad("SELECT sym FROM trades t WHERE EXISTS (SELECT 1 FROM trades u WHERE u.qty > t.qty)",
      "42P01", "as equal to one of its own, in its WHERE");
  bad("SELECT sym, (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym AND u.qty > t.qty) FROM "
      "trades t",
      "42P01", "as equal to one of its own, in its WHERE");
  bad("SELECT sym, (SELECT max(u.px) + 1 FROM trades u WHERE u.sym = t.sym) FROM trades t",
      "42P01", "as equal to one of its own, in its WHERE");
  bad("SELECT sym, count(*), (SELECT max(u.px) FROM trades u WHERE u.sym = t.sym) FROM trades t "
      "GROUP BY sym",
      "42P01", "as equal to one of its own, in its WHERE");
  bad("UPDATE trades t SET qty = (SELECT max(u.qty) FROM trades u WHERE u.sym = t.sym)", "42P01",
      "as equal to one of its own, in its WHERE");
  bad("SELECT (SELECT (SELECT (SELECT (SELECT (SELECT (SELECT (SELECT (SELECT (SELECT "
      "1)))))))))",
      "54001", "nested too deep");
  /* UNION ALL: the rows of both, sorted and cut as one. */
  ok("SELECT sym, qty FROM trades WHERE ok UNION ALL SELECT sym, qty FROM trades "
     "ORDER BY qty DESC, 1 LIMIT 3",
     "(select {from: (union-all (select {from: Trades _c0: Sym _c1: Qty where: Ok}) "
     "(select {from: Trades _c0: Sym _c1: Qty})) desc: _c1 asc: _c0 take: 3})",
     "Sym,Qty");
  bad("SELECT sym FROM trades UNION ALL SELECT qty FROM trades", "42804", "column 1");
  bad("SELECT sym FROM trades UNION ALL SELECT sym, qty FROM trades", "42601", "same number");
  bad("SELECT sym FROM trades UNION SELECT sym FROM trades", "0A000", "a set operation");
  /* format() with %s alone; a regular expression of alternatives. */
  ok("SELECT format('%s', sym), format('<%s|%s>%%', sym, 'x') FROM trades",
     "(select {from: Trades _c0: Sym _c1: (concat (concat (concat (concat \"<\" Sym) \"|\") "
     "\"x\") \">%\")})",
     "format,format");
  bad("SELECT format('%I', sym) FROM trades", "0A000", "anything but %s");
  bad("SELECT format('%s', qty) FROM trades", "0A000", "not text");
  bad("SELECT format('%s', sym, sym) FROM trades", "0A000", "more values");
  ok("SELECT sym FROM trades WHERE sym ~ '^A|B$|C' AND sym !~ '^(x|y.*)$'",
     "(select {from: Trades _c0: Sym where: (and (or (like Sym \"A*\") (or (like Sym \"*B\") "
     "(like Sym \"*C*\"))) (not (or (like Sym \"x\") (like Sym \"y*\"))))})",
     "Sym");
  bad("DROP TABLE nope", "42P01", "table \"nope\" does not exist");
  bad("DROP INDEX i", "0A000", "anything but a table");
  bad("INSERT INTO dup VALUES (1, 2, 3)", "42601", "more expressions");
  bad("INSERT INTO dup (ab) VALUES (1)", "42702", "ambiguous");
  bad("INSERT INTO trades (sym, sym) VALUES ('a', 'b')", "42701", "more than once");
  bad("INSERT INTO trades (sym) VALUES ('a')", "0A000", "\"Ok\" cannot hold a NULL");
  bad("INSERT INTO dup VALUES (1 + 1, 2)", "0A000", "neither a constant nor the time");
  /* A value may be the time it is: the column is then a list made a
   * vector, for a vector is written of constants alone. */
  does("INSERT INTO trades (day, ts, tm, ok) VALUES (current_date, now(), '10:00', true), "
     "(NULL, '2024-01-01', localtime, false)",
     "((fn [_clk] (do (insert 'Trades (list (as 'SYM [\"\" \"\"]) (as 'I64 [0Nl 0Nl]) (as 'F64 "
     "[0Nl 0Nl]) (as 'DATE (list (as 'DATE _clk) 0Nd)) (as 'TIMESTAMP (list _clk "
     "2024.01.01D00:00:00.000000000)) (as 'TIME (list 10:00:00.000 (as 'TIME _clk))) (as 'B8 "
     "[true false]))) 0)) (.time.utc))",
       "INSERT 0 2");
  bad("INSERT INTO trades (qty) VALUES (now())", "42804", "holds no date or time");
  bad("INSERT INTO trades (ts) VALUES (now()) RETURNING ts", "0A000", "the time it is");
  bad("INSERT INTO dup SELECT * FROM dup", "0A000", "INSERT ... SELECT");
  /* RETURNING: of an INSERT the rows as written, of an UPDATE the rows read
   * back by its WHERE, of a DELETE the rows read before they go. */
  returns("INSERT INTO dup VALUES (1, 2), (3, NULL) RETURNING \"AB\", \"Ab\" AS new",
          "(do (insert 'dup (list (as 'I64 [1 3]) (as 'I64 [2 0Nl]))) "
          "(table [AB new] (list (as 'I64 [2 0Nl]) (as 'I64 [1 3]))))",
          "AB,new", "INSERT 0");
  returns("INSERT INTO dup VALUES (1, 2) RETURNING *",
          "(do (insert 'dup (list (as 'I64 [1]) (as 'I64 [2]))) "
          "(table [Ab AB] (list (as 'I64 [1]) (as 'I64 [2]))))",
          "Ab,AB", "INSERT 0");
  returns("UPDATE narrow SET i = i + 1 WHERE h < 3 RETURNING h, i",
          "(do (update {i: ((fn [_x] (if (or (> (max _x) 2147483647) (and (not (nil? (min _x))) (< (min _x) "
          "-2147483648))) (raise \"[22003] integer out of range\") (as 'I32 _x))) (+ i 1)) from: "
          "'narrow where: (< h 3)}) "
          "(select {from: narrow _c0: h _c1: i where: (< h 3)}))",
          "h,i", "UPDATE");
  returns("DELETE FROM narrow WHERE h = 2 RETURNING i",
          "(first (list (select {from: narrow _c0: i where: (== h 2)}) "
          "(delete {from: 'narrow where: (== h 2)})))",
          "i", "DELETE");
  returns("DELETE FROM narrow RETURNING h",
          "(first (list (select {from: narrow _c0: h}) (set narrow (take narrow 0))))",
          "h", "DELETE");
  bad("INSERT INTO dup VALUES (1, 2) RETURNING \"Ab\" + 1", "0A000", "RETURNING of what is not a column");
  bad("INSERT INTO dup VALUES (1, 2) RETURNING nope", "42703", "nope");
  bad("UPDATE narrow SET h = 9 WHERE h = 1 RETURNING h", "0A000", "sets a column of its WHERE");
  bad("UPDATE narrow SET i = 1 RETURNING nope", "42703", "nope");
  bad("INSERT INTO dup VALUES ('x', 2)", "22P02", "type integer");
  /* A constant its column cannot keep is refused, where rayforce would cut
   * it to fit; the least value of an integer type is rayforce's NULL. */
  bad("INSERT INTO narrow (h) VALUES (32768)", "22003", "\"32768\" is out of range for type smallint");
  bad("INSERT INTO narrow (h) VALUES (-32768)", "22003", "smallint");
  bad("INSERT INTO narrow (i) VALUES (2147483648)", "22003", "integer");
  bad("INSERT INTO narrow (i) VALUES ('-2147483648')", "22003", "integer");
  bad("INSERT INTO narrow (e) VALUES (1e39)", "22003", "real");
  bad("INSERT INTO narrow (e) VALUES (3.4028236e38)", "22003", "real");
  does("INSERT INTO narrow (e, u) VALUES (3.4028235e38, 'e49a3eb4-5a61-488a-a195-b430d0cce14c')",
       "(do (insert 'narrow (list (as 'I16 [0Nl]) (as 'I32 [0Nl]) (as 'F32 "
       "[3.4028234999999999e+38]) (as 'GUID [\"e49a3eb4-5a61-488a-a195-b430d0cce14c\"]))) 0)",
       "INSERT 0 1");
  bad("INSERT INTO narrow (e) VALUES ('-3.5e38'::real)", "22003", "real");
  bad("INSERT INTO dup VALUES (9223372036854775808, 1)", "22003", "bigint");
  bad("INSERT INTO dup VALUES (-9223372036854775808, 1)", "22003", "bigint");
  bad("INSERT INTO trades (px, ok) VALUES (1e999, true)", "22003", "double precision");
  bad("SELECT 1e400", "22003", "double precision");
  /* A fraction for a column of whole numbers is rounded as a cast rounds. */
  does("INSERT INTO narrow (h, i) VALUES (2.5, 3.5), (-2.5, 2.6)",
       "(do (insert 'narrow (list (as 'I16 [2 -2]) (as 'I32 [4 3]) (as 'F32 [0Nl 0Nl]) "
       "(as 'GUID [\"00000000-0000-0000-0000-000000000000\" "
       "\"00000000-0000-0000-0000-000000000000\"]))) 0)", "INSERT 0 2");
  bad("INSERT INTO narrow (h) VALUES (40000.5)", "22003", "smallint");
  /* An operand that is written more than once, and is more than a name or
   * a constant, is written once: as the argument of a function. */
  ok("SELECT (qty + 1) / 2, 7 % (qty + 1), (qty + 1) / (qty - 1) FROM trades",
     "(select {from: Trades _c0: ((fn [_x] (+ (div _x 2) (as 'I64 (and (!= (% _x 2) 0) (!= "
     "(< _x 0) (< 2 0)))))) (+ Qty 1)) _c1: ((fn [_y] (- (% 7 _y) (* _y (as 'I64 (and (!= "
     "(% 7 _y) 0) (!= (< 7 0) (< _y 0))))))) (+ Qty 1)) _c2: ((fn [_x _y] (+ (div _x _y) "
     "(as 'I64 (and (!= (% _x _y) 0) (!= (< _x 0) (< _y 0)))))) (+ Qty 1) (- Qty 1))})",
     "?column?,?column?,?column?");
  ok("SELECT ((qty / 2) / 2) / 2 FROM trades",
     "(select {from: Trades _c0: ((fn [_x] (+ (div _x 2) (as 'I64 (and (!= (% _x 2) 0) (!= "
     "(< _x 0) (< 2 0)))))) ((fn [_x] (+ (div _x 2) (as 'I64 (and (!= (% _x 2) 0) (!= (< _x "
     "0) (< 2 0)))))) (+ (div Qty 2) (as 'I64 (and (!= (% Qty 2) 0) (!= (< Qty 0) (< 2 "
     "0)))))))})",
     "?column?");
  ok("SELECT round(px * 2), (px * 2)::int FROM trades",
     "(select {from: Trades _c0: ((fn [_x] (if (== (- _x (floor _x)) 0.5) (* 2 (round (/ _x "
     "2))) (round _x))) (* Px 2)) _c1: ((fn [_x] (if (or (> (max _x) 2147483647) (and (not (nil? (min _x))) (< (min _x) "
     "-2147483648))) (raise \"[22003] integer out of range\") (as 'I32 _x))) ((fn [_x] (if (== (- _x (floor _x)) 0.5) "
     "(* 2 (round (/ _x 2))) (round _x))) (* Px 2)))})",
     "round,int4");
  ok("SELECT coalesce(qty + 1, qty + 2, 3), nullif(qty + 1, 2) FROM trades",
     "(select {from: Trades _c0: ((fn [_x] (if (nil? _x) ((fn [_x] (if (nil? _x) 3 _x)) (+ "
     "Qty 2)) _x)) (+ Qty 1)) _c1: ((fn [_x] (if (== _x 2) 0Nl _x)) (+ Qty 1))})",
     "coalesce,nullif");
  ok("SELECT CASE qty + 1 WHEN 1 THEN 'a' ELSE 'b' END FROM trades",
     "(select {from: Trades _c0: ((fn [_x] (if (== _x 1) \"a\" \"b\")) (+ Qty 1))})", "case");
  ok("SELECT sym FROM trades WHERE qty + 1 BETWEEN 1 AND 5 AND qty + 1 NOT IN (qty, 3)",
     "(select {from: Trades _c0: Sym where: (and ((fn [_x] (and (>= _x 1) (<= _x 5))) (+ Qty "
     "1)) (not ((fn [_x] (or (== _x Qty) (== _x 3))) (+ Qty 1))))})",
     "Sym");
  /* Two integers, or two reals, narrower than rayforce's own are added in
   * its own width: the sum is a bigint, or a double, and does not wrap. */
  ok("SELECT h + i, i * i, e - e, -i, h + 1 FROM narrow",
     "(select {from: narrow _c0: (+ (as 'I64 h) i) _c1: (* (as 'I64 i) i) _c2: (- (as 'F64 e) "
     "e) _c3: (neg i) _c4: (+ h 1)})",
     "?column?,?column?,?column?,?column?,?column?");
  describes("SELECT h + i, e * e, -i, -h FROM narrow", NULL, 0,
            (int8_t[]){RAY_I64, RAY_F64, RAY_I32, RAY_I16}, 4);
  describes("SELECT day - day, ts - ts, tm - tm, day + tm, 1 + day, CASE WHEN ok THEN qty "
            "ELSE px END, coalesce(qty, px), CASE WHEN ok THEN 1 ELSE 0.5 END FROM trades",
            NULL, 0,
            (int8_t[]){RAY_I32, RAY_TIMESPAN, RAY_TIMESPAN, RAY_TIMESTAMP, RAY_DATE, RAY_F64,
                       RAY_F64, RAY_F64},
            8);
  /* The branches of a CASE, and what COALESCE chooses from, are made the
   * one type they come to. */
  ok("SELECT CASE WHEN ok THEN qty ELSE px END, coalesce(px, qty, 0) FROM trades",
     "(select {from: Trades _c0: (if Ok (as 'F64 Qty) Px) _c1: (if (nil? Px) ((fn [_x] (if "
     "(nil? _x) (as 'F64 0) _x)) (as 'F64 Qty)) Px)})",
     "Px,coalesce");
  /* A narrower type refuses what does not fit it. */
  ok("SELECT qty::smallint, px::real FROM trades",
     "(select {from: Trades _c0: ((fn [_x] (if (or (> (max _x) 32767) (and (not (nil? (min "
     "_x))) (< (min _x) -32768))) (raise \"[22003] smallint out of range\") (as 'I16 _x))) "
     "Qty) _c1: ((fn [_x] (if ((fn [_y] (and (> _y 3.4028235677973366e38) (<= _y "
     "1.7976931348623157e308))) (max (abs _x))) (raise \"[22003] value out of range: "
     "overflow\") (as 'F32 _x))) Px)})",
     "Qty,Px");
  ok("SELECT '12'::smallint, '12'::bigint, '7'::real, '7'::float8, '1.5'::float8",
     "(select {from: (table [_] (list [0])) _c0: (as 'I16 12) _c1: 12 _c2: (as 'F32 7) _c3: "
     "(as 'F64 7) _c4: 1.5})",
     "int2,int8,float4,float8,float8");
  bad("SELECT '32768'::smallint", "22003", "value \"32768\" is out of range for type smallint");
  bad("SELECT '-2147483649'::int", "22003", "out of range for type integer");
  bad("SELECT '9223372036854775808'::bigint", "22003", "out of range for type bigint");
  bad("SELECT '1e-400'::float8", "22003", "out of range for type double precision");
  bad("SELECT '1e39'::real", "22003", "out of range for type real");
  bad("SELECT sym FROM trades WHERE qty = '9223372036854775808'", "22003", "bigint");
  /* A NULL of each narrow type. */
  does("UPDATE narrow SET h = NULL, e = NULL WHERE i = 1",
       "(first (list (count (select {from: narrow where: (== i 1)})) "
       "(update {h: 0Nh e: 0Ne from: 'narrow where: (== i 1)})))",
       "UPDATE");
  /* A uuid's NULL is the uuid of all zeros: NULL is stored as it, and it is
   * refused as a constant, however written. */
  does("INSERT INTO narrow (h, u) VALUES (1, NULL)", 
       "(do (insert 'narrow (list (as 'I16 [1]) (as 'I32 [0Nl]) (as 'F32 [0Nl]) (as 'GUID "
       "[\"00000000-0000-0000-0000-000000000000\"]))) 0)", "INSERT 0 1");
  does("INSERT INTO narrow (h) VALUES (1)", 
       "(do (insert 'narrow (list (as 'I16 [1]) (as 'I32 [0Nl]) (as 'F32 [0Nl]) (as 'GUID "
       "[\"00000000-0000-0000-0000-000000000000\"]))) 0)", "INSERT 0 1");
  does("UPDATE narrow SET u = NULL WHERE h = 1", 
       "(first (list (count (select {from: narrow where: (== h 1)})) (update {u: (as 'GUID "
       "\"00000000-0000-0000-0000-000000000000\") from: 'narrow where: (== h 1)})))", "UPDATE");
  bad("INSERT INTO narrow (u) VALUES ('00000000-0000-0000-0000-000000000000')", "22003",
      "out of range for type uuid");
  bad("UPDATE narrow SET u = '{00000000000000000000000000000000}'", "22003", "uuid");
  bad("UPDATE narrow SET h = 40000", "22003", "smallint");
  bad("UPDATE narrow SET i = -2147483648 WHERE h = 1", "22003", "integer");
  bad("INSERT INTO trades (tm, ok) VALUES ('09:30:00.0001', true)", "0A000",
      "a time more precise than a millisecond");
  bad("SELECT sym FROM trades WHERE tm = '09:30:00.123456'", "0A000", "millisecond");
  bad("UPDATE trades SET nope = 1", "42703", "\"nope\"");
  bad("UPDATE trades SET day = qty", "0A000", "this conversion");
  bad("UPDATE trades SET qty = 1 FROM dup", "0A000", "UPDATE ... FROM");
  bad("DELETE FROM trades USING dup", "0A000", "DELETE ... USING");
  ok("SELECT current_setting('server_version_num')::int/100 as version",
     "(select {from: (table [_] (list [0])) _c0: (+ (div 170000 100) (as 'I64 (and (!= "
     "(% 170000 100) 0) (!= (< 170000 0) (< 100 0)))))})",
     "version");
  bad("SELECT current_setting('nope')", "42704", "unrecognized configuration");
  bad("SHOW nope", "42704", "unrecognized configuration");
  bad("INSERT INTO blobs VALUES (1, 'x')", "0A000", "column \"b\" has a type");
  bad("INSERT INTO blobs (id) VALUES (1)", "0A000", "column \"b\" has a type");
  ok("SELECT -9007199254740993, 9007199254740993 FROM trades",
     "(select {from: Trades _c0: -9007199254740993 _c1: 9007199254740993})",
     "?column?,?column?");
  bad("SELECT sym FROM trades WHERE px = 'NaN'", "0A000", "NaN or Infinity");
  bad("SELECT sym FROM trades WHERE px > '-Infinity'", "0A000", "NaN or Infinity");
  bad("SELECT sym FROM trades WHERE px = '0x10'", "22P02", "double precision");
  bad("SELECT sym FROM trades WHERE qty = 'nan'", "22P02", "integer");
  /* An expression is read only so deep: past that it is refused, where it
   * used to overflow the stack. */
  chain(300, NULL);
  chain(1000, "54001");
  chain(100000, "54001");
  /* A comma inside a bracket ends no run around it; brackets and set
   * operations go only so deep; a result and a table only so wide. */
  bad(repeated("SELECT coalesce(1, 1)", " + coalesce(1, 1)", 20000, ""), "54001",
      "with no comma between");
  bad(repeated("SELECT 1, 1", " UNION ALL SELECT 1, 1", 20000, ""), "54001", "set operations");
  bad(repeated("SELECT x FROM ", "(SELECT 1 AS x, 2 FROM ", 1500, "trades"), "54001",
      "brackets more than 200 deep");
  bad(repeated("SELECT qty", ", qty", 1600, " FROM trades"), "54011",
      "target lists can have at most 1600 entries");
  bad(repeated("CREATE TABLE w (c int", ", c int", 1600, ")"), "54011",
      "tables can have at most 1600 columns");
  /* As drivers and ORMs write it: a column under its schema and table, a
   * list as an array, a cast on each value. */
  ok("SELECT public.trades.sym FROM public.trades WHERE "
     "public.trades.sym = ANY (ARRAY['a'::VARCHAR, 'b'::VARCHAR])", 
     "(select {from: Trades _c0: Sym where: (or (== Sym \"a\") (== Sym \"b\"))})", "Sym");
  ok("SELECT sym FROM trades WHERE qty = ANY (ARRAY[10, 20]) AND sym LIKE 'a%'::VARCHAR "
     "LIMIT '1'::INTEGER OFFSET 0::INTEGER",
     "(select {from: Trades _c0: Sym where: (and (in Qty [10 20]) (like Sym \"a*\")) take: 1})",
     "Sym");
  does("INSERT INTO dup VALUES (1::BIGINT, '2'::BIGINT)", "(do (insert 'dup (list (as 'I64 [1]) (as 'I64 [2]))) 0)", "INSERT 0 1");
  /* upper() and lower() of a constant are done here: an ORM matches without
   * regard to case by UPPER(x) LIKE UPPER('%a%'). */
  ok("SELECT sym FROM trades WHERE upper(sym::text) LIKE UPPER('%a_1%') AND "
     "lower(sym) = LOWER('Ab'::text)", 
     "(select {from: Trades _c0: Sym where: (and (like (upper Sym) \"*A?1*\") "
     "(== (lower Sym) \"ab\"))})",
     "Sym");
  bad("SELECT sym FROM trades WHERE qty > ANY (ARRAY[1, 2])", "0A000",
      "with an operator other than =");
  /* The array a driver sends for a list: text once it has its value, a
   * parameter of text before. */
  ok("SELECT sym FROM trades WHERE qty = ANY ('{1, 2,\"3\"}') AND sym = ANY ('{a,\"b c\"}'::text[])",
     "(select {from: Trades _c0: Sym where: (and (in Qty [1 2 3]) (in Sym [\"a\" \"b c\"]))})",
     "Sym");
  ok("SELECT sym FROM trades WHERE qty = ANY ('{}')",
     "(select {from: Trades _c0: Sym where: (and (nil? Qty) (not (nil? Qty)))})", "Sym");
  describes("SELECT sym FROM trades WHERE qty = ANY ($1) AND sym LIKE '%' || $2 || '%' AND "
            "date_trunc($3, ts) = ts",
            (int8_t[]){RAY_STR, RAY_STR, RAY_STR}, 3, (int8_t[]){RAY_SYM}, 1);
  bad("SELECT sym FROM trades WHERE qty = ANY ('1,2')", "22P02", "malformed array literal");
  bad("SELECT sym FROM trades WHERE qty = ANY ('{1,{2}}')", "22P02", "malformed array literal");
  /* A pattern put together of constants is one. */
  ok("SELECT sym FROM trades WHERE sym LIKE '%' || 'a' || '%'",
     "(select {from: Trades _c0: Sym where: (like Sym \"*a*\")})", "Sym");
  /* The sides of a UNION ALL are made of one type where numbers differ. */
  ok("SELECT qty FROM trades UNION ALL SELECT 1 UNION ALL SELECT px FROM trades",
     "(select {from: (union-all (select {from: (select {from: (union-all (select {from: Trades "
     "_c0: Qty}) (select {from: (table [_] (list [0])) _c0: 1}))}) _c0: (as 'F64 _c0)}) (select "
     "{from: Trades _c0: Px}))})",
     "Qty");
  bad("SELECT sym FROM trades UNION ALL SELECT qty FROM trades", "42804",
      "a cast on one side makes them one");
  bad("SELECT sym, sum(qty) OVER (ORDER BY ts) FROM trades", "0A000", "a window function");
  bad("SELECT sym, row_number() OVER () FROM trades", "0A000", "a window function");
  bad("SELECT a.b.c.d FROM trades", "0A000", "this column reference");
  describes("INSERT INTO trades (sym, qty, ok) VALUES ($1::VARCHAR, $2::BIGINT, $3)",
            (int8_t[]){RAY_SYM, RAY_I64, RAY_BOOL}, 3, NULL, 0);
  describes("SELECT sym FROM trades WHERE sym LIKE $1::VARCHAR LIMIT $2::INTEGER",
            (int8_t[]){RAY_STR, RAY_I64}, 2, (int8_t[]){RAY_SYM}, 1);
  describes("SELECT sym FROM trades WHERE sym !~ $1", (int8_t[]){RAY_STR}, 1,
            (int8_t[]){RAY_SYM}, 1);
  /* A time cut short at its hour: found by fuzzing, which read past it. */
  bad("SELECT sym FROM trades WHERE ts >= '2026-07-10 09'", "22007", "type timestamp");
  bad("SELECT sym FROM trades WHERE tm = '09'", "22007", "type time");
  /* BEGIN, COMMIT and ROLLBACK are named for the host, which keeps the
   * transaction: there is nothing to evaluate. */
  does("BEGIN", "0", "BEGIN");
  does("START TRANSACTION ISOLATION LEVEL READ COMMITTED", "0", "START TRANSACTION");
  does("BEGIN ISOLATION LEVEL READ UNCOMMITTED, READ WRITE", "0", "BEGIN");
  does("COMMIT", "0", "COMMIT");
  does("END", "0", "COMMIT");
  does("ROLLBACK", "0", "ROLLBACK");
  does("ABORT", "0", "ROLLBACK");
  bad("BEGIN ISOLATION LEVEL SERIALIZABLE", "0A000",
      "the isolation level SERIALIZABLE is not supported");
  bad("START TRANSACTION ISOLATION LEVEL REPEATABLE READ", "0A000",
      "the isolation level REPEATABLE READ is not supported");
  /* every mode is looked at, not the first alone */
  bad("BEGIN READ ONLY, ISOLATION LEVEL SERIALIZABLE", "0A000",
      "the isolation level SERIALIZABLE is not supported");
  bad("BEGIN ISOLATION LEVEL READ COMMITTED, ISOLATION LEVEL REPEATABLE READ", "0A000",
      "the isolation level REPEATABLE READ is not supported");
  bad("START TRANSACTION READ WRITE, ISOLATION LEVEL SERIALIZABLE, DEFERRABLE", "0A000",
      "the isolation level SERIALIZABLE is not supported");
  does("BEGIN READ WRITE, ISOLATION LEVEL READ COMMITTED, NOT DEFERRABLE", "0", "BEGIN");
  bad("SAVEPOINT a", "0A000", "a savepoint is not supported");
  bad("RELEASE a", "0A000", "a savepoint is not supported");
  bad("ROLLBACK TO a", "0A000", "a savepoint is not supported");
  bad("COMMIT AND CHAIN", "0A000", "AND CHAIN is not supported");
  bad("PREPARE TRANSACTION 'x'", "0A000", "a prepared transaction is not supported");
  /* What a pool sends to make a connection new. */
  does("DISCARD ALL", "0", "DISCARD ALL");
  does("DISCARD PLANS", "0", "DISCARD PLANS");
  does("DISCARD TEMP", "0", "DISCARD TEMP");

  rpg_sql_t r;
  static const struct {
    const char *sql;
    rpg_kind_t kind;
    bool read_only;
  } transactions[] = {{"BEGIN", RPG_BEGIN, false},
                      {"BEGIN READ ONLY", RPG_BEGIN, true},
                      {"START TRANSACTION READ WRITE", RPG_BEGIN, false},
                      {"BEGIN ISOLATION LEVEL READ COMMITTED, READ ONLY", RPG_BEGIN, true},
                      {"COMMIT", RPG_COMMIT, false},
                      {"ROLLBACK", RPG_ROLLBACK, false},
                      {"DISCARD ALL", RPG_DEALLOCATE, false},
                      {"DISCARD SEQUENCES", RPG_DONE, false}};
  for (size_t i = 0; i < sizeof transactions / sizeof *transactions; i++) {
    if (!rpg_sql_translate(transactions[i].sql, &schema, &r) ||
        r.kind != transactions[i].kind || r.read_only != transactions[i].read_only)
      failures++, fprintf(stderr, "sql: %s is not named as it is\n", transactions[i].sql);
    rpg_sql_free(&r);
  }
  if (!rpg_sql_translate(" ; ", &schema, &r) || r.rayfall != NULL || r.next != 0)
    failures++, fprintf(stderr, "sql: empty text is a statement\n");
  rpg_sql_free(&r);
  const char *two = "SELECT sym FROM trades; SELECT qty FROM trades";
  if (!rpg_sql_translate(two, &schema, &r) || r.next == 0 ||
      strcmp(two + r.next, " SELECT qty FROM trades") != 0)
    failures++, fprintf(stderr, "sql: the second statement is not found\n");
  rpg_sql_free(&r);
  /* Parsed once, each statement is translated in its turn. */
  rpg_parsed_t *both = rpg_sql_parse(two, &r);
  if (both == NULL || rpg_sql_count(both) != 2 ||
      !rpg_sql_translate_at(both, 1, &schema, &r) || r.rayfall == NULL ||
      strstr(r.rayfall, "Qty") == NULL || r.next != 0)
    failures++, fprintf(stderr, "sql: the second of two parsed statements\n");
  rpg_sql_free(&r);
  rpg_sql_parsed_free(both);
  if (rpg_sql_parse("SELECT 1; SELEC 2", &r) != NULL || strcmp(r.sqlstate, "42601") != 0)
    failures++, fprintf(stderr, "sql: a syntax error anywhere fails the parse\n");
  rpg_sql_free(&r);

  describes("SELECT sym, qty + $1, px, day, ok, count(*) FROM trades WHERE sym = $2 "
            "AND day > $3 AND sym LIKE $4 GROUP BY sym, qty, px, day, ok LIMIT $5",
            (int8_t[]){RAY_I64, RAY_SYM, RAY_DATE, RAY_STR, RAY_I64}, 5,
            (int8_t[]){RAY_SYM, RAY_I64, RAY_F64, RAY_DATE, RAY_BOOL, RAY_I64}, 6);
  /* A parameter in what an outer join asks of one side is the statement's. */
  describes("SELECT a.sym FROM trades a LEFT JOIN trades b ON a.qty = b.qty AND b.px > $1 "
            "WHERE a.qty > $2",
            (int8_t[]){RAY_F64, RAY_I64}, 2, (int8_t[]){RAY_SYM}, 1);
  describes("SELECT $1::int4, $2, $2::date FROM trades WHERE qty IN ($3, 5)",
            (int8_t[]){RAY_I32, RAY_DATE, RAY_I64}, 3,
            (int8_t[]){RAY_I32, 0, RAY_DATE}, 3);
  describes("INSERT INTO trades (sym, px, ok) VALUES ($1, $2, $3)",
            (int8_t[]){RAY_SYM, RAY_F64, RAY_BOOL}, 3, NULL, 0);
  describes("UPDATE trades SET ts = $2 WHERE qty BETWEEN $1 AND $3",
            (int8_t[]){RAY_I64, RAY_TIMESTAMP, RAY_I64}, 3, NULL, 0);
  bad("SELECT sym FROM trades WHERE qty = $1", "42P02", "no parameter $1");

  const rpg_param_t ps[] = {{"-5", RAY_I64}, {"it's", RAY_STR}, {NULL, 0},
                            {"7", 0},        {"t", RAY_BOOL},   {"NaN", RAY_F64},
                            {"1.5e3", RAY_F64}};
  binds("SELECT a-$1, $2, '$1', $3 -- $4\nFROM t WHERE x = $4 AND $5 AND $6 > $7",
        ps, 7,
        "SELECT a- -5 ,  'it''s' , '$1',  NULL  -- $4\nFROM t WHERE x =  '7'  AND  "
        "true  AND  'NaN'  >  1.5e3 ");
  binds("SELECT $2", ps, 1, NULL);
  /* A float is one number, or it is text for the translator to refuse. */
  binds("SELECT $1, $2",
        (rpg_param_t[]){{.text = "1-1", .type = RAY_F64}, {.text = "-1e-3", .type = RAY_F64}}, 2,
        "SELECT  '1-1' ,  -1e-3 ");

  ray_runtime_destroy(rt);
  if (failures)
    return 1;
  printf("sql: ok\n");
  return 0;
}
