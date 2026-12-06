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
static const rpg_table_t tables[] = {
    {"Trades", trades_cols, 7}, {"dup", dup_cols, 2}};
static const rpg_schema_t schema = {tables, 2};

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
      "(set Trades (table [Sym Qty Px Day Ts Tm Ok] (list (as 'SYM [\"a\" \"b\"]) "
      "[10 20] [1.5 2.5] [2026.07.10 2026.07.11] [2026.07.10D09:30:00.000000000 "
      "2026.07.11D00:00:00.000000000] [09:30:00.000 10:00:00.000] [true false])))"
      "(set dup (table [Ab AB] (list [10 30] [1 2])))");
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
     "(ilike Sym \"B*\")) (in Qty [1 2]) (not (or (== Sym \"a\") (== Sym "
     "Sym))) (and (>= Px 1) (<= Px 2.5)))})",
     "Sym");
  ok("SELECT CASE WHEN qty > 10 THEN 'big' ELSE 'small' END, CASE ok WHEN true "
     "THEN qty END, coalesce(qty, 0), nullif(qty, 10), CAST(px AS int), "
     "qty::float8, '2026-07-10'::date, sym || '!' FROM trades",
     "(select {from: Trades _c0: (if (> Qty 10) \"big\" \"small\") _c1: (if "
     "(== Ok true) Qty 0Nl) _c2: (if (nil? Qty) 0 Qty) _c3: (if (== Qty 10) 0Nl "
     "Qty) _c4: (as 'I32 (if (== (- Px (floor Px)) 0.5) (* 2 (round (/ Px 2))) "
     "(round Px))) _c5: (as 'F64 Qty) _c6: 2026.07.10 _c7: (concat Sym "
     "\"!\")})",
     "case,case,coalesce,nullif,Px,Qty,date,?column?");
  ok("SELECT qty, qty FROM trades ORDER BY qty",
     "(select {from: Trades _c0: Qty _c1: Qty asc: _c0})", "Qty,Qty");
  bad("SELECT qty, qty::int4 FROM trades ORDER BY qty", "42702", "ambiguous");
  bad("SELECT qty, px AS qty FROM trades ORDER BY qty", "42702", "ambiguous");
  bad("SELECT sym FROM trades WHERE day = 'tomorrow'", "22007", "type date");
  bad("SELECT sym FROM trades WHERE day = '2026-13-01'", "22007", "type date");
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
  bad("SELECT sym FROM trades OFFSET 2", "0A000", "OFFSET without LIMIT");
  bad("SELECT sym FROM trades LIMIT qty", "0A000", "LIMIT takes");
  ok("SELECT 1, 'a' AS s", "(select {from: (table [_] (list [0])) _c0: 1 _c1: \"a\"})",
     "?column?,s");
  bad("SELECT *", "42601", "no tables");
  bad("SELECT md5(sym) FROM trades", "0A000", "function md5");
  bad("SELECT length(sym) FROM trades", "0A000", "function length");
  bad("SELECT upper(sym, sym) FROM trades", "0A000", "function upper");
  bad("SELECT NULL FROM trades", "0A000", "NULL of no known type");
  bad("SELECT sym FROM trades WHERE sym LIKE sym", "0A000", "not a constant");
  bad("SELECT qty::numeric FROM trades", "0A000", "this type");
  bad("SELECT day::text FROM trades", "0A000", "this conversion");
  bad("SELECT sym || qty FROM trades", "0A000", "not text");
  bad("SELECT ok IS UNKNOWN FROM trades", "0A000", "IS UNKNOWN");
  bad("SELECT sym FROM trades WHERE qty IN (SELECT qty FROM trades)", "0A000",
      "SubLink");
  bad("SELECT DISTINCT ON (sym) sym FROM trades", "0A000", "DISTINCT ON");
  bad("SELECT * FROM trades, dup", "0A000", "more than one item");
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
     "(select {from: (select {from: Trades _c0: Qty _c1: Sym where: Ok}) _c0: (+ "
     "_c0 1) _c1: _c0 _c2: _c1 where: (> _c0 5) asc: _c2})",
     "?column?,q,Sym");
  ok("WITH big AS (SELECT sym, sum(qty) AS total FROM trades GROUP BY sym) "
     "SELECT t.sym, big.total FROM trades t JOIN big ON big.sym = t.sym",
     "(select {from: (inner-join [_j1_0] (select {from: Trades _j1_0: Sym _s2_0: "
     "Sym _s2_1: Qty _s2_2: Px _s2_3: Day _s2_4: Ts _s2_5: Tm _s2_6: Ok}) (select "
     "{from: (select {from: (select {from: Trades by: {_g0: Sym} _a0: (sum "
     "Qty)}) _c0: _g0 _c1: _a0}) _j1_0: _c0 _s3_0: _c0 _s3_1: _c1})) _c0: _s2_0 "
     "_c1: _s3_1})",
     "Sym,total");
  does("CREATE TABLE t2 (a int, b text, c float8, d timestamp, e bool)",
       "(do (set t2 (table [a b c d e] (list (as 'I32 []) (as 'STR []) (as 'F64 "
       "[]) (as 'TIMESTAMP []) (as 'B8 [])))) 0)",
       "CREATE TABLE");
  does("CREATE TABLE IF NOT EXISTS \"Trades\" (a int)", "0", "CREATE TABLE");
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
       "((fn [n] (do (update {Qty: (+ Qty 1) Px: (as 'F64 2) Sym: \"z\" from: "
       "'Trades where: (> Qty 5)}) n)) (count (select {from: Trades where: (> Qty "
       "5)})))",
       "UPDATE");
  does("DELETE FROM trades WHERE ok",
       "((fn [n] (do (delete {from: 'Trades where: Ok}) n)) (count (select {from: "
       "Trades where: Ok})))",
       "DELETE");
  does("DELETE FROM trades",
       "((fn [n] (do (set Trades (take Trades 0)) n)) (count Trades))", "DELETE");

  bad("CREATE TABLE \"Trades\" (a int)", "42P07", "already exists");
  bad("CREATE TABLE t2 (a int PRIMARY KEY)", "0A000", "constraint or default");
  bad("CREATE TABLE t2 (a int DEFAULT 1)", "0A000", "constraint or default");
  bad("CREATE TABLE t2 (a serial)", "0A000", "type of column \"a\"");
  bad("CREATE TABLE t2 (a numeric(10,2))", "0A000", "type of column \"a\"");
  bad("CREATE TABLE t2 (a int, UNIQUE (a))", "0A000", "table constraint");
  bad("CREATE TEMP TABLE t2 (a int)", "0A000", "temporary");
  bad("CREATE TABLE \"my table\" (a int)", "0A000", "name \"my table\"");
  bad("DROP TABLE nope", "42P01", "table \"nope\" does not exist");
  bad("DROP INDEX i", "0A000", "anything but a table");
  bad("INSERT INTO dup VALUES (1, 2, 3)", "42601", "more expressions");
  bad("INSERT INTO dup (ab) VALUES (1)", "42702", "ambiguous");
  bad("INSERT INTO trades (sym, sym) VALUES ('a', 'b')", "42701", "more than once");
  bad("INSERT INTO trades (sym) VALUES ('a')", "0A000", "\"Ok\" cannot hold a NULL");
  bad("INSERT INTO dup VALUES (1 + 1, 2)", "0A000", "not a constant");
  bad("INSERT INTO dup SELECT * FROM dup", "0A000", "INSERT ... SELECT");
  bad("INSERT INTO dup VALUES (1, 2) RETURNING *", "0A000", "RETURNING");
  bad("INSERT INTO dup VALUES ('x', 2)", "22P02", "type integer");
  bad("UPDATE trades SET nope = 1", "42703", "\"nope\"");
  bad("UPDATE trades SET day = qty", "0A000", "this conversion");
  bad("UPDATE trades SET qty = 1 FROM dup", "0A000", "UPDATE ... FROM");
  bad("DELETE FROM trades USING dup", "0A000", "DELETE ... USING");
  bad("BEGIN", "0A000", "TransactionStmt");

  rpg_sql_t r;
  if (!rpg_sql_translate(" ; ", &schema, &r) || r.rayfall != NULL || r.next != 0)
    failures++, fprintf(stderr, "sql: empty text is a statement\n");
  rpg_sql_free(&r);
  const char *two = "SELECT sym FROM trades; SELECT qty FROM trades";
  if (!rpg_sql_translate(two, &schema, &r) || r.next == 0 ||
      strcmp(two + r.next, " SELECT qty FROM trades") != 0)
    failures++, fprintf(stderr, "sql: the second statement is not found\n");
  rpg_sql_free(&r);

  ray_runtime_destroy(rt);
  if (failures)
    return 1;
  printf("sql: ok\n");
  return 0;
}
