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

/* `sql` translates, and to a statement for rayforce. */
static void creates(const char *sql) {
  rpg_sql_t stmt;
  if (!rpg_sql_translate(sql, &schema, &stmt) || stmt.catalog) {
    fprintf(stderr, "catalog: %s: %s\n", sql, stmt.error ? stmt.error : "the catalog's");
    failures++;
  }
  rpg_sql_free(&stmt);
}

int main(void) {
  ray_runtime_t *rt = ray_runtime_create(0, NULL);
  static const rpg_column_t trades[] = {
      {"Sym", RAY_SYM}, {"Qty", RAY_I64}, {"Px", RAY_F64}, {"Day", RAY_DATE},
      {"Ts", RAY_TIMESTAMP}, {"Ok", RAY_BOOL}, {"Blob", RAY_LIST}};
  static const rpg_column_t notes[] = {{"id", RAY_I32}, {"it's \"x\"", RAY_STR}};
  rpg_table_t tables[2 + 64] = {{"Trades", trades, 7, NULL, false},
                                {"notes", notes, 2, NULL, false}};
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
  expect("SELECT relname FROM pg_class WHERE relname ~ '$' ORDER BY 1",
         "Trades\nnotes\n");
  expect("SELECT relname FROM pg_class WHERE relname ~ '^$'", "");
  expect("SELECT relname FROM pg_class WHERE relname ~ '^(trades|n.*)$' ORDER BY 1",
         "Trades\nnotes\n");
  expect("SELECT relname FROM pg_class WHERE relname !~ '^pg_|ote' ORDER BY 1", "Trades\n");
  /* A UNION with a table that is always empty; what a client asks of
   * privileges and comments. */
  expect("SELECT tablename AS name FROM pg_tables WHERE schemaname = 'public' UNION "
         "SELECT viewname FROM pg_views UNION SELECT matviewname FROM pg_matviews ORDER BY 1",
         "ERROR 0A000 a set operation");
  expect("SELECT t.name FROM (SELECT viewname AS name FROM pg_views UNION SELECT tablename "
         "FROM pg_tables WHERE schemaname = 'public') t ORDER BY 1",
         "Trades\nnotes\n");
  expect("SELECT has_table_privilege(current_user, 'x', 'select'), "
         "has_schema_privilege('public', 'usage'), col_description(1, 2) IS NULL, "
         "obj_description(c.oid, 'pg_class') IS NULL FROM pg_class c WHERE relname = 'notes'",
         "t|t|t|t\n");
  expect("SELECT udt_schema, column_default IS NULL, is_identity, is_generated "
         "FROM information_schema.columns LIMIT 1",
         "pg_catalog|t|NO|NEVER\n");
  /* What pgjdbc asks for getColumns and getTypeInfo: the columns of a table
   * numbered by row_number(), which here is attnum; a type's table, which
   * no type has; the search path as a table. */
  expect("SELECT a.attname, row_number() OVER (PARTITION BY a.attrelid ORDER BY a.attnum) "
         "FROM pg_attribute a JOIN pg_class c ON a.attrelid = c.oid WHERE c.relname = 'notes' "
         "ORDER BY 2",
         "id|1\nit's \"x\"|2\n");
  expect("SELECT row_number() OVER (ORDER BY a.attnum) FROM pg_attribute a",
         "ERROR 0A000 function row_number");
  expect("SELECT count(*) FROM pg_type t WHERE t.typrelid = 0 OR (SELECT c.relkind = 'c' "
         "FROM pg_class c WHERE c.oid = t.typrelid)",
         "13\n");
  /* What DBeaver reads of a type, a table and a database. */
  expect("SELECT typname, typcategory FROM pg_type WHERE typname IN ('bool', 'int8', "
         "'interval', 'text', 'timestamp', 'uuid') ORDER BY 1",
         "bool|B\nint8|N\ninterval|T\ntext|S\ntimestamp|D\nuuid|U\n");
  expect("SELECT c.relname, pg_get_expr(c.relpartbound, c.oid), pg_get_partkeydef(c.oid), "
         "pg_total_relation_size(c.oid), pg_relation_size(c.oid) FROM pg_class c "
         "ORDER BY 1 LIMIT 1",
         "Trades||||\n");
  expect("SELECT pg_database_size(db.oid) FROM pg_database db", "\n");
  expect("SELECT count(*) FROM pg_depend", "0\n");
  expect("SELECT count(*) FROM pg_shdescription", "0\n");
  expect("SELECT count(*) FROM pg_tablespace", "0\n");
  expect("SELECT count(*) FROM pg_default_acl", "0\n");
  expect("SELECT typname, typinput = 'pg_catalog.array_in'::regproc, typinput FROM pg_type "
         "WHERE typname IN ('int8', 'date') ORDER BY 1",
         "date|f|date_in\nint8|f|int8in\n");
  expect("SELECT sp.nspname, sp.r FROM pg_type LEFT JOIN (select ns.oid as nspoid, ns.nspname, "
         "r.r from pg_namespace as ns join ( select s.r, (current_schemas(false))[s.r] as "
         "nspname from generate_series(1, array_upper(current_schemas(false), 1)) as s(r) ) "
         "as r using ( nspname ) ) as sp ON sp.nspoid = typnamespace WHERE typname = 'int8'",
         "|\n");
  expect("SELECT relname FROM pg_class WHERE relname ~ '^(a+)$'",
         "ERROR 0A000 the regular expression");

  /* What psql asks to describe one table: about it, its columns, and then
   * what rayforce has none of. */
  expect("SELECT c.oid, n.nspname, c.relname FROM pg_catalog.pg_class c LEFT JOIN "
         "pg_catalog.pg_namespace n ON n.oid = c.relnamespace WHERE c.relname "
         "OPERATOR(pg_catalog.~) '^(notes)$' COLLATE pg_catalog.default AND "
         "pg_catalog.pg_table_is_visible(c.oid) ORDER BY 2, 3",
         "16385|public|notes\n");
  expect("SELECT c.relchecks, c.relkind, c.relhasindex, c.relhasrules, "
         "c.relhastriggers, c.relrowsecurity, c.relforcerowsecurity, false AS "
         "relhasoids, c.relispartition, '', c.reltablespace, CASE WHEN c.reloftype = 0 "
         "THEN '' ELSE c.reloftype::pg_catalog.regtype::pg_catalog.text END, "
         "c.relpersistence, c.relreplident, am.amname FROM pg_catalog.pg_class c LEFT "
         "JOIN pg_catalog.pg_class tc ON (c.reltoastrelid = tc.oid) LEFT JOIN "
         "pg_catalog.pg_am am ON (c.relam = am.oid) WHERE c.oid = '16385'",
         "0|r|f|f|f|f|f|f|f||0||p|d|heap\n");
  expect("SELECT a.attname, pg_catalog.format_type(a.atttypid, a.atttypmod), (SELECT "
         "pg_catalog.pg_get_expr(d.adbin, d.adrelid, true) FROM pg_catalog.pg_attrdef d "
         "WHERE d.adrelid = a.attrelid AND d.adnum = a.attnum AND a.atthasdef), "
         "a.attnotnull, (SELECT c.collname FROM pg_catalog.pg_collation c, "
         "pg_catalog.pg_type t WHERE c.oid = a.attcollation AND t.oid = a.atttypid AND "
         "a.attcollation <> t.typcollation) AS attcollation, a.attidentity, "
         "a.attgenerated FROM pg_catalog.pg_attribute a WHERE a.attrelid = '16384' AND "
         "a.attnum > 5 AND NOT a.attisdropped ORDER BY a.attnum",
         "Ok|boolean||f|||\nBlob|unknown||f|||\n");
  expect("SELECT true as sametable, conname, pg_catalog.pg_get_constraintdef(r.oid, "
         "true) as condef, conrelid::pg_catalog.regclass AS ontable FROM "
         "pg_catalog.pg_constraint r WHERE r.conrelid = '16384' AND r.contype = 'f' "
         "AND conparentid = 0 ORDER BY conname",
         "");
  expect("SELECT pubname, NULL, NULL FROM pg_catalog.pg_publication p JOIN "
         "pg_catalog.pg_publication_namespace pn ON p.oid = pn.pnpubid JOIN "
         "pg_catalog.pg_class pc ON pc.relnamespace = pn.pnnspid WHERE pc.oid ='16384' "
         "UNION SELECT pubname, pg_catalog.pg_get_expr(pr.prqual, c.oid), NULL FROM "
         "pg_catalog.pg_publication p JOIN pg_catalog.pg_publication_rel pr ON p.oid = "
         "pr.prpubid JOIN pg_catalog.pg_class c ON c.oid = pr.prrelid ORDER BY 1",
         "");
  expect("SELECT c.oid::pg_catalog.regclass, c.relkind, inhdetachpending FROM "
         "pg_catalog.pg_class c, pg_catalog.pg_inherits i WHERE c.oid = i.inhrelid "
         "ORDER BY c.oid::pg_catalog.regclass::pg_catalog.text",
         "");
  /* No row is needed of an always empty table here, so the rest is read. */
  expect("SELECT c.relname, d.adnum FROM pg_class c LEFT JOIN pg_attrdef d ON "
         "d.adrelid = c.oid WHERE c.relname = 'notes'",
         "notes|\n");
  expect("SELECT count(*) FROM pg_constraint", "0\n");
  expect("SELECT * FROM pg_inherits", "");
  expect("SELECT relname FROM pg_class WHERE EXISTS (SELECT 1 FROM pg_index i WHERE "
         "i.indrelid = pg_class.oid) OR relname = 'notes'",
         "notes\n");
  /* A subquery in an expression reads the catalog as any query does. */
  expect("SELECT nspname FROM pg_namespace WHERE oid IN (SELECT relnamespace FROM pg_class) "
         "AND EXISTS (SELECT 1 FROM pg_class c WHERE c.relnamespace = pg_namespace.oid)",
         "public\n");
  expect("SELECT (SELECT count(*) FROM pg_class WHERE relkind = 'r') > 0",
         "t\n");
  /* Two items in FROM joined by WHERE, and an outer join onto a table
   * that is always empty, as pgjdbc lists tables. */
  expect("SELECT NULL AS TABLE_CAT, n.nspname AS TABLE_SCHEM, c.relname, CASE "
         "n.nspname ~ '^pg_' OR n.nspname = 'information_schema' WHEN true THEN "
         "'SYSTEM TABLE' WHEN false THEN CASE c.relkind WHEN 'r' THEN 'TABLE' ELSE "
         "NULL END ELSE NULL END AS TABLE_TYPE, d.description AS REMARKS, '' as "
         "TYPE_CAT FROM pg_catalog.pg_namespace n, pg_catalog.pg_class c LEFT JOIN "
         "pg_catalog.pg_description d ON (c.oid = d.objoid AND d.objsubid = 0 and "
         "d.classoid = 'pg_class'::regclass) WHERE c.relnamespace = n.oid AND "
         "c.relname LIKE '%' AND (false OR (c.relkind = 'r' AND n.nspname !~ '^pg_' "
         "AND n.nspname <> 'information_schema')) ORDER BY TABLE_TYPE,TABLE_SCHEM,"
         "relname",
         "|public|Trades|TABLE||\n|public|notes|TABLE||\n");
  expect("SELECT setting FROM pg_catalog.pg_settings WHERE name='max_index_keys'",
         "32\n");
  expect("SELECT relname FROM pg_class, pg_namespace",
         "ERROR 0A000 CROSS JOIN");
  /* What pgjdbc asks to list the schemas. */
  expect("SELECT nspname AS TABLE_SCHEM, NULL AS TABLE_CATALOG FROM "
         "pg_catalog.pg_namespace WHERE nspname <> 'pg_toast' AND (nspname !~ "
         "'^pg_temp_' OR nspname = (pg_catalog.current_schemas(true))[1]) AND (nspname "
         "!~ '^pg_toast_temp_' OR nspname = replace((pg_catalog.current_schemas(true))"
         "[1], 'pg_temp_', 'pg_toast_temp_')) ORDER BY TABLE_SCHEM",
         "information_schema|\npg_catalog|\npublic|\n");
  expect("SELECT (current_schemas(false))[1], (current_schemas(true))[2], "
         "(current_schemas(true))[3] FROM pg_am",
         "public|public|\n");
  /* And the columns, but for its numbering them with a window function. */
  expect("SELECT * FROM (SELECT n.nspname,c.relname,a.attname,a.atttypid,a.attnotnull "
         "OR (t.typtype = 'd' AND t.typnotnull) AS attnotnull,a.atttypmod,a.attlen,"
         "t.typtypmod,a.attnum, nullif(a.attidentity, '') as attidentity,"
         "nullif(a.attgenerated, '') as attgenerated,pg_catalog.pg_get_expr(def.adbin, "
         "def.adrelid) AS adsrc,dsc.description,t.typbasetype,t.typtype FROM "
         "pg_catalog.pg_namespace n JOIN pg_catalog.pg_class c ON (c.relnamespace = "
         "n.oid) JOIN pg_catalog.pg_attribute a ON (a.attrelid=c.oid) JOIN "
         "pg_catalog.pg_type t ON (a.atttypid = t.oid) LEFT JOIN pg_catalog.pg_attrdef "
         "def ON (a.attrelid=def.adrelid AND a.attnum = def.adnum) LEFT JOIN "
         "pg_catalog.pg_description dsc ON (c.oid=dsc.objoid AND a.attnum = "
         "dsc.objsubid) LEFT JOIN pg_catalog.pg_class dc ON (dc.oid=dsc.classoid AND "
         "dc.relname='pg_class') LEFT JOIN pg_catalog.pg_namespace dn ON "
         "(dc.relnamespace=dn.oid AND dn.nspname='pg_catalog') WHERE c.relkind in "
         "('r','p','v','f','m') and a.attnum > 0 AND NOT a.attisdropped AND c.relname "
         "LIKE 'notes') c WHERE true AND attname LIKE '%' ORDER BY nspname,c.relname,"
         "attnum",
         "public|notes|id|23|f|-1|4|-1|1|||||0|b\n"
         "public|notes|it's \"x\"|25|f|-1|-1|-1|2|||||0|b\n");
  /* An outer join asks of the side that may be missing: its rows are picked
   * before they are joined. */
  expect("SELECT c.relname, n.nspname FROM pg_class c LEFT JOIN pg_namespace n ON "
         "n.oid = c.relnamespace AND n.nspname = 'nowhere' ORDER BY 1",
         "Trades|\nnotes|\n");
  expect("SELECT c.relname, n.nspname FROM pg_class c LEFT JOIN pg_namespace n ON "
         "n.oid = c.relnamespace AND c.relname = 'notes'",
         "ERROR 0A000 an outer join on a condition between its sides");
  /* What Grafana asks before it builds a query. */
  expect("SELECT extversion FROM pg_extension WHERE extname = 'timescaledb'", "");
  /* What psql asks to list the databases. */
  expect("SELECT d.datname, pg_catalog.pg_get_userbyid(d.datdba), "
         "pg_catalog.pg_encoding_to_char(d.encoding), CASE d.datlocprovider WHEN 'b' "
         "THEN 'builtin' WHEN 'c' THEN 'libc' WHEN 'i' THEN 'icu' END, d.datcollate, "
         "CASE WHEN pg_catalog.array_length(d.datacl, 1) = 0 THEN '(none)' ELSE "
         "pg_catalog.array_to_string(d.datacl, E'\\n') END FROM pg_catalog.pg_database d "
         "ORDER BY 1",
         "rayforce|rayforce|UTF8|libc|C|\n");
  expect("SELECT format_type(atttypid, atttypmod), atttypid::regtype FROM pg_attribute "
         "WHERE attname = 'Qty'",
         "bigint|bigint\n");

  expect("SELECT relname FROM pg_class c JOIN notes n ON n.id = c.oid",
         "ERROR 0A000 a statement that reads both the catalog and a table");
  expect("DELETE FROM pg_class WHERE oid = 1", "ERROR 42501 permission denied");
  /* The catalog's tables are not rayforce's to drop, nor do their names
   * stand in the way of a new table. */
  expect("DROP TABLE pg_class", "ERROR 42501 permission denied");
  expect("DROP TABLE IF EXISTS information_schema.tables",
         "ERROR 42501 permission denied");
  expect("DROP TABLE tables", "ERROR 42P01 table \"tables\" does not exist");
  creates("CREATE TABLE columns (a int)");
  creates("DROP TABLE public.notes");
  expect("SELECT * FROM tables", "ERROR 42P01 relation \"tables\" does not exist");
  expect("SELECT * FROM public.pg_class", "ERROR 42P01 relation \"public.pg_class\"");

  ray_runtime_destroy(rt);
  if (failures == 0)
    printf("catalog: ok\n");
  return failures != 0;
}
