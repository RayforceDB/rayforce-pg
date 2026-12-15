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


#define _POSIX_C_SOURCE 200809L /* strdup, strcasecmp */

#include "rpg_sql.h"

#include "rpg_wire.h" /* rpg_buf_t */

#include <rayforce.h> /* type tags only */

#include <pg_query.h>
#include <protobuf/pg_query.pb-c.h>

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RPG_UNSUPPORTED "0A000"
#define RPG_SYNTAX "42601"
#define RPG_NO_TABLE "42P01"
#define RPG_NO_COLUMN "42703"
#define RPG_AMBIGUOUS "42702"
#define RPG_OOM "53200"
#define RPG_BAD_TEXT "22P02"
#define RPG_OUT_OF_RANGE "22003"
#define RPG_GROUPING "42803"
#define RPG_DUP_TABLE "42P07"
#define RPG_NO_PARAM "42P02"
#define RPG_DUP_COLUMN "42701"
#define RPG_BAD_DATETIME "22007"

/* One statement being translated. The first failure is kept; every later
 * step sees `failed` and does nothing. */
/* A SELECT with GROUP BY or aggregates runs in two steps: an inner select
 * computes the group keys (_g0..) and the aggregates (_a0..), an outer one
 * the output expressions over them. While `grp` is set, an expression is
 * being written for the outer select. */
typedef struct {
  char **keys; /* Rayfall text of each GROUP BY expression */
  int nkeys;
  char **aggs; /* Rayfall text of each distinct aggregate call */
  int naggs;
} group_t;

/* One entry of FROM, as the expressions of the query see it. */
typedef struct {
  const char *name;         /* its alias, else the table's name, else NULL */
  const rpg_column_t *cols; /* the columns, as the query names them */
  rpg_column_t *own;        /* cols, when they are the entry's to free */
  char **refs;              /* each column's name in Rayfall; NULL: cols' */
  int ncols;
  int id; /* unique in the statement */
} source_t;

/* A column an expression names. */
typedef struct {
  const char *name;
  const char *ref; /* what to write in Rayfall */
  int8_t type;
} col_t;

typedef struct {
  char **names;
  char **exprs; /* the Rayfall text of each output */
  int8_t *types;
  int n;
  int nexprs;
} outs_t;

typedef struct {
  const char *name;
  char *text; /* the query in Rayfall; its columns are _c0, _c1, ... */
  outs_t outs;
} cte_t;

/* The subqueries the expressions of one query hold. A select makes of a
 * quoted name a column, and has its own names for everything in sight, so
 * a subquery is not written where it stands: it is run once, before the
 * query, and given to it under a name, _q0, _q1, ... */
typedef struct {
  char **texts; /* what each name stands for, in Rayfall */
  int n;
} subs_t;

/* A subquery that names columns of the query around it, made a table of
 * one row for each value of the columns of its own they are held equal
 * to: the rows of the query are joined to it, each to its one row or to
 * none, and the subquery is a column of that. */
typedef struct {
  char *sig;   /* what tells it from another */
  char *keys;  /* [_e3_0 _e3_1] */
  char *left;  /* the keys as the query has them: " _e3_0: K _e3_1: (as 'I64 J)" */
  char *right; /* the table, its columns named _e3_0, ... and _d3_v */
  int id;
} join_t;

typedef struct {
  join_t *v;
  int n;
} joins_t;

/* The type of the one column of a subquery found so far. */
typedef struct {
  const void *stmt;
  int8_t type;
} subtype_t;

enum {
  MAX_SUBQUERIES = 8, /* one inside another */
  MAX_KEYS = 8,       /* columns a subquery is tied to the query around it by */
  MAX_DEPTH = 400, /* of an expression inside another */
  MAX_RUN = 3000,  /* tokens of a statement between two commas */
  MAX_NESTING = 200, /* brackets inside brackets */
  MAX_SETOPS = 200,  /* UNION, INTERSECT and EXCEPT in one statement */
  MAX_COLUMNS = 1600, /* of a table and of a result, as in PostgreSQL */
};

typedef struct {
  const rpg_schema_t *schema;
  const rpg_table_t *table; /* the table INSERT, UPDATE or DELETE changes */
  source_t *srcs;           /* the FROM entries of the query being read */
  int nsrcs;
  cte_t *ctes; /* the WITH queries in sight, the innermost last */
  int nctes;
  int ids; /* source and join ids given so far */
  int ntables; /* tables of the schema the statement has named so far */
  int depth;   /* expressions being read, one inside another */
  bool describe; /* parameters are allowed, and stand for no value */
  group_t *grp;
  subs_t *subs;        /* of the query being read */
  joins_t *joins;      /* of the SELECT being read, where one may be added */
  subtype_t **subtypes; /* of the statement, and how many */
  int *nsubtypes;
  int sublevel; /* subqueries being read, one inside another */
  rpg_buf_t out;
  rpg_sql_t *res;
  bool failed;
} tr_t;

static bool fail(tr_t *t, const char *sqlstate, const char *fmt, ...) {
  if (t->failed)
    return false;
  t->failed = true;
  char msg[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  memcpy(t->res->sqlstate, sqlstate, 6);
  t->res->error = strdup(msg);
  return false;
}

static void emit(tr_t *t, const char *s) { rpg_put_bytes(&t->out, s, strlen(s)); }

/* Redirect the output: emit into `b`, answering the buffer it replaces. */
static rpg_buf_t swap_out(tr_t *t, rpg_buf_t b) {
  rpg_buf_t old = t->out;
  t->out = b;
  return old;
}

/* Append a captured buffer to the output and free it. */
static void emit_buf(tr_t *t, rpg_buf_t *b) {
  if (b->oom)
    t->out.oom = true;
  rpg_put_bytes(&t->out, b->data, b->len);
  rpg_buf_free(b);
}

/* Add an owned string to a growing array; false, and s freed, on failure. */
static bool push(char ***arr, int *n, char *s) {
  char **p = s ? realloc(*arr, ((size_t)*n + 1) * sizeof *p) : NULL;
  if (p == NULL) {
    free(s);
    return false;
  }
  *arr = p;
  p[(*n)++] = s;
  return true;
}

static void free_strings(char **arr, int n) {
  for (int i = 0; i < n; i++)
    free(arr[i]);
  free(arr);
}

static void emit_string(tr_t *t, const char *s) {
  emit(t, "\"");
  for (; *s; s++) {
    switch (*s) {
    case '"':
      emit(t, "\\\"");
      break;
    case '\\':
      emit(t, "\\\\");
      break;
    case '\n':
      emit(t, "\\n");
      break;
    case '\r':
      emit(t, "\\r");
      break;
    case '\t':
      emit(t, "\\t");
      break;
    default:
      rpg_put_bytes(&t->out, s, 1);
    }
  }
  emit(t, "\"");
}

/* The parser folds an unquoted name to lower case and keeps a quoted one as
 * written; the tree does not say which it was. A name with no upper case
 * may therefore be either, and matches any case when the exact one is
 * absent. */
static bool name_is_folded(const char *s) {
  for (; *s; s++)
    if (isupper((unsigned char)*s))
      return false;
  return true;
}

/* The index of `name` among n names `stride` bytes apart; -1 when absent,
 * -2 when a folded name matches more than one. */
static int find_name(const char *name, const void *first, int n,
                     size_t stride) {
  int found = -1;
  bool folded = name_is_folded(name);
  for (int i = 0; i < n; i++) {
    const char *have = *(const char *const *)((const char *)first + i * stride);
    if (strcmp(have, name) == 0)
      return i;
    if (folded && strcasecmp(have, name) == 0)
      found = found == -1 ? i : -2;
  }
  return found;
}

static bool same_name(const char *want, const char *have) {
  return strcmp(want, have) == 0 ||
         (name_is_folded(want) && strcasecmp(want, have) == 0);
}

static const char *ref_of(const source_t *s, int c) {
  return s->refs ? s->refs[c] : s->cols[c].name;
}

enum { COL_ABSENT = -1, COL_AMBIGUOUS = -2, COL_NO_TABLE = -3 };

/* Find column `name`, of the entry named `q` when q is given, among entries
 * lo..hi-1: the entry's index, or one of the codes above. */
static int lookup(const tr_t *t, int lo, int hi, const char *q,
                  const char *name, col_t *out) {
  int found = COL_ABSENT;
  bool table = q == NULL;
  for (int i = lo; i < hi; i++) {
    const source_t *s = &t->srcs[i];
    if (q != NULL && (s->name == NULL || !same_name(q, s->name)))
      continue;
    table = true;
    int c = find_name(name, s->cols, s->ncols, sizeof *s->cols);
    if (c == -2 || (c >= 0 && found >= 0))
      return COL_AMBIGUOUS;
    if (c >= 0) {
      found = i;
      *out = (col_t){s->cols[c].name, ref_of(s, c), s->cols[c].type};
    }
  }
  return table ? found : COL_NO_TABLE;
}

/* The message a Node wraps: its short name is the construct's name. */
static const char *node_name(const PgQuery__Node *n) {
  return n->a_const->base.descriptor->short_name;
}

static bool unsupported(tr_t *t, const char *what) {
  return fail(t, RPG_UNSUPPORTED, "%s is not supported", what);
}

static const char *string_of(const PgQuery__Node *n) {
  return n->node_case == PG_QUERY__NODE__NODE_STRING ? n->string->sval : NULL;
}

/* The column a ColumnRef names: `col`, or `tbl.col` for the FROM table. */
/* The table qualifier, NULL for none, and the column a reference names. */
static bool ref_names(const PgQuery__ColumnRef *c, const char **q,
                      const char **name) {
  *name = c->n_fields ? string_of(c->fields[c->n_fields - 1]) : NULL;
  /* schema.table.col is read as table.col: a table is in FROM once by a name */
  *q = c->n_fields >= 2 ? string_of(c->fields[c->n_fields - 2]) : NULL;
  return *name != NULL && c->n_fields <= 3 && (c->n_fields == 1 || *q != NULL) &&
         (c->n_fields < 3 || string_of(c->fields[0]) != NULL);
}

static bool column_of(tr_t *t, const PgQuery__ColumnRef *c, col_t *out) {
  const char *q, *name;
  if (!ref_names(c, &q, &name))
    return unsupported(t, "this column reference");
  switch (lookup(t, 0, t->nsrcs, q, name, out)) {
  case COL_ABSENT:
    return fail(t, RPG_NO_COLUMN, "column \"%s\" does not exist", name);
  case COL_AMBIGUOUS:
    return fail(t, RPG_AMBIGUOUS, "column reference \"%s\" is ambiguous", name);
  case COL_NO_TABLE:
    return fail(t, RPG_NO_TABLE, "missing FROM-clause entry for table \"%s\"", q);
  default:
    return true;
  }
}

/* What is under the casts of a value whose place says its type: a value
 * of INSERT, a pattern of LIKE, a count of LIMIT. A driver writes $1::int. */
static const PgQuery__Node *uncast(const PgQuery__Node *n) {
  while (n->node_case == PG_QUERY__NODE__NODE_TYPE_CAST)
    n = n->type_cast->arg;
  return n;
}

static bool is_int(int8_t type) {
  return type == RAY_U8 || type == RAY_I16 || type == RAY_I32 || type == RAY_I64;
}

static bool is_float(int8_t type) { return type == RAY_F32 || type == RAY_F64; }

static bool is_comparison(const char *op) {
  return strchr("=<>!", op[0]) != NULL;
}

/* The name of a call to one of the aggregates, or NULL. */
static const char *agg_name(const PgQuery__Node *n) {
  static const char *const aggs[] = {"count", "sum", "avg", "min", "max"};
  if (n->node_case != PG_QUERY__NODE__NODE_FUNC_CALL || n->func_call->n_funcname == 0)
    return NULL;
  const PgQuery__FuncCall *f = n->func_call;
  const char *name = string_of(f->funcname[f->n_funcname - 1]);
  for (size_t i = 0; name != NULL && i < sizeof aggs / sizeof *aggs; i++)
    if (strcmp(name, aggs[i]) == 0)
      return aggs[i];
  return NULL;
}

static bool any_agg(PgQuery__Node **nodes, size_t n);

/* Whether a function is called OVER a window anywhere in the expression. */
static bool has_over(const PgQuery__Node *n) {
  bool found = false;
  if (n == NULL)
    return false;
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_FUNC_CALL:
    /* row_number() has its own form, and tells of what it cannot do */
    found = n->func_call->over != NULL && n->func_call->n_funcname > 0 &&
            strcmp(string_of(n->func_call->funcname[n->func_call->n_funcname - 1]),
                   "row_number") != 0;
    for (size_t i = 0; i < n->func_call->n_args && !found; i++)
      found = has_over(n->func_call->args[i]);
    return found;
  case PG_QUERY__NODE__NODE_A_EXPR:
    return has_over(n->a_expr->lexpr) || has_over(n->a_expr->rexpr);
  case PG_QUERY__NODE__NODE_TYPE_CAST:
    return has_over(n->type_cast->arg);
  case PG_QUERY__NODE__NODE_COALESCE_EXPR:
    for (size_t i = 0; i < n->coalesce_expr->n_args && !found; i++)
      found = has_over(n->coalesce_expr->args[i]);
    return found;
  case PG_QUERY__NODE__NODE_CASE_EXPR:
    found = has_over(n->case_expr->defresult);
    for (size_t i = 0; i < n->case_expr->n_args && !found; i++)
      found = has_over(n->case_expr->args[i]->case_when->result) ||
              has_over(n->case_expr->args[i]->case_when->expr);
    return found;
  default:
    return false;
  }
}

/* Whether an aggregate is called anywhere in the expression. */
static bool has_agg(const PgQuery__Node *n) {
  if (n == NULL)
    return false;
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_FUNC_CALL:
    return agg_name(n) != NULL ||
           any_agg(n->func_call->args, n->func_call->n_args);
  case PG_QUERY__NODE__NODE_A_EXPR:
    return has_agg(n->a_expr->lexpr) || has_agg(n->a_expr->rexpr);
  case PG_QUERY__NODE__NODE_BOOL_EXPR:
    for (size_t i = 0; i < n->bool_expr->n_args; i++)
      if (has_agg(n->bool_expr->args[i]))
        return true;
    return false;
  case PG_QUERY__NODE__NODE_NULL_TEST:
    return has_agg(n->null_test->arg);
  case PG_QUERY__NODE__NODE_BOOLEAN_TEST:
    return has_agg(n->boolean_test->arg);
  case PG_QUERY__NODE__NODE_TYPE_CAST:
    return has_agg(n->type_cast->arg);
  case PG_QUERY__NODE__NODE_LIST:
    return any_agg(n->list->items, n->list->n_items);
  case PG_QUERY__NODE__NODE_COALESCE_EXPR:
    return any_agg(n->coalesce_expr->args, n->coalesce_expr->n_args);
  case PG_QUERY__NODE__NODE_CASE_EXPR:
    return has_agg(n->case_expr->arg) || has_agg(n->case_expr->defresult) ||
           any_agg(n->case_expr->args, n->case_expr->n_args);
  case PG_QUERY__NODE__NODE_CASE_WHEN:
    return has_agg(n->case_when->expr) || has_agg(n->case_when->result);
  default:
    return false;
  }
}

static bool any_agg(PgQuery__Node **nodes, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (has_agg(nodes[i]))
      return true;
  return false;
}

/* The scalar functions: PostgreSQL's name, rayforce's, the argument count,
 * and the result type (0: the argument's). */
static const struct {
  const char *sql;
  const char *rayfall;
  int nargs;
  int8_t type;
} scalars[] = {
    {"upper", "upper", 1, RAY_STR},   {"lower", "lower", 1, RAY_STR},
    {"btrim", "trim", 1, RAY_STR},    {"octet_length", "strlen", 1, RAY_I64},
    {"abs", "abs", 1, 0},             {"floor", "floor", 1, RAY_F64},
    {"ceil", "ceil", 1, RAY_F64},     {"ceiling", "ceil", 1, RAY_F64},
    {"sqrt", "sqrt", 1, RAY_F64},
};

/* Functions that tell of the session and the catalog, where every table
 * is in sight, one role owns everything and the encoding is UTF8. Each is
 * a constant: {arg} stands for the argument, read so that an error in it is
 * found. */
static const struct {
  const char *sql;
  int nargs;
  int8_t type;
  const char *rayfall;
} session[] = {
    {"version", 0, RAY_STR, "\"PostgreSQL 17.0 (rayforce-pg)\""},
    {"current_database", 0, RAY_STR, "\"rayforce\""},
    {"current_schema", 0, RAY_STR, "\"public\""},
    {"pg_table_is_visible", 1, RAY_BOOL, "true"},
    {"pg_get_userbyid", 1, RAY_STR, "\"rayforce\""},
    {"pg_encoding_to_char", 1, RAY_STR, "\"UTF8\""},
    {"current_user", 0, RAY_STR, "\"rayforce\""}, /* the one role */
    /* no size is known: NULL */
    {"pg_size_pretty", 1, RAY_STR, "\"\""},
    {"pg_relation_size", 1, RAY_I64, "0Nl"},
    {"pg_total_relation_size", 1, RAY_I64, "0Nl"},
    {"pg_database_size", 1, RAY_I64, "0Nl"},
    {"pg_get_partkeydef", 1, RAY_STR, "\"\""}, /* nothing is partitioned */
    {"shobj_description", 2, RAY_STR, "\"\""},
    /* Nothing has a comment: NULL. */
    {"obj_description", 1, RAY_STR, "\"\""},
    {"obj_description", 2, RAY_STR, "\"\""},
    {"col_description", 2, RAY_STR, "\"\""},
    /* Nothing is withheld from one who has connected. */
    {"has_schema_privilege", 2, RAY_BOOL, "true"},
    {"has_schema_privilege", 3, RAY_BOOL, "true"},
    {"has_table_privilege", 2, RAY_BOOL, "true"},
    {"has_table_privilege", 3, RAY_BOOL, "true"},
    {"has_any_column_privilege", 2, RAY_BOOL, "true"},
    {"has_any_column_privilege", 3, RAY_BOOL, "true"},
    {"has_database_privilege", 2, RAY_BOOL, "true"},
    {"has_database_privilege", 3, RAY_BOOL, "true"},
    {"pg_get_expr", 2, RAY_STR, "\"\""}, /* no expression is kept: NULL */
    {"pg_get_expr", 3, RAY_STR, "\"\""},
};

const rpg_pg_type_t rpg_pg_types[] = {
    {16, "bool", "boolean"},
    {21, "int2", "smallint"},
    {23, "int4", "integer"},
    {20, "int8", "bigint"},
    {700, "float4", "real"},
    {701, "float8", "double precision"},
    {25, "text", "text"},
    {1082, "date", "date"},
    {1083, "time", "time without time zone"},
    {1114, "timestamp", "timestamp without time zone"},
    {1186, "interval", "interval"},
    {2950, "uuid", "uuid"},
    {705, "unknown", "unknown"}, /* a type PostgreSQL has none for */
};
const int rpg_npg_types = sizeof rpg_pg_types / sizeof *rpg_pg_types;

const rpg_setting_t rpg_settings[] = {
    {"server_version", "17.0"},
    {"server_version_num", "170000"},
    {"server_encoding", "UTF8"},
    {"client_encoding", "UTF8"},
    {"DateStyle", "ISO, MDY"},
    {"integer_datetimes", "on"},
    {"standard_conforming_strings", "on"},
    {"search_path", "\"$user\", public"},
    {"max_identifier_length", "63"},
    {"max_index_keys", "32"},
    /* every statement is its own transaction */
    {"transaction_isolation", "read committed"},
    {"default_transaction_isolation", "read committed"},
    {"TimeZone", "UTC"}, /* there is no type with a time zone */
};
const int rpg_nsettings = sizeof rpg_settings / sizeof *rpg_settings;

/* The value of a setting, whatever the case of its name; NULL: none. */
static const char *setting(const char *name) {
  for (int i = 0; i < rpg_nsettings; i++)
    if (strcasecmp(rpg_settings[i].name, name) == 0)
      return rpg_settings[i].value;
  return NULL;
}

/* The operator's name: a plain one, or one written OPERATOR(pg_catalog.x). */
static const char *op_name(const PgQuery__AExpr *e) {
  if (e->n_name == 2 && string_of(e->name[0]) != NULL &&
      strcmp(string_of(e->name[0]), "pg_catalog") == 0)
    return string_of(e->name[1]);
  return e->n_name == 1 ? string_of(e->name[0]) : NULL;
}

static const char *func_name(const PgQuery__FuncCall *f) {
  const char *name = f->n_funcname ? string_of(f->funcname[f->n_funcname - 1]) : NULL;
  return name ? name : "";
}

/* Whether a number's text is an integer's: digits, a minus before them
 * when the parser folded one in. */
static bool is_whole(const char *s) {
  s += *s == '-';
  return *s != '\0' && s[strspn(s, "0123456789")] == '\0';
}

static bool is_regtype(const PgQuery__TypeName *tn);
static bool is_regproc(const PgQuery__TypeCast *c);
static bool query_empty(const tr_t *t, const PgQuery__SelectStmt *s);
static bool reads(tr_t *t, bool catalog);
static int8_t sub_type(tr_t *t, const PgQuery__SelectStmt *s);
static void emit_sub(tr_t *t, char *text);
static bool inner_only(tr_t *t, const PgQuery__SelectStmt *s, PgQuery__Node *expr, bool as_where,
                       int8_t *type);

/* The rayforce type a PostgreSQL type name stands for, 0 when none does. */
static int8_t type_named(const PgQuery__TypeName *tn) {
  static const struct {
    const char *name;
    int8_t type;
  } types[] = {
      {"int2", RAY_I16},        {"int4", RAY_I32},      {"int8", RAY_I64},
      {"float4", RAY_F32},      {"float8", RAY_F64},    {"text", RAY_STR},
      {"varchar", RAY_STR},     {"bpchar", RAY_STR},    {"bool", RAY_BOOL},
      {"date", RAY_DATE},       {"time", RAY_TIME},     {"timestamp", RAY_TIMESTAMP},
      {"interval", RAY_TIMESPAN}, {"uuid", RAY_GUID},
  };
  const char *name = tn->n_names ? string_of(tn->names[tn->n_names - 1]) : NULL;
  if (name == NULL || tn->n_array_bounds > 0 || tn->setof || tn->pct_type)
    return 0;
  for (size_t i = 0; i < sizeof types / sizeof *types; i++)
    if (strcmp(name, types[i].name) == 0)
      return types[i].type;
  return 0;
}

static const char *type_symbol(int8_t type) {
  static const char *const symbols[] = {
      [RAY_BOOL] = "'B8",        [RAY_U8] = "'U8",   [RAY_I16] = "'I16",
      [RAY_I32] = "'I32",        [RAY_I64] = "'I64", [RAY_F32] = "'F32",
      [RAY_F64] = "'F64",        [RAY_DATE] = "'DATE", [RAY_TIME] = "'TIME",
      [RAY_TIMESTAMP] = "'TIMESTAMP", [RAY_GUID] = "'GUID", [RAY_SYM] = "'SYM",
      [RAY_STR] = "'STR",        [RAY_TIMESPAN] = "'TIMESPAN",
  };
  return type >= 0 && type <= RAY_TIMESPAN ? symbols[type] : NULL;
}

static bool is_text(int8_t type) { return type == RAY_STR || type == RAY_SYM; }

static bool is_string_const(const PgQuery__Node *n) {
  return n->node_case == PG_QUERY__NODE__NODE_A_CONST && !n->a_const->isnull &&
         n->a_const->val_case == PG_QUERY__A__CONST__VAL_SVAL;
}

/* The last name of a column reference; NULL when `n` is none. */
static const char *column_name(const PgQuery__Node *n) {
  if (n == NULL || n->node_case != PG_QUERY__NODE__NODE_COLUMN_REF ||
      n->column_ref->n_fields == 0)
    return NULL;
  return string_of(n->column_ref->fields[n->column_ref->n_fields - 1]);
}

/* row_number() OVER (PARTITION BY a.attrelid ORDER BY a.attnum), by which a
 * driver numbers the columns of each table: its ORDER BY item, or NULL when
 * `n` is not that. In this catalog no column is dropped, so the columns of
 * a table are numbered 1, 2, ... already: the number is attnum itself. */
static const PgQuery__Node *column_number(const PgQuery__Node *n) {
  if (n->node_case != PG_QUERY__NODE__NODE_FUNC_CALL || n->func_call->over == NULL)
    return NULL;
  const PgQuery__FuncCall *f = n->func_call;
  const PgQuery__WindowDef *w = f->over;
  const char *name = func_name(f);
  if (name == NULL || strcmp(name, "row_number") != 0 || f->n_args != 0 ||
      w->n_partition_clause != 1 || w->n_order_clause != 1 ||
      w->order_clause[0]->node_case != PG_QUERY__NODE__NODE_SORT_BY)
    return NULL;
  const PgQuery__SortBy *by = w->order_clause[0]->sort_by;
  const char *part = column_name(w->partition_clause[0]), *ord = column_name(by->node);
  if (part == NULL || ord == NULL || strcmp(part, "attrelid") != 0 ||
      strcmp(ord, "attnum") != 0 || by->sortby_dir == PG_QUERY__SORT_BY_DIR__SORTBY_DESC)
    return NULL;
  return by->node;
}

/* CURRENT_CATALOG and CURRENT_SCHEMA, which SQL writes with no brackets:
 * the name of the session function that answers one, or NULL. */
static const char *value_function(const PgQuery__Node *n) {
  if (n->node_case != PG_QUERY__NODE__NODE_SQLVALUE_FUNCTION)
    return NULL;
  switch (n->sqlvalue_function->op) {
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_CATALOG:
    return "current_database";
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_SCHEMA:
    return "current_schema";
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_USER:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_ROLE:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_SESSION_USER:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_USER:
    return "current_user";
  default:
    return NULL;
  }
}

/* CURRENT_DATE, LOCALTIME and the rest that tell the time, written with no
 * brackets: the Rayfall that answers one and its type, or NULL. The clock
 * is rayforce's, in UTC: a timestamp here carries no zone. */
/* The time is read once for a statement, and is _clk all through it. */
static const char *clock_function(const PgQuery__Node *n, int8_t *type) {
  if (n->node_case != PG_QUERY__NODE__NODE_SQLVALUE_FUNCTION)
    return NULL;
  switch (n->sqlvalue_function->op) {
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_DATE:
    *type = RAY_DATE;
    return "(as 'DATE _clk)";
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIME:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIME_N:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIME:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIME_N:
    *type = RAY_TIME;
    return "(as 'TIME _clk)";
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIMESTAMP:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIMESTAMP_N:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIMESTAMP:
  case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIMESTAMP_N:
    *type = RAY_TIMESTAMP;
    return "_clk";
  default:
    return NULL;
  }
}

/* now() and the functions that are it by another name. */
static bool is_now(const PgQuery__FuncCall *f, const char *name) {
  return f->n_args == 0 && f->over == NULL &&
         (strcmp(name, "now") == 0 || strcmp(name, "transaction_timestamp") == 0 ||
          strcmp(name, "statement_timestamp") == 0 || strcmp(name, "clock_timestamp") == 0);
}

/* The time as it is now, by any of its names. */
static bool is_clock(const PgQuery__Node *n) {
  int8_t type;
  return clock_function(n, &type) != NULL ||
         (n->node_case == PG_QUERY__NODE__NODE_FUNC_CALL && func_name(n->func_call) != NULL &&
          is_now(n->func_call, func_name(n->func_call)));
}

/* The rayforce type an expression evaluates to; 0 when it is not known, and
 * for a string literal, whose type PostgreSQL takes from where it stands. */
static bool is_number(int8_t type) { return is_int(type) || is_float(type); }

/* The type the branches of a CASE or the arguments of a COALESCE come to,
 * one more of them counted in: their own where they agree; of numbers
 * that differ double precision if one is a float, and bigint if none is.
 * What is neither is left to the first, and to rayforce to refuse. */
static int8_t common_type(int8_t so_far, int8_t next) {
  if (so_far == 0 || next == 0 || so_far == next)
    return so_far ? so_far : next;
  if (is_number(so_far) && is_number(next))
    return is_float(so_far) || is_float(next) ? RAY_F64 : RAY_I64;
  return so_far;
}

static int8_t type_of(tr_t *t, const PgQuery__Node *n) {
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_PARAM_REF: {
    int i = n->param_ref->number;
    return i >= 1 && i <= t->res->nparams ? t->res->ptypes[i - 1] : 0;
  }
  case PG_QUERY__NODE__NODE_A_CONST: {
    const PgQuery__AConst *c = n->a_const;
    if (c->isnull)
      return 0;
    switch (c->val_case) {
    case PG_QUERY__A__CONST__VAL_IVAL:
      return RAY_I64;
    case PG_QUERY__A__CONST__VAL_FVAL:
      return is_whole(c->fval->fval) ? RAY_I64 : RAY_F64;
    case PG_QUERY__A__CONST__VAL_BOOLVAL:
      return RAY_BOOL;
    default:
      return 0;
    }
  }
  case PG_QUERY__NODE__NODE_COLUMN_REF: {
    const char *q, *name;
    col_t c;
    return ref_names(n->column_ref, &q, &name) &&
                   lookup(t, 0, t->nsrcs, q, name, &c) >= 0
               ? c.type
               : 0;
  }
  case PG_QUERY__NODE__NODE_A_EXPR: {
    const PgQuery__AExpr *e = n->a_expr;
    const char *op = op_name(e);
    if (e->kind == PG_QUERY__A__EXPR__KIND__AEXPR_NULLIF)
      return type_of(t, e->lexpr);
    if (e->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP)
      return RAY_BOOL; /* LIKE, IN, BETWEEN */
    if (op == NULL)
      return 0;
    if (is_comparison(op) || strcmp(op, "~") == 0 || strcmp(op, "!~") == 0)
      return RAY_BOOL;
    if (strcmp(op, "||") == 0) /* an array column with anything is an array */
      return e->lexpr != NULL && e->lexpr->node_case == PG_QUERY__NODE__NODE_COLUMN_REF &&
                     type_of(t, e->lexpr) == RAY_LIST
                 ? RAY_LIST
                 : RAY_STR;
    int8_t r = type_of(t, e->rexpr);
    if (e->lexpr == NULL)
      return r; /* -x is of the type of x */
    int8_t l = type_of(t, e->lexpr);
    /* what is taken from a date or a time, and is of no type of its own,
     * is one more of them */
    if (strcmp(op, "-") == 0 && (l == 0) != (r == 0) &&
        (is_string_const(l ? e->rexpr : e->lexpr) ||
         (l ? e->rexpr : e->lexpr)->node_case == PG_QUERY__NODE__NODE_PARAM_REF))
      l = r = l ? l : r;
    if (strcmp(op, "-") == 0 && l == r && l == RAY_DATE)
      return RAY_I32; /* the days between */
    if (strcmp(op, "-") == 0 && l == r && (l == RAY_TIMESTAMP || l == RAY_TIME))
      return RAY_TIMESPAN;
    if (strcmp(op, "+") == 0 &&
        ((l == RAY_DATE && r == RAY_TIME) || (l == RAY_TIME && r == RAY_DATE)))
      return RAY_TIMESTAMP;
    if (l == RAY_TIMESPAN || r == RAY_TIMESPAN) {
      /* an interval moves a date or a timestamp to a timestamp, and a
       * time to a time; of a number it is so many times itself */
      int8_t other = l == RAY_TIMESPAN ? r : l;
      return other == RAY_DATE || other == RAY_TIMESTAMP ? RAY_TIMESTAMP
             : other == RAY_TIME                         ? RAY_TIME
                                                         : RAY_TIMESPAN;
    }
    if (is_float(l) || is_float(r))
      return RAY_F64;
    if (is_int(l) && is_int(r))
      return RAY_I64;
    if (is_int(l) && r != 0)
      return r; /* 1 + a date */
    return l ? l : r;
  }
  case PG_QUERY__NODE__NODE_BOOL_EXPR:
  case PG_QUERY__NODE__NODE_NULL_TEST:
  case PG_QUERY__NODE__NODE_BOOLEAN_TEST:
    return RAY_BOOL;
  case PG_QUERY__NODE__NODE_TYPE_CAST:
    return is_regtype(n->type_cast->type_name) || is_regproc(n->type_cast)
               ? RAY_STR
               : type_named(n->type_cast->type_name);
  case PG_QUERY__NODE__NODE_COLLATE_CLAUSE:
    return type_of(t, n->collate_clause->arg);
  case PG_QUERY__NODE__NODE_A_INDIRECTION:
    return RAY_STR;
  case PG_QUERY__NODE__NODE_SUB_LINK: {
    const PgQuery__SubLink *l = n->sub_link;
    if (l->sub_link_type != PG_QUERY__SUB_LINK_TYPE__EXPR_SUBLINK)
      return RAY_BOOL;
    if (l->subselect->node_case != PG_QUERY__NODE__NODE_SELECT_STMT ||
        query_empty(t, l->subselect->select_stmt))
      return RAY_STR;
    return sub_type(t, l->subselect->select_stmt);
  }
  case PG_QUERY__NODE__NODE_COALESCE_EXPR: {
    int8_t ty = 0;
    for (size_t i = 0; i < n->coalesce_expr->n_args; i++)
      ty = common_type(ty, type_of(t, n->coalesce_expr->args[i]));
    return ty;
  }
  case PG_QUERY__NODE__NODE_CASE_EXPR: {
    const PgQuery__CaseExpr *c = n->case_expr;
    bool text = false;
    int8_t ty = 0;
    for (size_t i = 0; i <= c->n_args; i++) {
      const PgQuery__Node *r = i < c->n_args ? c->args[i]->case_when->result
                                             : c->defresult;
      ty = common_type(ty, r ? type_of(t, r) : 0);
      text = text || (r != NULL && is_string_const(r));
    }
    return ty ? ty : text ? RAY_STR : 0;
  }
  case PG_QUERY__NODE__NODE_SQLVALUE_FUNCTION: {
    int8_t clock = 0;
    (void)clock_function(n, &clock);
    return clock ? clock : value_function(n) != NULL ? RAY_STR : 0;
  }
  case PG_QUERY__NODE__NODE_FUNC_CALL: {
    if (column_number(n) != NULL)
      return RAY_I64;
    const char *agg = agg_name(n);
    const PgQuery__FuncCall *f = n->func_call;
    const char *fn = func_name(f);
    if (agg == NULL && (is_now(f, fn) || strcmp(fn, "date_trunc") == 0 ||
                        strcmp(fn, "to_timestamp") == 0))
      return RAY_TIMESTAMP;
    if (agg == NULL && (strcmp(fn, "extract") == 0 || strcmp(fn, "date_part") == 0))
      return RAY_F64;
    if (agg == NULL && (strcmp(fn, "round") == 0 || strcmp(fn, "substr") == 0 ||
                        strcmp(fn, "substring") == 0))
      return fn[0] == 'r' ? RAY_F64 : RAY_STR;
    if (agg == NULL && (strcmp(fn, "format_type") == 0 || strcmp(fn, "replace") == 0 ||
                        strcmp(fn, "format") == 0 ||
                        strcmp(fn, "current_setting") == 0 ||
                        strcmp(fn, "array_to_string") == 0))
      return RAY_STR;
    if (agg == NULL && strcmp(fn, "array_length") == 0)
      return RAY_I32;
    for (size_t i = 0; agg == NULL && i < sizeof session / sizeof *session; i++)
      if (strcmp(fn, session[i].sql) == 0)
        return session[i].type;
    for (size_t i = 0; agg == NULL && i < sizeof scalars / sizeof *scalars; i++)
      if (strcmp(fn, scalars[i].sql) == 0)
        return scalars[i].type ? scalars[i].type
                               : f->n_args ? type_of(t, f->args[0]) : 0;
    if (agg == NULL)
      return 0;
    if (strcmp(agg, "count") == 0)
      return RAY_I64;
    if (strcmp(agg, "avg") == 0)
      return RAY_F64;
    int8_t arg = n->func_call->n_args == 1 ? type_of(t, n->func_call->args[0]) : 0;
    if (strcmp(agg, "sum") == 0)
      return is_float(arg) ? RAY_F64 : is_int(arg) ? RAY_I64 : 0;
    return arg;
  }
  default:
    return 0;
  }
}

/* n decimal digits at *s as a number, moving *s past them. */
static bool digits(const char **s, int n, int *out) {
  *out = 0;
  for (int i = 0; i < n; i++, (*s)++) {
    if (!isdigit((unsigned char)**s))
      return false;
    *out = *out * 10 + (**s - '0');
  }
  return true;
}

/* The digits behind a point at *s as the fraction they are, moving *s past
 * them; 0 where there is no point. */
static double fraction(const char **s) {
  double part = 0, place = 0.1;
  if (**s != '.')
    return 0;
  for ((*s)++; isdigit((unsigned char)**s); (*s)++, place /= 10)
    part += (**s - '0') * place;
  return part;
}

/* An interval as PostgreSQL writes one, in nanoseconds: "1 day 02:03:04.5",
 * "90 minutes", "-1 week", "3 hours ago"; a number alone is seconds. False
 * when it is none, or too long; *calendar when it speaks of months or
 * years, which are no fixed length of time. */
static bool interval_ns(const char *s, int64_t *out, bool *calendar) {
  static const struct {
    const char *names;
    int64_t ns;
  } units[] = {
      {" us usec usecs microsecond microseconds ", 1000},
      {" ms msec msecs millisecond milliseconds ", 1000000},
      {" s sec secs second seconds ", 1000000000},
      {" m min mins minute minutes ", INT64_C(60000000000)},
      {" h hr hrs hour hours ", INT64_C(3600000000000)},
      {" d day days ", INT64_C(86400000000000)},
      {" w week weeks ", INT64_C(604800000000000)},
      {" mon mons month months y yr yrs year years decade decades dec decs century centuries "
       "c cent millennium millennia mil mils ",
       0},
  };
  int64_t total = 0;
  bool any = false;
  *calendar = false;
  for (;;) {
    while (*s == ' ')
      s++;
    if (*s == '\0')
      break;
    if (any && strcasecmp(s, "ago") == 0) {
      total = -total;
      break;
    }
    bool minus = *s == '-';
    if (*s == '-' || *s == '+')
      s++;
    /* a number has a digit, before its point or after */
    if (!isdigit((unsigned char)*s) && !(*s == '.' && isdigit((unsigned char)s[1])))
      return false;
    char *end;
    errno = 0;
    long long whole = isdigit((unsigned char)*s) ? strtoll(s, &end, 10) : (end = (char *)s, 0);
    if (errno == ERANGE)
      return false;
    double part = 0;
    int64_t ns = 1000000000;
    s = end;
    if (*s == ':') { /* hours:minutes, and seconds if they are there */
      int min, sec = 0;
      s++;
      if (!digits(&s, 2, &min) || min > 59)
        return false;
      if (*s == ':' && (s++, !digits(&s, 2, &sec) || sec > 59))
        return false;
      part = fraction(&s);
      if (__builtin_mul_overflow(whole, 3600, &whole) ||
          __builtin_add_overflow(whole, min * 60 + sec, &whole))
        return false;
    } else {
      part = fraction(&s);
      while (*s == ' ')
        s++;
      size_t len = 0;
      while (isalpha((unsigned char)s[len]))
        len++;
      char word[16];
      if (len == 0 && *s != '\0')
        return false; /* a number with no unit is the last thing said */
      if (len > 0) {
        if (len > sizeof word - 3)
          return false;
        word[0] = ' ';
        for (size_t i = 0; i < len; i++)
          word[i + 1] = (char)tolower((unsigned char)s[i]);
        word[len + 1] = ' ';
        word[len + 2] = '\0';
        size_t u = 0;
        while (u < sizeof units / sizeof *units && strstr(units[u].names, word) == NULL)
          u++;
        if (u == sizeof units / sizeof *units)
          return false;
        ns = units[u].ns;
        *calendar = *calendar || ns == 0;
        s += len;
      }
    }
    int64_t span;
    if (__builtin_mul_overflow((int64_t)whole, ns, &span) ||
        __builtin_add_overflow(span, (int64_t)llround(part * (double)ns), &span) ||
        (minus ? __builtin_sub_overflow(total, span, &total)
               : __builtin_add_overflow(total, span, &total)))
      return false;
    any = true;
  }
  *out = total;
  return any;
}

static bool date_text(const char **s, char *out, size_t cap) {
  int y, m, d;
  if (!digits(s, 4, &y) || *(*s)++ != '-' || !digits(s, 2, &m) ||
      *(*s)++ != '-' || !digits(s, 2, &d) || y < 1 || m < 1 || m > 12 || d < 1)
    return false; /* there is no year 0 */
  /* rayforce reads the 31st of February as a day of March */
  bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  if (d > (m == 2 ? 28 + leap : 30 + ((m + (m > 7)) & 1)))
    return false;
  snprintf(out, cap, "%04d.%02d.%02d", y, m, d);
  return true;
}

/* hh:mm[:ss[.f...]] with the fraction padded or cut to `frac` digits. */
static bool time_text(const char **s, int frac, char *out, size_t cap) {
  int h, m, sec = 0;
  char f[10] = "000000000";
  if (!digits(s, 2, &h) || **s != ':') /* which may be the end: not passed */
    return false;
  (*s)++;
  if (!digits(s, 2, &m) || h > 23 || m > 59)
    return false;
  if (**s == ':') {
    (*s)++;
    if (!digits(s, 2, &sec) || sec > 59)
      return false;
    if (**s == '.') {
      (*s)++;
      int i = 0;
      for (; isdigit((unsigned char)**s); (*s)++)
        if (i < 9)
          f[i++] = **s;
      if (i == 0)
        return false;
    }
  }
  snprintf(out, cap, "%02d:%02d:%02d.%.*s", h, m, sec, frac, f);
  return true;
}

/* Pass a time zone, " +02", "+05:30" or "Z": a date and a timestamp without
 * time zone are read as written and the zone dropped, as PostgreSQL does. */
static void skip_zone(const char **s) {
  const char *p = *s;
  int n;
  while (*p == ' ')
    p++;
  if (*p == 'Z' || *p == 'z') {
    p++;
  } else if (*p == '+' || *p == '-') {
    p++;
    if (!digits(&p, 2, &n))
      return;
    while (*p == ':' && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]))
      p += 3;
  } else {
    return;
  }
  *s = p;
}

/* A string literal standing where a value of `type` is expected, as
 * PostgreSQL reads it: in that type's input syntax (ISO forms only). */
static void tr_literal(tr_t *t, const char *s, int8_t type) {
  char a[16], b[24];
  const char *p = s;
  switch (type) {
  case RAY_DATE:
    if (date_text(&p, a, sizeof a) && (skip_zone(&p), *p == '\0')) {
      emit(t, a);
      return;
    }
    fail(t, RPG_BAD_DATETIME, "invalid input syntax for type date: \"%s\"", s);
    return;
  case RAY_TIME:
    if (time_text(&p, 9, b, sizeof b) && *p == '\0') {
      /* rayforce keeps a time to the millisecond */
      if (strcmp(b + 12, "000000") != 0) {
        unsupported(t, "a time more precise than a millisecond");
        return;
      }
      b[12] = '\0';
      emit(t, b);
      return;
    }
    fail(t, RPG_BAD_DATETIME, "invalid input syntax for type time: \"%s\"", s);
    return;
  case RAY_TIMESTAMP:
    if (date_text(&p, a, sizeof a)) {
      bool ok = true;
      strcpy(b, "00:00:00.000000000");
      if ((*p == ' ' || *p == 'T') && isdigit((unsigned char)p[1])) {
        p++;
        ok = time_text(&p, 9, b, sizeof b);
      }
      skip_zone(&p);
      /* A timestamp is nanoseconds from the year 2000 in 64 bits: some 292
       * years either way. */
      int y = atoi(a), m = atoi(a + 5), d = atoi(a + 8);
      long long era = (y - (m <= 2)) / 400, yoe = (y - (m <= 2)) - era * 400;
      long long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 +
                       (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1 - 730425;
      long long secs = days * 86400 + atoi(b) * 3600 + atoi(b + 3) * 60 + atoi(b + 6);
      if (ok && *p == '\0' && (secs > 9223372036LL || days < -106751)) { /* whole days, before 2000 */
        fail(t, "22008", "timestamp out of range: \"%s\"", s);
        return;
      }
      if (ok && *p == '\0') {
        emit(t, a);
        emit(t, "D");
        emit(t, b);
        return;
      }
    }
    fail(t, RPG_BAD_DATETIME, "invalid input syntax for type timestamp: \"%s\"",
         s);
    return;
  case RAY_BOOL: {
    static const char *const yes[] = {"t", "true", "y", "yes", "on", "1"};
    static const char *const no[] = {"f", "false", "n", "no", "off", "0"};
    for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) {
      if (strcasecmp(s, yes[i]) == 0) {
        emit(t, "true");
        return;
      }
      if (strcasecmp(s, no[i]) == 0) {
        emit(t, "false");
        return;
      }
    }
    fail(t, RPG_BAD_TEXT, "invalid input syntax for type boolean: \"%s\"", s);
    return;
  }
  case RAY_GUID:
    emit(t, "(as 'GUID ");
    emit_string(t, s);
    emit(t, ")");
    return;
  case RAY_TIMESPAN: {
    int64_t ns;
    bool calendar;
    char span[48];
    if (!interval_ns(s, &ns, &calendar)) {
      fail(t, RPG_BAD_DATETIME, "invalid input syntax for type interval: \"%s\"", s);
    } else if (calendar) {
      unsupported(t, "an interval of months or years");
    } else {
      snprintf(span, sizeof span, "(as 'TIMESPAN %lld)", (long long)ns);
      emit(t, span);
    }
    return;
  }
  default:
    break;
  }
  if (is_int(type) || is_float(type)) {
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    bool beyond = errno == ERANGE; /* too great, or too near to nothing */
    bool whole = s[strspn(s, "+-0123456789")] == '\0';
    /* strtod reads more than a decimal number: names and hexadecimal. */
    if (*s != '\0' && *end == '\0' && is_float(type) && (v != v || v - v != 0)) {
      unsupported(t, "NaN or Infinity");
      return;
    }
    if (*s == '\0' || *end != '\0' || (is_int(type) && !whole) ||
        s[strspn(s, "+-0123456789.eE")] != '\0') {
      fail(t, RPG_BAD_TEXT, "invalid input syntax for type %s: \"%s\"",
           is_int(type) ? "integer" : "double precision", s);
      return;
    }
    errno = 0;
    long long i = whole ? strtoll(s, NULL, 10) : 0;
    const char *name = whole && is_int(type) &&
                               (errno == ERANGE || (type == RAY_I32 && i != (int32_t)i) ||
                                (type == RAY_I16 && i != (int16_t)i))
                           ? (type == RAY_I16 ? "smallint" : type == RAY_I32 ? "integer" : "bigint")
                       : is_float(type) && beyond ? "double precision"
                       : type == RAY_F32 && fabs(v) >= 0x1.ffffffp+127 ? "real"
                                                                        : NULL;
    if (name != NULL) {
      fail(t, "22003", "value \"%s\" is out of range for type %s", s, name);
      return;
    }
    if (whole) {
      emit(t, *s == '+' ? s + 1 : s);
    } else {
      snprintf(b, sizeof b, "%.17g", v);
      emit(t, b);
    }
    return;
  }
  emit_string(t, s);
}

static void tr_expr(tr_t *t, const PgQuery__Node *n, int8_t hint);

/* A parameter, standing where a value of `type` is expected: note the type
 * and write a value of it, for the text to be whole. */
static void tr_param(tr_t *t, const PgQuery__ParamRef *p, int8_t type) {
  rpg_sql_t *r = t->res;
  if (!t->describe || p->number < 1 || p->number > 65535) {
    fail(t, RPG_NO_PARAM, "there is no parameter $%d", p->number);
    return;
  }
  if (p->number > r->nparams) {
    int8_t *types = realloc(r->ptypes, (size_t)p->number * sizeof *types);
    if (types == NULL) {
      fail(t, RPG_OOM, "out of memory");
      return;
    }
    memset(types + r->nparams, 0, (size_t)(p->number - r->nparams));
    r->ptypes = types;
    r->nparams = p->number;
  }
  if (r->ptypes[p->number - 1] == 0)
    r->ptypes[p->number - 1] = type;
  emit(t, is_text(type) || type == 0 ? "\"\"" : type == RAY_BOOL ? "false" : "0Nl");
}

/* A NULL of a known type; rayforce has no untyped one to put in a column. */
/* rayforce's NULL of a uuid is the uuid of all zeros. */
#define NIL_UUID "\"00000000-0000-0000-0000-000000000000\""

static void tr_null(tr_t *t, int8_t type) {
  const char *null = type == RAY_I64         ? "0Nl"
                     : type == RAY_I32       ? "0Ni"
                     : type == RAY_I16       ? "0Nh"
                     : type == RAY_F64       ? "0Nf"
                     : type == RAY_F32       ? "0Ne"
                     : type == RAY_DATE      ? "0Nd"
                     : type == RAY_TIME      ? "0Nt"
                     : type == RAY_TIMESTAMP ? "0Np"
                     : type == RAY_TIMESPAN  ? "0Nn"
                     : type == RAY_GUID      ? "(as 'GUID " NIL_UUID ")"
                     : is_text(type) || type == 0 ? "\"\"" /* as PostgreSQL: text */
                                                  : NULL;
  if (null != NULL)
    emit(t, null);
  else
    unsupported(t, "a NULL of this type");
}

/* An expression as owned Rayfall text, written as the current output would
 * be; NULL, with the failure reported, when it does not translate. */
static char *capture(tr_t *t, const PgQuery__Node *n, int8_t hint) {
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  tr_expr(t, n, hint);
  rpg_put_bytes(&t->out, "", 1);
  rpg_buf_t text = swap_out(t, saved);
  if (!t->failed && text.oom)
    fail(t, RPG_OOM, "out of memory");
  if (t->failed) {
    rpg_buf_free(&text);
    return NULL;
  }
  return (char *)text.data;
}

/* A branch of a CASE or an argument of a COALESCE, as the type they come
 * to together: a number of another type is made that. */
static void tr_branch(tr_t *t, const PgQuery__Node *n, int8_t ty) {
  int8_t own = type_of(t, n);
  bool other = own != 0 && own != ty && is_number(own) && is_number(ty);
  if (other) {
    emit(t, "(as ");
    emit(t, type_symbol(ty));
    emit(t, " ");
  }
  tr_expr(t, n, ty);
  if (other)
    emit(t, ")");
}

/* Some translations write an operand more than once. One that is more
 * than a name or a constant is then written once, as the argument of a
 * function, and `param` stands for it: written out each time, every level
 * of nesting would multiply the text. A parameter begins with an
 * underscore, as no name written in SQL reaches Rayfall doing. What to
 * write for the operand `x` is returned; let_end closes what this began,
 * and frees `x`. */
static const char *let(tr_t *t, const char *x, const char *param) {
  if (x == NULL || x[0] != '(')
    return x;
  emit(t, "((fn [");
  emit(t, param);
  emit(t, "] ");
  return param;
}

static void let_end(tr_t *t, char *x, const char *as) {
  if (x != NULL && as != x) {
    emit(t, ") ");
    emit(t, x);
    emit(t, ")");
  }
  free(x);
}

static void emit_all(tr_t *t, const char *const *parts, size_t n) {
  for (size_t i = 0; i < n; i++)
    emit(t, parts[i]);
}
#define EMIT(t, ...)                                                           \
  emit_all(t, (const char *const[]){__VA_ARGS__},                              \
           sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *))

/* A LIKE pattern as rayforce's glob: % is *, _ is ?, a backslash takes the
 * next character literally, and glob's own specials are bracketed. */
static void tr_like_pattern(tr_t *t, const char *p) {
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  for (; *p; p++) {
    if (*p == '%')
      emit(t, "*");
    else if (*p == '_')
      emit(t, "?");
    else {
      if (*p == '\\' && p[1] != '\0')
        p++;
      char lit[4] = {'[', *p, ']', '\0'};
      if (strchr("*?[", *p) != NULL)
        emit(t, lit);
      else
        rpg_put_bytes(&t->out, p, 1);
    }
  }
  rpg_put_bytes(&t->out, "", 1);
  rpg_buf_t glob = swap_out(t, saved);
  if (glob.oom)
    fail(t, RPG_OOM, "out of memory");
  else
    emit_string(t, (char *)glob.data);
  rpg_buf_free(&glob);
}

/* The text of a string constant, or of upper() or lower() of one, in ASCII
 * as rayforce's are; owned, NULL when `n` is neither. An ORM writes
 * UPPER(x) LIKE UPPER('%a%'), and rayforce's upper of a constant is a symbol. */
static char *const_text(const PgQuery__Node *n) {
  int fold = 0;
  n = uncast(n);
  /* '%' || 'a' || '%', which is what an ORM's contains() is once its
   * parameter has a value */
  if (n->node_case == PG_QUERY__NODE__NODE_A_EXPR &&
      n->a_expr->kind == PG_QUERY__A__EXPR__KIND__AEXPR_OP && n->a_expr->n_name == 1 &&
      n->a_expr->lexpr != NULL && strcmp(string_of(n->a_expr->name[0]), "||") == 0) {
    char *l = const_text(n->a_expr->lexpr), *r = const_text(n->a_expr->rexpr);
    char *both = l != NULL && r != NULL ? malloc(strlen(l) + strlen(r) + 1) : NULL;
    if (both != NULL) {
      strcpy(both, l);
      strcat(both, r);
    }
    free(l);
    free(r);
    return both;
  }
  if (n->node_case == PG_QUERY__NODE__NODE_FUNC_CALL && n->func_call->n_args == 1 &&
      n->func_call->over == NULL) {
    const char *name = func_name(n->func_call);
    fold = name == NULL ? 0 : strcmp(name, "upper") == 0 ? 1 : strcmp(name, "lower") == 0 ? -1 : 0;
    if (fold == 0)
      return NULL;
    n = uncast(n->func_call->args[0]);
  }
  if (!is_string_const(n))
    return NULL;
  char *s = strdup(n->a_const->sval->sval);
  for (char *p = s; s != NULL && fold != 0 && *p != '\0'; p++)
    *p = (char)(fold > 0 ? (*p >= 'a' && *p <= 'z' ? *p - 32 : *p)
                         : (*p >= 'A' && *p <= 'Z' ? *p + 32 : *p));
  return s;
}

/* The elements of an array written as text, {1,2,"a b",NULL}, as string
 * constants: what a driver sends for a list. */
typedef struct {
  PgQuery__Node **items;
  PgQuery__Node *nodes;
  PgQuery__AConst *consts;
  PgQuery__String *strings;
  char *text; /* the elements, one after another */
  size_t n;
} array_t;

static void array_free(array_t *a) {
  free(a->items);
  free(a->nodes);
  free(a->consts);
  free(a->strings);
  free(a->text);
  memset(a, 0, sizeof *a);
}

static bool array_items(tr_t *t, const char *s, array_t *a) {
  size_t len = strlen(s), cap = len / 2 + 2;
  while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\n'))
    len--;
  while (len > 0 && (*s == ' ' || *s == '\n'))
    s++, len--;
  a->items = calloc(cap, sizeof *a->items);
  a->nodes = calloc(cap, sizeof *a->nodes);
  a->consts = calloc(cap, sizeof *a->consts);
  a->strings = calloc(cap, sizeof *a->strings);
  a->text = malloc(len + cap + 1);
  if (a->items == NULL || a->nodes == NULL || a->consts == NULL || a->strings == NULL ||
      a->text == NULL) {
    array_free(a);
    return fail(t, RPG_OOM, "out of memory");
  }
  bool ok = len >= 2 && s[0] == '{' && s[len - 1] == '}';
  char *w = a->text;
  size_t i = 1;
  while (ok && i < len - 1) {
    while (i < len - 1 && s[i] == ' ')
      i++;
    char *start = w;
    bool quoted = s[i] == '"';
    if (quoted) {
      for (i++; i < len - 1 && s[i] != '"'; i++) {
        if (s[i] == '\\' && i + 1 < len - 1)
          i++;
        *w++ = s[i];
      }
      ok = i < len - 1; /* the closing quote */
      i++;
    } else {
      for (; i < len - 1 && s[i] != ','; i++) {
        ok = ok && s[i] != '{' && s[i] != '}' && s[i] != '"'; /* one dimension */
        if (s[i] == '\\' && i + 1 < len - 1)
          i++;
        *w++ = s[i];
      }
      while (w > start && w[-1] == ' ')
        w--;
      ok = ok && w > start;
    }
    *w++ = '\0';
    while (i < len - 1 && s[i] == ' ')
      i++;
    ok = ok && (i == len - 1 || (s[i] == ',' && i + 1 < len - 1));
    i++;
    if (!ok)
      break;
    static const PgQuery__Node node0 = PG_QUERY__NODE__INIT;
    static const PgQuery__AConst const0 = PG_QUERY__A__CONST__INIT;
    static const PgQuery__String string0 = PG_QUERY__STRING__INIT;
    size_t k = a->n++;
    a->strings[k] = string0;
    a->strings[k].sval = start;
    a->consts[k] = const0;
    if (!quoted && (strcmp(start, "NULL") == 0 || strcmp(start, "null") == 0)) {
      a->consts[k].isnull = true;
    } else {
      a->consts[k].val_case = PG_QUERY__A__CONST__VAL_SVAL;
      a->consts[k].sval = &a->strings[k];
    }
    a->nodes[k] = node0;
    a->nodes[k].node_case = PG_QUERY__NODE__NODE_A_CONST;
    a->nodes[k].a_const = &a->consts[k];
    a->items[k] = &a->nodes[k];
  }
  if (!ok) {
    array_free(a);
    return fail(t, "22P02", "malformed array literal: \"%s\"", s);
  }
  return true;
}

/* Whether `n` is string constants and parameters joined by ||, with a
 * parameter among them: a pattern known when they have their values. The
 * parameters are noted as text. */
static bool pattern_of_params(tr_t *t, const PgQuery__Node *n) {
  n = uncast(n);
  if (n->node_case == PG_QUERY__NODE__NODE_PARAM_REF) {
    free(capture(t, n, RAY_STR));
    return !t->failed;
  }
  if (n->node_case != PG_QUERY__NODE__NODE_A_EXPR ||
      n->a_expr->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP || n->a_expr->n_name != 1 ||
      n->a_expr->lexpr == NULL || strcmp(string_of(n->a_expr->name[0]), "||") != 0)
    return false;
  char *l = const_text(n->a_expr->lexpr), *r = const_text(n->a_expr->rexpr);
  bool ok = (l != NULL || pattern_of_params(t, n->a_expr->lexpr)) &&
            (r != NULL || pattern_of_params(t, n->a_expr->rexpr));
  free(l);
  free(r);
  return ok;
}

/* LIKE, IN, BETWEEN and NULLIF: the forms of A_Expr that are no operator. */
static void tr_special(tr_t *t, const PgQuery__AExpr *e) {
  const char *op = e->n_name == 1 ? string_of(e->name[0]) : "";
  bool negated = op != NULL && (op[0] == '!' || strcmp(op, "<>") == 0);
  int8_t lt = type_of(t, e->lexpr);
  char *x = NULL, *pattern;
  const char *v;

  switch (e->kind) {
  case PG_QUERY__A__EXPR__KIND__AEXPR_LIKE:
  case PG_QUERY__A__EXPR__KIND__AEXPR_ILIKE:
    pattern = const_text(e->rexpr);
    if (pattern == NULL && t->describe &&
        uncast(e->rexpr)->node_case != PG_QUERY__NODE__NODE_PARAM_REF &&
        pattern_of_params(t, e->rexpr))
      pattern = strdup(""); /* described; run when the parameters have values */
    if (t->failed) {
      free(pattern);
      return;
    }
    if (pattern == NULL && uncast(e->rexpr)->node_case != PG_QUERY__NODE__NODE_PARAM_REF) {
      unsupported(t, "LIKE with a pattern that is not a constant");
      return;
    }
  {
    /* Without regard to case: both in lower case. rayforce's ilike is
     * known to a query's plan alone, and not every query has one. */
    bool any = e->kind == PG_QUERY__A__EXPR__KIND__AEXPR_ILIKE;
    emit(t, negated ? "(not (like " : "(like ");
    emit(t, any ? "(lower " : "");
    tr_expr(t, e->lexpr, RAY_STR);
    emit(t, any ? ") (lower " : " ");
    if (pattern != NULL)
      tr_like_pattern(t, pattern);
    else
      tr_param(t, uncast(e->rexpr)->param_ref, RAY_STR);
    free(pattern);
    emit(t, any ? ")" : "");
    emit(t, negated ? "))" : ")");
    return;
  }

  case PG_QUERY__A__EXPR__KIND__AEXPR_OP_ANY: /* x = ANY (ARRAY[...]) is x IN (...) */
  case PG_QUERY__A__EXPR__KIND__AEXPR_IN: {
    bool any = e->kind == PG_QUERY__A__EXPR__KIND__AEXPR_OP_ANY;
    /* x = ANY ($1), x = ANY ('{1,2}'): the array a driver sends for a
     * list, which is here as its text once the parameter has a value */
    const PgQuery__Node *array = any && strcmp(op, "=") == 0 ? uncast(e->rexpr) : NULL;
    if (array != NULL && array->node_case == PG_QUERY__NODE__NODE_PARAM_REF) {
      emit(t, "(in ");
      tr_expr(t, e->lexpr, 0);
      emit(t, " ");
      tr_param(t, array->param_ref, RAY_STR);
      emit(t, ")");
      return;
    }
    array_t made = {0};
    if (array != NULL && is_string_const(array) &&
        !array_items(t, array->a_const->sval->sval, &made))
      return;
    bool text = array != NULL && is_string_const(array);
    if (!text && (any ? e->rexpr->node_case != PG_QUERY__NODE__NODE_A_ARRAY_EXPR ||
                            strcmp(op, "=") != 0
                      : e->rexpr->node_case != PG_QUERY__NODE__NODE_LIST)) {
      unsupported(t, any ? "ANY of what is no array, or with an operator other than ="
                         : "this IN form");
      return;
    }
    PgQuery__Node **items = text  ? made.items
                            : any ? e->rexpr->a_array_expr->elements
                                  : e->rexpr->list->items;
    size_t n_items = text  ? made.n
                     : any ? e->rexpr->a_array_expr->n_elements
                           : e->rexpr->list->n_items;
    if (n_items == 0) {
      /* in an array of nothing there is nothing */
      if ((x = capture(t, e->lexpr, 0)) != NULL)
        EMIT(t, "(and (nil? ", x, ") (not (nil? ", x, ")))");
      array_free(&made);
      break;
    }
    /* Constants of one kind make a vector to look in; anything else is
     * compared one by one. */
    bool vector = n_items > 0;
    for (size_t i = 0; i < n_items && vector; i++)
      vector = items[i]->node_case == PG_QUERY__NODE__NODE_A_CONST &&
               !items[i]->a_const->isnull &&
               items[i]->a_const->val_case == items[0]->a_const->val_case;
    if ((x = capture(t, e->lexpr, 0)) == NULL) {
      array_free(&made);
      return;
    }
    /* A vector of uuids is cast as a whole from its strings. */
    bool guids = vector && lt == RAY_GUID && is_string_const(items[0]);
    emit(t, negated ? "(not " : "");
    v = vector ? x : let(t, x, "_x");
    emit(t, vector ? "(in " : "(or");
    if (vector)
      EMIT(t, x, guids ? " (as 'GUID [" : " [");
    for (size_t i = 0; i < n_items && !t->failed; i++) {
      if (guids) {
        emit(t, i ? " " : "");
        emit_string(t, items[i]->a_const->sval->sval);
      } else if (vector) {
        emit(t, i ? " " : "");
        tr_expr(t, items[i], lt);
      } else {
        EMIT(t, " (== ", v, " ");
        tr_expr(t, items[i], lt);
        emit(t, ")");
      }
    }
    emit(t, guids ? "]))" : vector ? "])" : ")");
    let_end(t, x, v);
    x = NULL;
    emit(t, negated ? ")" : "");
    array_free(&made);
    break;
  }

  case PG_QUERY__A__EXPR__KIND__AEXPR_BETWEEN:
  case PG_QUERY__A__EXPR__KIND__AEXPR_NOT_BETWEEN: {
    const PgQuery__List *l = e->rexpr->list;
    negated = e->kind == PG_QUERY__A__EXPR__KIND__AEXPR_NOT_BETWEEN;
    if ((x = capture(t, e->lexpr, 0)) == NULL)
      return;
    emit(t, negated ? "(not " : "");
    v = let(t, x, "_x");
    EMIT(t, "(and (>= ", v, " ");
    tr_expr(t, l->items[0], lt);
    EMIT(t, ") (<= ", v, " ");
    tr_expr(t, l->items[1], lt);
    emit(t, "))");
    let_end(t, x, v);
    x = NULL;
    emit(t, negated ? ")" : "");
    break;
  }

  case PG_QUERY__A__EXPR__KIND__AEXPR_NULLIF:
    if ((x = capture(t, e->lexpr, 0)) == NULL)
      return;
    v = let(t, x, "_x");
    EMIT(t, "(if (== ", v, " ");
    tr_expr(t, e->rexpr, lt);
    emit(t, ") ");
    tr_null(t, lt);
    EMIT(t, " ", v, ")");
    let_end(t, x, v);
    x = NULL;
    break;

  default:
    unsupported(t, "this operator form");
  }
  free(x);
}

/* A value `x`, written already, as a narrower type: what does not fit is
 * refused, as PostgreSQL refuses it, where rayforce's `as` would wrap it
 * round or stop at the greatest. A NULL fits; rayforce's min is NULL only
 * of nothing but NULLs, and NULL is less than any bound. */
static void emit_narrowed(tr_t *t, const char *x, int8_t from, int8_t to) {
  /* The check is a function, and what it calls is read where it is run:
   * among the columns of the query, where its max would be a column of
   * that name. */
  static const char *const used[] = {"if", "or", "and", "not", "max", "min", "abs", "raise", "as"};
  for (size_t i = 0; i < sizeof used / sizeof *used; i++) {
    bool shadowed = false;
    for (int c = 0; t->table != NULL && c < t->table->ncols && !shadowed; c++)
      shadowed = strcmp(t->table->cols[c].name, used[i]) == 0;
    for (int k = 0; k < t->nsrcs && !shadowed; k++)
      for (int c = 0; c < t->srcs[k].ncols && !shadowed; c++)
        shadowed = strcmp(t->srcs[k].refs ? t->srcs[k].refs[c] : t->srcs[k].cols[c].name,
                          used[i]) == 0;
    if (shadowed) {
      fail(t, RPG_UNSUPPORTED,
           "a value made a narrower type beside a column named \"%s\" is not supported: "
           "rayforce would read its own %s as the column",
           used[i], used[i]);
      return;
    }
  }
  if (to == RAY_F32) {
    /* an infinity stays one */
    EMIT(t, "((fn [_x] (if ((fn [_y] (and (> _y 3.4028235677973366e38) (<= _y "
            "1.7976931348623157e308))) (max (abs _x))) (raise \"[22003] value out of range: "
            "overflow\") (as 'F32 _x))) ", x, ")");
    return;
  }
  const char *hi = to == RAY_I16 ? "32767" : to == RAY_I32 ? "2147483647"
                   /* the greatest double below 2^63 */
                   : "9223372036854774784.0";
  const char *lo = to == RAY_I16 ? "-32768" : to == RAY_I32 ? "-2147483648"
                                                             : "-9223372036854775808.0";
  const char *name = to == RAY_I16 ? "smallint" : to == RAY_I32 ? "integer" : "bigint";
  (void)from;
  EMIT(t, "((fn [_x] (if (or (> (max _x) ", hi, ") (and (not (nil? (min _x))) (< (min _x) ", lo,
       "))) (raise \"[22003] ", name, " out of range\") (as ", type_symbol(to), " _x))) ", x,
       ")");
}

/* The expression as a value of type `to`: what CAST does, and what storing
 * into a column does. A string literal is read in that type's input syntax. */
static void tr_convert(tr_t *t, const PgQuery__Node *n, int8_t to) {
  int8_t from = type_of(t, n);
  const char *sym = type_symbol(to);
  if (is_string_const(n)) {
    /* a number is written as rayforce reads it, a bigint or a double: one
     * of another type is made that */
    const char *text = n->a_const->sval->sval;
    bool typed = (is_int(to) && to != RAY_I64) ||
                 (is_float(to) && (to != RAY_F64 || text[strspn(text, "+-0123456789")] == '\0'));
    if (typed)
      EMIT(t, "(as ", sym, " ");
    tr_literal(t, text, to);
    if (typed)
      emit(t, ")");
    return;
  }
  if (n->node_case == PG_QUERY__NODE__NODE_PARAM_REF) {
    tr_param(t, n->param_ref, to);
    return;
  }
  if (n->node_case == PG_QUERY__NODE__NODE_FUNC_CALL &&
      strcmp(func_name(n->func_call), "current_setting") == 0 &&
      n->func_call->n_args == 1 && is_string_const(n->func_call->args[0]) &&
      setting(n->func_call->args[0]->a_const->sval->sval) != NULL) {
    /* a setting is a constant, read as a literal of its text would be */
    tr_literal(t, setting(n->func_call->args[0]->a_const->sval->sval), to);
    return;
  }
  if (n->node_case == PG_QUERY__NODE__NODE_A_CONST && n->a_const->isnull) {
    tr_null(t, to);
    return;
  }
  if (from == to || (is_text(from) && is_text(to))) {
    tr_expr(t, n, to);
    return;
  }
  bool plain = (is_int(from) && (is_int(to) || is_float(to))) ||
               (is_float(from) && is_float(to)) ||
               ((is_int(from) || from == RAY_BOOL) && to == RAY_STR) ||
               (from == RAY_TIMESTAMP && (to == RAY_DATE || to == RAY_TIME)) ||
               (from == RAY_DATE && to == RAY_TIMESTAMP);
  bool narrower = (is_int(from) && is_int(to) && to < from) ||
                  (from == RAY_F64 && to == RAY_F32);
  /* a whole number written out is seen to fit, and needs no check */
  const PgQuery__Node *lit = uncast(n);
  bool fits = lit->node_case == PG_QUERY__NODE__NODE_A_CONST &&
              lit->a_const->val_case == PG_QUERY__A__CONST__VAL_IVAL &&
              (to == RAY_I32 || (to == RAY_I16 && lit->a_const->ival->ival >= -32768 &&
                                 lit->a_const->ival->ival <= 32767));
  if (plain && narrower && !fits) {
    char *x = capture(t, n, 0);
    if (x != NULL)
      emit_narrowed(t, x, from, to);
    free(x);
  } else if (plain) {
    EMIT(t, "(as ", sym, " ");
    tr_expr(t, n, 0);
    emit(t, ")");
  } else if (is_float(from) && is_int(to)) {
    /* PostgreSQL rounds a fraction of one half to the even neighbour. */
    char *x = capture(t, n, 0);
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    const char *v = let(t, x, "_x");
    if (x != NULL)
      EMIT(t, "(if (== (- ", v, " (floor ", v, ")) 0.5) (* 2 (round (/ ", v,
           " 2))) (round ", v, "))");
    let_end(t, x, v);
    rpg_put_bytes(&t->out, "", 1);
    rpg_buf_t rounded = swap_out(t, saved);
    if (rounded.oom)
      fail(t, RPG_OOM, "out of memory");
    else if (!t->failed)
      emit_narrowed(t, (char *)rounded.data, from, to);
    rpg_buf_free(&rounded);
  } else {
    unsupported(t, "this conversion");
  }
}

/* The name of the type whose oid `n` is, as format_type and regtype write
 * it; `other` is what a type not known is written as, NULL for its oid. */
static void tr_type_name(tr_t *t, const PgQuery__Node *n, const char *other) {
  char *x = capture(t, n, RAY_I32);
  char oid[24];
  if (x == NULL)
    return;
  const char *v = let(t, x, "_x");
  for (int i = 0; i < rpg_npg_types; i++) {
    snprintf(oid, sizeof oid, "%u", (unsigned)rpg_pg_types[i].oid);
    EMIT(t, "(if (== ", v, " ", oid, ") \"", rpg_pg_types[i].sql, "\" ");
  }
  if (other != NULL)
    EMIT(t, "\"", other, "\"");
  else
    EMIT(t, "(as 'STR ", v, ")");
  for (int i = 0; i < rpg_npg_types; i++)
    emit(t, ")");
  let_end(t, x, v);
}

static bool is_regtype(const PgQuery__TypeName *tn) {
  const char *name = tn->n_names ? string_of(tn->names[tn->n_names - 1]) : NULL;
  return name != NULL && strcmp(name, "regtype") == 0 && tn->n_array_bounds == 0;
}

/* 'name'::regproc: a function named in text, to be compared with one a
 * table of the catalog names. */
static bool is_regproc(const PgQuery__TypeCast *c) {
  const PgQuery__TypeName *tn = c->type_name;
  const char *name = tn->n_names ? string_of(tn->names[tn->n_names - 1]) : NULL;
  return name != NULL && strcmp(name, "regproc") == 0 && tn->n_array_bounds == 0 &&
         is_string_const(c->arg);
}

static void tr_cast(tr_t *t, const PgQuery__TypeCast *c) {
  if (is_regproc(c)) {
    const char *name = c->arg->a_const->sval->sval;
    emit_string(t, strncmp(name, "pg_catalog.", 11) == 0 ? name + 11 : name);
    return;
  }
  if (is_regtype(c->type_name)) {
    if (is_int(type_of(t, c->arg)))
      tr_type_name(t, c->arg, NULL);
    else
      unsupported(t, "a cast to regtype of what is not an oid");
    return;
  }
  int8_t to = type_named(c->type_name);
  if (to == 0)
    unsupported(t, "this type");
  else if (to == RAY_TIMESPAN && c->type_name->n_typmods > 0)
    unsupported(t, "an interval of named fields or of a precision");
  else if ((to == RAY_TIMESTAMP || to == RAY_TIME) && c->type_name->n_typmods > 0 &&
           c->type_name->typmods[0]->node_case == PG_QUERY__NODE__NODE_A_CONST &&
           c->type_name->typmods[0]->a_const->val_case == PG_QUERY__A__CONST__VAL_IVAL &&
           c->type_name->typmods[0]->a_const->ival->ival < (to == RAY_TIME ? 3 : 6))
    unsupported(t, "a time or timestamp rounded to fewer digits than it is kept to");
  else
    tr_convert(t, c->arg, to);
}

/* format('template', text...): the template's literal text and, at each
 * %s, the next argument, joined. */
static void tr_format(tr_t *t, const PgQuery__FuncCall *f) {
  const char *tpl = uncast(f->args[0])->a_const->sval->sval;
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  size_t arg = 1;
  int pieces = 0;
  for (const char *p = tpl; *p != '\0' && !t->failed;) {
    emit(t, pieces++ ? " " : "");
    if (p[0] == '%' && p[1] == 's') {
      const PgQuery__Node *a = arg < f->n_args ? f->args[arg] : NULL;
      if (a == NULL || !(is_text(type_of(t, a)) || is_string_const(uncast(a))))
        unsupported(t, "format() of a value that is not text");
      else
        tr_expr(t, a, RAY_STR);
      emit(t, pieces > 1 ? ")" : "");
      arg++;
      p += 2;
      continue;
    }
    rpg_buf_t lit = {0};
    for (; *p != '\0' && !(p[0] == '%' && p[1] == 's'); p++) {
      if (p[0] == '%' && p[1] != '%') {
        unsupported(t, "format() with anything but %s");
        break;
      }
      p += p[0] == '%';
      rpg_put_bytes(&lit, p, 1);
    }
    rpg_put_bytes(&lit, "", 1);
    if (lit.oom)
      fail(t, RPG_OOM, "out of memory");
    else
      emit_string(t, (char *)lit.data);
    rpg_buf_free(&lit);
    emit(t, pieces > 1 ? ")" : "");
  }
  if (arg != f->n_args && !t->failed)
    unsupported(t, "format() with more values than its template takes");
  rpg_buf_t body = swap_out(t, saved);
  for (int i = 1; i < pieces; i++)
    emit(t, "(concat ");
  if (pieces == 0)
    emit(t, "\"\"");
  emit_buf(t, &body);
}

/* A call of a function that is no aggregate. */
/* date_trunc('unit', x), and extract(field FROM x), which date_part('field',
 * x) is too: the field as double precision, as date_part gives it. */
static void tr_date_part(tr_t *t, const char *fn, const char *unit, const PgQuery__Node *arg) {
  static const struct {
    const char *field, *open, *close;
    bool of_time; /* a time of day has it */
  } fields[] = {
      {"year", "(yyyy ", ")", false},
      {"quarter", "(+ 1 (div (- (mm ", ") 1) 3))", false},
      {"month", "(mm ", ")", false},
      {"day", "(dd ", ")", false},
      {"doy", "(doy ", ")", false},
      {"isodow", "(dow ", ")", false},
      {"dow", "(% (dow ", ") 7)", false}, /* Sunday is 0, and rayforce's 7 */
      {"hour", "(hh ", ")", true},
      {"minute", "(minute ", ")", true},
  };
  static const char *const floors[] = {"year", "quarter", "month",  "week",
                                       "day",  "hour",    "minute", "second"};
  int8_t type = type_of(t, arg);
  /* a parameter, and text of no type, is taken for a timestamp */
  if (type == 0 && (arg->node_case == PG_QUERY__NODE__NODE_PARAM_REF || is_string_const(arg)))
    type = RAY_TIMESTAMP;
  char low[16] = "";
  for (size_t i = 0; i < sizeof low - 1 && unit[i] != '\0'; i++)
    low[i] = (char)tolower((unsigned char)unit[i]);
  bool trunc = fn[4] == '_' && fn[5] == 't';
  if (type != RAY_DATE && type != RAY_TIMESTAMP && (trunc || type != RAY_TIME)) {
    fail(t, RPG_UNSUPPORTED, "function %s of what is no date, time or timestamp is not supported",
         fn);
    return;
  }
  /* a date is the timestamp of its midnight */
  const char *open = type == RAY_DATE ? "(as 'TIMESTAMP " : "", *close = type == RAY_DATE ? ")" : "";
  if (trunc) {
    for (size_t i = 0; i < sizeof floors / sizeof *floors; i++) {
      if (strcmp(low, floors[i]) != 0)
        continue;
      /* named outside the select: in one, a quoted name that a column
       * has is that column */
      char quoted[20];
      snprintf(quoted, sizeof quoted, "'%s", low);
      emit(t, "(trunc ");
      emit_sub(t, strdup(quoted));
      EMIT(t, " ", open);
      tr_expr(t, arg, RAY_TIMESTAMP);
      EMIT(t, close, ")");
      return;
    }
    fail(t, RPG_UNSUPPORTED, "date_trunc to \"%s\" is not supported", unit);
    return;
  }
  /* what is counted from: milliseconds of a time, and nanoseconds of a
   * timestamp, told to the microsecond as the timestamp itself is */
  if (strcmp(low, "second") == 0) {
    EMIT(t, type == RAY_TIME ? "(/ (as 'F64 (% (as 'I64 " : "(/ (as 'F64 (div (% (as 'I64 ", open);
    tr_expr(t, arg, RAY_TIMESTAMP);
    EMIT(t, close, type == RAY_TIME ? ") 60000)) 1000.0)" : ") 60000000000) 1000)) 1e6)");
    return;
  }
  if (strcmp(low, "epoch") == 0) {
    EMIT(t, type == RAY_TIME ? "(/ (as 'F64 (as 'I64 " : "(+ (/ (as 'F64 (div (as 'I64 ", open);
    tr_expr(t, arg, RAY_TIMESTAMP);
    EMIT(t, close, type == RAY_TIME ? ")) 1000.0)" : ") 1000)) 1e6) 946684800)");
    return;
  }
  for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
    if (strcmp(low, fields[i].field) != 0 || (type == RAY_TIME && !fields[i].of_time))
      continue;
    EMIT(t, "(as 'F64 ", fields[i].open);
    tr_expr(t, arg, RAY_TIMESTAMP);
    EMIT(t, fields[i].close, ")");
    return;
  }
  fail(t, RPG_UNSUPPORTED, "%s of \"%s\" is not supported for this type", fn, unit);
}

static void tr_call(tr_t *t, const PgQuery__FuncCall *f) {
  const char *name = func_name(f);
  int8_t arg = f->n_args ? type_of(t, f->args[0]) : 0;
  char *folded = const_text(&(PgQuery__Node){.node_case = PG_QUERY__NODE__NODE_FUNC_CALL,
                                             .func_call = (PgQuery__FuncCall *)f});
  if (folded != NULL) {
    emit_string(t, folded);
    free(folded);
    return;
  }
  if (f->over != NULL || f->agg_filter != NULL || f->n_agg_order > 0 ||
      f->agg_distinct || f->agg_star || f->func_variadic)
    goto refused;

  if (strcmp(name, "current_setting") == 0 && f->n_args == 1 &&
      is_string_const(f->args[0])) {
    const char *value = setting(f->args[0]->a_const->sval->sval);
    if (value == NULL)
      fail(t, "42704", "unrecognized configuration parameter \"%s\"",
           f->args[0]->a_const->sval->sval);
    else
      emit_string(t, value);
    return;
  }
  if (strcmp(name, "replace") == 0 && f->n_args == 3) {
    emit(t, "(as 'STR (replace"); /* of constants it is a symbol */
    for (int k = 0; k < 3; k++) {
      emit(t, " ");
      tr_expr(t, f->args[k], RAY_STR);
    }
    emit(t, "))");
    return;
  }
  if (strcmp(name, "format_type") == 0 && f->n_args == 2 && is_int(arg)) {
    tr_type_name(t, f->args[0], "???");
    return;
  }
  /* An array is a column of the catalog that is always NULL, and so is
   * what is made of it. */
  if (arg == RAY_LIST && f->n_args == 2 &&
      (strcmp(name, "array_length") == 0 || strcmp(name, "array_to_string") == 0)) {
    emit(t, name[6] == 'l' ? "0Ni" : "\"\"");
    return;
  }
  if (strcmp(name, "format") == 0 && f->n_args >= 1 && is_string_const(uncast(f->args[0]))) {
    tr_format(t, f);
    return;
  }
  for (size_t i = 0; i < sizeof session / sizeof *session; i++) {
    if (strcmp(name, session[i].sql) != 0 || (int)f->n_args != session[i].nargs)
      continue;
    /* each must be one that reads; but has_..._privilege() and the
     * ..._description() of a comment are asked about a user or an object
     * named in text, which is not looked at; nor is a size, which is
     * not known */
    bool unread = strncmp(name, "has_", 4) == 0 || strstr(name, "_description") != NULL ||
                  strcmp(name, "pg_size_pretty") == 0;
    for (size_t k = 0; k < f->n_args && !unread; k++)
      free(capture(t, f->args[k], 0));
    emit(t, session[i].rayfall);
    return;
  }
  for (size_t i = 0; i < sizeof scalars / sizeof *scalars; i++) {
    if (strcmp(name, scalars[i].sql) != 0 || (int)f->n_args != scalars[i].nargs)
      continue;
    EMIT(t, "(", scalars[i].rayfall, " ");
    tr_expr(t, f->args[0], scalars[i].type == RAY_STR ? RAY_STR : 0);
    emit(t, ")");
    return;
  }
  if (is_now(f, name)) {
    emit(t, "_clk");
    return;
  }
  if (strcmp(name, "to_timestamp") == 0 && f->n_args == 1 && (is_int(arg) || is_float(arg))) {
    /* seconds from 1970, where rayforce counts nanoseconds from 2000 */
    emit(t, "(as 'TIMESTAMP (as 'I64 (* (- ");
    tr_expr(t, f->args[0], 0);
    emit(t, is_int(arg) ? " 946684800) 1000000000)))" : " 946684800) 1e9)))");
    return;
  }
  if ((strcmp(name, "date_trunc") == 0 || strcmp(name, "extract") == 0 ||
       strcmp(name, "date_part") == 0) &&
      f->n_args == 2 && t->describe &&
      uncast(f->args[0])->node_case == PG_QUERY__NODE__NODE_PARAM_REF) {
    /* the unit is a parameter: described as of any unit, and run when it
     * has its value */
    free(capture(t, uncast(f->args[0]), RAY_STR));
    if (!t->failed)
      tr_date_part(t, name, "hour", f->args[1]);
    return;
  }
  if ((strcmp(name, "date_trunc") == 0 || strcmp(name, "extract") == 0 ||
       strcmp(name, "date_part") == 0) &&
      f->n_args == 2 && is_string_const(uncast(f->args[0]))) {
    tr_date_part(t, name, uncast(f->args[0])->a_const->sval->sval, f->args[1]);
    return;
  }
  if (strcmp(name, "round") == 0 && f->n_args == 1 && (is_int(arg) || is_float(arg))) {
    /* Half to even, as PostgreSQL rounds a double precision. */
    char *x = capture(t, f->args[0], 0);
    const char *v = is_int(arg) ? x : let(t, x, "_x");
    if (x != NULL && is_int(arg))
      EMIT(t, "(as 'F64 ", x, ")");
    else if (x != NULL)
      EMIT(t, "(if (== (- ", v, " (floor ", v, ")) 0.5) (* 2 (round (/ ", v,
           " 2))) (round ", v, "))");
    let_end(t, x, v);
    return;
  }
  if ((strcmp(name, "substr") == 0 || strcmp(name, "substring") == 0) &&
      f->n_args == 3 && type_of(t, f->args[1]) == RAY_I64 &&
      f->args[1]->node_case == PG_QUERY__NODE__NODE_A_CONST &&
      f->args[1]->a_const->val_case == PG_QUERY__A__CONST__VAL_IVAL &&
      f->args[1]->a_const->ival->ival >= 1) {
    char from[16];
    snprintf(from, sizeof from, " %d ", f->args[1]->a_const->ival->ival);
    emit(t, "(substr ");
    tr_expr(t, f->args[0], RAY_STR);
    emit(t, from);
    tr_expr(t, f->args[2], RAY_I64);
    emit(t, ")");
    return;
  }
refused:
  if (f->over != NULL)
    unsupported(t, "a window function");
  else
    fail(t, RPG_UNSUPPORTED, "function %s with these arguments is not supported", name);
}

/* `hint` is the type the constant stands next to, 0 for none. */
static void tr_const(tr_t *t, const PgQuery__AConst *c, int8_t hint) {
  char num[32];
  if (c->isnull) {
    tr_null(t, hint);
    return;
  }
  switch (c->val_case) {
  case PG_QUERY__A__CONST__VAL_IVAL:
    snprintf(num, sizeof num, "%d", c->ival->ival);
    emit(t, num);
    break;
  case PG_QUERY__A__CONST__VAL_FVAL: {
    /* An integer too wide for int4 arrives here too, as its digits. */
    const char *s = c->fval->fval;
    if (is_whole(s)) {
      emit(t, s);
      break;
    }
    if (!isfinite(strtod(s, NULL))) {
      fail(t, RPG_OUT_OF_RANGE, "\"%s\" is out of range for type double precision", s);
      break;
    }
    snprintf(num, sizeof num, "%.17g", strtod(s, NULL));
    emit(t, num);
    if (num[strcspn(num, ".en")] == '\0')
      emit(t, ".0");
    break;
  }
  case PG_QUERY__A__CONST__VAL_BOOLVAL:
    emit(t, c->boolval->boolval ? "true" : "false");
    break;
  case PG_QUERY__A__CONST__VAL_SVAL:
    tr_literal(t, c->sval->sval, hint);
    break;
  default:
    unsupported(t, "a bit-string literal");
  }
}

/* One alternative of a regular expression, as a glob ended by a NUL; false
 * when it is more than a glob can say. `whole`: it is anchored at both
 * ends from outside. */
static bool regex_glob(const char *s, size_t n, bool whole, rpg_buf_t *glob) {
  bool head = whole || (n > 0 && s[0] == '^');
  bool tail = whole || (n > (size_t)head && s[n - 1] == '$' &&
                        (n - (size_t)head < 2 || s[n - 2] != '\\'));
  if (!whole) {
    s += head;
    n -= (size_t)head + (size_t)tail;
    if (n >= 2 && s[0] == '(' && s[n - 1] == ')' && head && tail) {
      s++;
      n -= 2;
    }
  }
  bool ok = true;
  if (!head)
    rpg_put_bytes(glob, "*", 1);
  for (size_t i = 0; ok && i < n; i++) {
    char c = s[i];
    if (c == '.' && i + 1 < n && s[i + 1] == '*') {
      rpg_put_bytes(glob, "*", 1);
      i++;
    } else if (c == '.') {
      rpg_put_bytes(glob, "?", 1);
    } else if (c == '\\' && i + 1 < n && ispunct((unsigned char)s[i + 1])) {
      c = s[++i];
      if (strchr("*?[", c) != NULL) {
        char esc[] = {'[', c, ']'};
        rpg_put_bytes(glob, esc, 3);
      } else {
        rpg_put_bytes(glob, &c, 1);
      }
    } else if (strchr("\\()[]{}|+?*^$", c) != NULL) {
      ok = false;
    } else {
      rpg_put_bytes(glob, &c, 1);
    }
  }
  if (!tail)
    rpg_put_bytes(glob, "*", 1);
  rpg_put_bytes(glob, "", 1);
  return ok;
}

/* x ~ 'pattern': a regular expression rayforce can match as a glob, which
 * is one of literal text, `.` and `.*`, anchored or not, the whole of it
 * in one group or none. In the catalog a pattern with no capital letter
 * matches a name of any case, as a name written without quotes does. */
static void tr_regex(tr_t *t, const PgQuery__AExpr *e, bool negated) {
  const PgQuery__Node *pat = e->rexpr;
  if (pat->node_case == PG_QUERY__NODE__NODE_COLLATE_CLAUSE)
    pat = pat->collate_clause->arg;
  const char *s = "";
  if (pat->node_case == PG_QUERY__NODE__NODE_PARAM_REF) {
    /* described before its value is known: the value stands here as a
     * constant when the statement is run */
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    tr_param(t, pat->param_ref, RAY_STR);
    rpg_buf_t unused = swap_out(t, saved);
    rpg_buf_free(&unused);
    if (t->failed)
      return;
  } else if (!is_string_const(pat)) {
    unsupported(t, "a regular expression that is not a constant");
    return;
  } else {
    s = pat->a_const->sval->sval;
  }
  size_t n = strlen(s);
  /* ^(a|b)$ is each of a and b, whole; a|b without the brackets is each
   * with its own anchors. */
  bool whole = n >= 4 && s[0] == '^' && s[1] == '(' && s[n - 2] == ')' && s[n - 1] == '$';
  if (whole) {
    s += 2;
    n -= 4;
  }
  bool folded = false, ok = true;
  rpg_buf_t globs = {0}; /* each ended by a NUL */
  int nglobs = 0;
  for (size_t at = 0; ok && at <= n;) {
    size_t len = 0;
    while (at + len < n && !(s[at + len] == '|' && (len == 0 || s[at + len - 1] != '\\')))
      len++;
    ok = regex_glob(s + at, len, whole, &globs);
    nglobs++;
    at += len + 1;
  }
  if (!ok) {
    fail(t, RPG_UNSUPPORTED, "the regular expression \"%s\" is not supported",
         pat->a_const->sval->sval);
  } else if (globs.oom) {
    fail(t, RPG_OOM, "out of memory");
  } else {
    const char *g = (char *)globs.data;
    for (int i = 0; i < nglobs; i++, g += strlen(g) + 1)
      folded = folded || (t->res->catalog && name_is_folded(g));
    char *x = capture(t, e->lexpr, RAY_STR);
    g = (char *)globs.data;
    emit(t, negated ? "(not " : "");
    const char *v = nglobs > 1 ? let(t, x, "_x") : x;
    for (int i = 0; x != NULL && i < nglobs; i++, g += strlen(g) + 1) {
      EMIT(t, i + 1 < nglobs ? "(or " : "", "(like ", folded ? "(lower " : "", v,
           folded ? ") " : " ");
      emit_string(t, g);
      emit(t, i + 1 < nglobs ? ") " : ")");
    }
    for (int i = 1; i < nglobs; i++)
      emit(t, ")");
    let_end(t, x, v);
    emit(t, negated ? ")" : "");
  }
  rpg_buf_free(&globs);
}

static void tr_op(tr_t *t, const PgQuery__AExpr *e) {
  static const char *const map[][2] = {
      {"=", "=="},  {"<>", "!="}, {"!=", "!="}, {"<", "<"}, {"<=", "<="},
      {">", ">"},   {">=", ">="}, {"+", "+"},   {"-", "-"}, {"*", "*"},
      {"/", "/"},
  };
  const char *op = op_name(e);
  if (e->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP) {
    tr_special(t, e);
    return;
  }
  if (op == NULL) {
    unsupported(t, "this operator form");
    return;
  }
  if (e->lexpr != NULL && (strcmp(op, "~") == 0 || strcmp(op, "!~") == 0)) {
    tr_regex(t, e, op[0] == '!');
    return;
  }
  if (e->lexpr == NULL) {
    if (strcmp(op, "-") == 0) {
      emit(t, "(neg ");
      tr_expr(t, e->rexpr, 0);
      emit(t, ")");
    } else if (strcmp(op, "+") == 0) {
      tr_expr(t, e->rexpr, 0);
    } else {
      fail(t, RPG_UNSUPPORTED, "prefix operator %s is not supported", op);
    }
    return;
  }
  int8_t lt = type_of(t, e->lexpr), rt = type_of(t, e->rexpr);
  if (strcmp(op, "||") == 0) {
    if (!(is_text(lt) || is_string_const(e->lexpr)) ||
        !(is_text(rt) || is_string_const(e->rexpr))) {
      unsupported(t, "|| of values that are not text");
      return;
    }
    emit(t, "(concat ");
    tr_expr(t, e->lexpr, RAY_STR);
    emit(t, " ");
    tr_expr(t, e->rexpr, RAY_STR);
    emit(t, ")");
    return;
  }
  if ((op[0] == '*' && op[1] == '\0' && (lt == RAY_TIMESPAN) != (rt == RAY_TIMESPAN) &&
       is_number(lt == RAY_TIMESPAN ? rt : lt)) ||
      (op[0] == '/' && op[1] == '\0' && lt == RAY_TIMESPAN && is_number(rt))) {
    /* rayforce answers with a number of nanoseconds, and often a float */
    EMIT(t, "(as 'TIMESPAN (as 'I64 (", op, " ");
    tr_expr(t, e->lexpr, 0);
    emit(t, " ");
    tr_expr(t, e->rexpr, 0);
    emit(t, ")))");
    return;
  }
  bool division = strcmp(op, "/") == 0, modulo = strcmp(op, "%") == 0;
  if ((division && !is_float(lt) && !is_float(rt)) || modulo) {
    /* a parameter is of the type of what it is divided by, or divides */
    if (lt == 0 && e->lexpr->node_case == PG_QUERY__NODE__NODE_PARAM_REF)
      lt = rt;
    if (rt == 0 && e->rexpr->node_case == PG_QUERY__NODE__NODE_PARAM_REF)
      rt = lt;
    if (!is_int(lt) || !is_int(rt)) {
      fail(t, RPG_UNSUPPORTED, "operator %s on these types is not supported", op);
      return;
    }
    /* rayforce's div rounds down and its % takes the divisor's sign;
     * PostgreSQL rounds toward zero and takes the dividend's. They differ
     * by one step when the signs differ and the division is inexact. */
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    tr_expr(t, e->lexpr, rt);
    rpg_put_bytes(&t->out, "", 1);
    rpg_buf_t a = swap_out(t, (rpg_buf_t){0});
    tr_expr(t, e->rexpr, lt);
    rpg_put_bytes(&t->out, "", 1);
    rpg_buf_t b = swap_out(t, saved);
    if (!t->failed && !a.oom && !b.oom) {
      /* each operand written once: see let */
      const char *x = (char *)a.data, *y = (char *)b.data;
      bool fx = x[0] == '(', fy = y[0] == '(';
      if (fx || fy)
        EMIT(t, "((fn [", fx ? "_x" : "", fx && fy ? " " : "", fy ? "_y" : "", "] ");
      x = fx ? "_x" : x;
      y = fy ? "_y" : y;
      const char *parts[] = {division ? "(+ (div " : "(- (% ", x, " ", y, ") ",
                             division ? "" : "(* ", division ? "" : y,
                             division ? "" : " ", "(as 'I64 (and (!= (% ", x, " ",
                             y, ") 0) (!= (< ", x, " 0) (< ", y, " 0)))))",
                             division ? "" : ")"};
      for (size_t i = 0; i < sizeof parts / sizeof *parts; i++)
        emit(t, parts[i]);
      if (fx || fy)
        EMIT(t, ") ", fx ? (char *)a.data : "", fx && fy ? " " : "",
             fy ? (char *)b.data : "", ")");
    } else if (!t->failed) {
      fail(t, RPG_OOM, "out of memory");
    }
    rpg_buf_free(&a);
    rpg_buf_free(&b);
    return;
  }
  for (size_t i = 0; i < sizeof map / sizeof *map; i++) {
    if (strcmp(op, map[i][0]) != 0)
      continue;
    /* rayforce adds two integers or two reals in their own width, and
     * lets the sum wrap round: the first is widened, and so the sum. */
    bool sum = strchr("+-*", op[0]) != NULL && op[1] == '\0';
    const char *wide = !sum                                                     ? NULL
                       : is_int(lt) && is_int(rt) && lt != RAY_I64 && rt != RAY_I64 ? "(as 'I64 "
                       : lt == RAY_F32 && rt == RAY_F32                             ? "(as 'F64 "
                                                                                    : NULL;
    /* what is added to a timestamp or a time, and is of no type of its
     * own, is an interval */
    bool plus = op[0] == '+' && op[1] == '\0';
    int8_t lh = plus && lt == 0 && (rt == RAY_TIMESTAMP || rt == RAY_TIME) ? RAY_TIMESPAN : rt;
    int8_t rh = plus && rt == 0 && (lt == RAY_TIMESTAMP || lt == RAY_TIME) ? RAY_TIMESPAN : lt;
    /* a time moved by an interval goes round midnight: rayforce would
     * count on, past the day or before it */
    bool round = sum && ((lt == RAY_TIME && (rt ? rt : rh) == RAY_TIMESPAN) ||
                         (rt == RAY_TIME && (lt ? lt : lh) == RAY_TIMESPAN));
    if (round) {
      /* in milliseconds of 64 bits: a time has 32, and so few hours */
      bool first = lt == RAY_TIME;
      EMIT(t, "(as 'TIME (% (", map[i][1], first ? " (as 'I64 " : " (div (as 'I64 ");
      tr_expr(t, e->lexpr, lh);
      emit(t, first ? ") (div (as 'I64 " : ") 1000000) (as 'I64 ");
      tr_expr(t, e->rexpr, rh);
      emit(t, first ? ") 1000000)) 86400000))" : ")) 86400000))");
      return;
    }
    emit(t, "(");
    emit(t, map[i][1]);
    emit(t, wide ? " " : "");
    emit(t, wide ? wide : " ");
    tr_expr(t, e->lexpr, lh);
    emit(t, wide ? ") " : " ");
    tr_expr(t, e->rexpr, rh);
    emit(t, ")");
    return;
  }
  fail(t, RPG_UNSUPPORTED, "operator %s is not supported", op);
}

/* The expression as Rayfall text, owned, or NULL when it does not translate
 * (nothing is reported). With `outer`, as the outer select of a grouped
 * query writes it; else as written over the table's rows. */
static char *expr_text(tr_t *t, const PgQuery__Node *n, bool outer) {
  rpg_sql_t scratch = {.catalog = t->res->catalog};
  tr_t probe = *t;
  probe.res = &scratch;
  probe.out = (rpg_buf_t){0};
  probe.failed = false;
  if (!outer)
    probe.grp = NULL;
  tr_expr(&probe, n, 0);
  t->ctes = probe.ctes; /* a subquery in it may have moved them */
  rpg_put_bytes(&probe.out, "", 1);
  free(scratch.error);
  free(scratch.ptypes); /* a parameter in it was noted there */
  if (probe.failed || probe.out.oom) {
    rpg_buf_free(&probe.out);
    return NULL;
  }
  return (char *)probe.out.data;
}

/* The condition as Rayfall text, owned, if it speaks of FROM entries
 * lo..hi-1 alone and translates; else NULL, and nothing is reported. */
static char *side_text(tr_t *t, const PgQuery__Node *n, int lo, int hi) {
  rpg_sql_t scratch = {.catalog = t->res->catalog};
  tr_t probe = *t;
  probe.res = &scratch;
  probe.out = (rpg_buf_t){0};
  probe.srcs = t->srcs + lo;
  probe.nsrcs = hi - lo;
  probe.grp = NULL;
  tr_expr(&probe, n, RAY_BOOL);
  t->ctes = probe.ctes;
  rpg_put_bytes(&probe.out, "", 1);
  free(scratch.error);
  /* The text is used as it is, so a parameter in it is one of the
   * statement's: noted there, with the type found for it here. */
  rpg_sql_t *r = t->res;
  if (!probe.failed && scratch.nparams > r->nparams) {
    int8_t *types = realloc(r->ptypes, (size_t)scratch.nparams * sizeof *types);
    if (types == NULL) {
      probe.out.oom = true;
    } else {
      memset(types + r->nparams, 0, (size_t)(scratch.nparams - r->nparams));
      r->ptypes = types;
      r->nparams = scratch.nparams;
    }
  }
  for (int i = 0; !probe.failed && !probe.out.oom && i < scratch.nparams; i++)
    if (r->ptypes[i] == 0)
      r->ptypes[i] = scratch.ptypes[i];
  free(scratch.ptypes);
  if (probe.failed || probe.out.oom) {
    if (!probe.failed)
      fail(t, RPG_OOM, "out of memory");
    rpg_buf_free(&probe.out);
    return NULL;
  }
  return (char *)probe.out.data;
}

/* An aggregate call: computed by the inner select, named _aN outside. */
static void tr_agg(tr_t *t, const PgQuery__FuncCall *f, const char *name) {
  group_t *g = t->grp;
  if (g == NULL) {
    fail(t, RPG_GROUPING, "aggregate functions are not allowed here");
    return;
  }
  if (f->over != NULL || f->agg_filter != NULL || f->n_agg_order > 0 ||
      f->agg_within_group || f->func_variadic) {
    unsupported(t, f->over ? "a window function" : "this aggregate form");
    return;
  }
  if (f->agg_star ? strcmp(name, "count") != 0 ||
                        (t->nsrcs > 0 && t->srcs[0].ncols == 0)
                  : f->n_args != 1) {
    fail(t, RPG_UNSUPPORTED, "%s with these arguments is not supported", name);
    return;
  }

  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  t->grp = NULL;
  emit(t, "(");
  emit(t, name);
  emit(t, f->agg_distinct ? " (distinct " : " ");
  if (f->agg_star)
    emit(t, t->nsrcs > 0 ? ref_of(&t->srcs[0], 0) : "_");
  else
    tr_expr(t, f->args[0], 0);
  emit(t, f->agg_distinct ? "))" : ")");
  rpg_put_bytes(&t->out, "", 1);
  t->grp = g;
  rpg_buf_t text = swap_out(t, saved);
  if (t->failed || text.oom) {
    rpg_buf_free(&text);
    if (!t->failed)
      fail(t, RPG_OOM, "out of memory");
    return;
  }

  int i = 0;
  while (i < g->naggs && strcmp(g->aggs[i], (char *)text.data) != 0)
    i++;
  if (i < g->naggs) {
    rpg_buf_free(&text);
  } else if (!push(&g->aggs, &g->naggs, (char *)text.data)) {
    fail(t, RPG_OOM, "out of memory");
    return;
  }
  char key[24];
  snprintf(key, sizeof key, "_a%d", i);
  emit(t, key);
}

static void tr_expr_at(tr_t *t, const PgQuery__Node *n, int8_t hint);
static void tr_sublink(tr_t *t, const PgQuery__SubLink *l);

/* An expression is followed down on the stack, so only so far. */
static void tr_expr(tr_t *t, const PgQuery__Node *n, int8_t hint) {
  if (t->failed)
    return;
  if (t->depth >= MAX_DEPTH) {
    fail(t, "54001", "an expression nested more than %d deep is not supported",
         MAX_DEPTH);
    return;
  }
  t->depth++;
  tr_expr_at(t, n, hint);
  t->depth--;
}

static void tr_expr_at(tr_t *t, const PgQuery__Node *n, int8_t hint) {

  if (t->grp != NULL) {
    /* A GROUP BY expression is a key of the inner select. */
    char *text = expr_text(t, n, false);
    for (int i = 0; text != NULL && i < t->grp->nkeys; i++) {
      if (strcmp(text, t->grp->keys[i]) == 0) {
        char key[24];
        snprintf(key, sizeof key, "_g%d", i);
        emit(t, key);
        free(text);
        return;
      }
    }
    free(text);
    if (n->node_case == PG_QUERY__NODE__NODE_COLUMN_REF) {
      col_t c;
      if (column_of(t, n->column_ref, &c))
        fail(t, RPG_GROUPING,
             "column \"%s\" must appear in the GROUP BY clause or be used in "
             "an aggregate function",
             c.name);
      return;
    }
  }

  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_SQLVALUE_FUNCTION: {
    int8_t clock;
    if (clock_function(n, &clock) != NULL) {
      emit(t, clock_function(n, &clock));
      break;
    }
  }
    if (value_function(n) == NULL)
      unsupported(t, node_name(n));
    for (size_t i = 0; i < sizeof session / sizeof *session && value_function(n) != NULL; i++)
      if (strcmp(session[i].sql, value_function(n)) == 0)
        emit(t, session[i].rayfall);
    break;
  case PG_QUERY__NODE__NODE_FUNC_CALL: {
    const PgQuery__FuncCall *f = n->func_call;
    const char *agg = agg_name(n);
    if (t->res->catalog && column_number(n) != NULL) {
      emit(t, "(as 'I64 ");
      tr_expr(t, column_number(n), 0);
      emit(t, ")");
      break;
    }
    if (agg != NULL)
      tr_agg(t, f, agg);
    else
      tr_call(t, f);
    break;
  }
  case PG_QUERY__NODE__NODE_TYPE_CAST:
    tr_cast(t, n->type_cast);
    break;
  case PG_QUERY__NODE__NODE_COALESCE_EXPR: {
    /* (if (nil? a) <the rest> a), from the last argument back. */
    const PgQuery__CoalesceExpr *c = n->coalesce_expr;
    int8_t ty = type_of(t, n);
    size_t open = 0;
    char **xs = calloc(c->n_args, sizeof *xs);
    if (xs == NULL) {
      fail(t, RPG_OOM, "out of memory");
      break;
    }
    for (size_t i = 0; i + 1 < c->n_args && !t->failed; i++, open++) {
      rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
      tr_branch(t, c->args[i], ty);
      rpg_put_bytes(&t->out, "", 1);
      rpg_buf_t text = swap_out(t, saved);
      if (text.oom && !t->failed)
        fail(t, RPG_OOM, "out of memory");
      if (t->failed)
        rpg_buf_free(&text);
      xs[i] = t->failed ? NULL : (char *)text.data;
      if (xs[i] != NULL)
        EMIT(t, "(if (nil? ", let(t, xs[i], "_x"), ") ");
    }
    tr_branch(t, c->args[c->n_args - 1], ty);
    for (size_t i = open; i-- > 0;) {
      const char *v = xs[i] != NULL && xs[i][0] == '(' ? "_x" : xs[i];
      if (xs[i] != NULL)
        EMIT(t, " ", v, ")");
      let_end(t, xs[i], v);
    }
    free(xs);
    break;
  }
  case PG_QUERY__NODE__NODE_CASE_EXPR: {
    const PgQuery__CaseExpr *c = n->case_expr;
    int8_t ty = type_of(t, n);
    int8_t arg = c->arg ? type_of(t, c->arg) : 0;
    char *x = c->arg ? capture(t, c->arg, 0) : NULL;
    const char *v = let(t, x, "_x");
    for (size_t i = 0; i < c->n_args && !t->failed; i++) {
      const PgQuery__CaseWhen *w = c->args[i]->case_when;
      emit(t, "(if ");
      if (x != NULL)
        EMIT(t, "(== ", v, " ");
      tr_expr(t, w->expr, x ? arg : RAY_BOOL);
      emit(t, x ? ") " : " ");
      tr_branch(t, w->result, ty);
      emit(t, " ");
    }
    if (c->defresult != NULL)
      tr_branch(t, c->defresult, ty);
    else
      tr_null(t, ty);
    for (size_t i = 0; i < c->n_args; i++)
      emit(t, ")");
    let_end(t, x, v);
    break;
  }
  case PG_QUERY__NODE__NODE_BOOLEAN_TEST: {
    PgQuery__BoolTestType k = n->boolean_test->booltesttype;
    bool is = k == PG_QUERY__BOOL_TEST_TYPE__IS_TRUE ||
              k == PG_QUERY__BOOL_TEST_TYPE__IS_NOT_FALSE;
    if (!is && k != PG_QUERY__BOOL_TEST_TYPE__IS_FALSE &&
        k != PG_QUERY__BOOL_TEST_TYPE__IS_NOT_TRUE) {
      unsupported(t, "IS UNKNOWN");
      break;
    }
    emit(t, is ? "" : "(not ");
    tr_expr(t, n->boolean_test->arg, RAY_BOOL);
    emit(t, is ? "" : ")");
    break;
  }
  case PG_QUERY__NODE__NODE_A_CONST:
    tr_const(t, n->a_const, hint);
    break;
  case PG_QUERY__NODE__NODE_PARAM_REF:
    tr_param(t, n->param_ref, hint);
    break;
  case PG_QUERY__NODE__NODE_COLUMN_REF: {
    col_t c;
    if (column_of(t, n->column_ref, &c))
      emit(t, c.ref);
    break;
  }
  case PG_QUERY__NODE__NODE_A_EXPR:
    tr_op(t, n->a_expr);
    break;
  case PG_QUERY__NODE__NODE_BOOL_EXPR: {
    const PgQuery__BoolExpr *b = n->bool_expr;
    emit(t, b->boolop == PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR  ? "(and"
            : b->boolop == PG_QUERY__BOOL_EXPR_TYPE__OR_EXPR ? "(or"
                                                             : "(not");
    for (size_t i = 0; i < b->n_args; i++) {
      emit(t, " ");
      tr_expr(t, b->args[i], RAY_BOOL);
    }
    emit(t, ")");
    break;
  }
  case PG_QUERY__NODE__NODE_COLLATE_CLAUSE:
    tr_expr(t, n->collate_clause->arg, hint); /* there is one collation */
    break;
  case PG_QUERY__NODE__NODE_A_INDIRECTION: {
    /* (current_schemas(true))[n]: the search path, pg_catalog and public. */
    const PgQuery__AIndirection *in = n->a_indirection;
    const PgQuery__AIndices *ix =
        in->n_indirection == 1 &&
                in->indirection[0]->node_case == PG_QUERY__NODE__NODE_A_INDICES
            ? in->indirection[0]->a_indices
            : NULL;
    const PgQuery__FuncCall *f =
        in->arg->node_case == PG_QUERY__NODE__NODE_FUNC_CALL ? in->arg->func_call
                                                             : NULL;
    const PgQuery__AConst *with =
        f != NULL && strcmp(func_name(f), "current_schemas") == 0 && f->n_args == 1 &&
                f->args[0]->node_case == PG_QUERY__NODE__NODE_A_CONST
            ? f->args[0]->a_const
            : NULL;
    const PgQuery__AConst *at =
        ix != NULL && !ix->is_slice && ix->uidx != NULL &&
                ix->uidx->node_case == PG_QUERY__NODE__NODE_A_CONST
            ? ix->uidx->a_const
            : NULL;
    if (with == NULL || at == NULL ||
        with->val_case != PG_QUERY__A__CONST__VAL_BOOLVAL ||
        at->val_case != PG_QUERY__A__CONST__VAL_IVAL) {
      unsupported(t, "this subscript");
      break;
    }
    int i = at->ival->ival + (with->boolval->boolval ? 0 : 1);
    emit(t, i == 1 ? "\"pg_catalog\"" : i == 2 ? "\"public\"" : "\"\"");
    break;
  }
  case PG_QUERY__NODE__NODE_SUB_LINK: {
    /* A subquery over an always empty table: it has no value, holds for
     * no row. Any other would have to be run for each row. */
    const PgQuery__SubLink *l = n->sub_link;
    if (l->subselect->node_case != PG_QUERY__NODE__NODE_SELECT_STMT)
      unsupported(t, "this subquery");
    else if (!query_empty(t, l->subselect->select_stmt))
      tr_sublink(t, l);
    else if (!reads(t, true))
      ;
    else if (l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXPR_SUBLINK && hint == RAY_BOOL)
      emit(t, "false"); /* where a condition stands, NULL holds for no row */
    else if (l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXPR_SUBLINK)
      tr_null(t, type_symbol(hint) != NULL ? hint : RAY_STR);
    else if (l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXISTS_SUBLINK ||
             (l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__ANY_SUBLINK &&
              l->n_oper_name == 0))
      emit(t, "false");
    else
      unsupported(t, "this subquery");
    break;
  }
  case PG_QUERY__NODE__NODE_NULL_TEST: {
    bool is_null =
        n->null_test->nulltesttype == PG_QUERY__NULL_TEST_TYPE__IS_NULL;
    emit(t, is_null ? "(nil? " : "(not (nil? ");
    tr_expr(t, n->null_test->arg, 0);
    emit(t, is_null ? ")" : "))");
    break;
  }
  default:
    unsupported(t, node_name(n));
  }
}

/* The output columns of a SELECT: Rayfall keys _c0.._cN, since SQL allows
 * two outputs of one name and outputs with no name, and a dict does not. */
/* Write output column `name`: its key, then the expression `write` gives
 * (a column name when n is NULL). */
static bool outs_add(tr_t *t, outs_t *o, const char *name,
                     const PgQuery__Node *n, const col_t *column) {
  char key[24];
  if (o->n >= MAX_COLUMNS)
    return fail(t, "54011", "target lists can have at most %d entries", MAX_COLUMNS);
  snprintf(key, sizeof key, " _c%d: ", o->n);
  emit(t, key);
  size_t at = t->out.len;
  if (n != NULL)
    tr_expr(t, n, 0);
  else
    emit(t, column->ref);
  if (t->failed)
    return false;
  int8_t *types = realloc(o->types, ((size_t)o->n + 1) * sizeof *types);
  if (types != NULL) {
    o->types = types;
    types[o->n] = n ? type_of(t, n) : column->type;
    /* a literal of no type of its own, a string or NULL, is text */
    if (n != NULL && types[o->n] == 0 && n->node_case == PG_QUERY__NODE__NODE_A_CONST)
      types[o->n] = RAY_STR;
  }
  if (types == NULL || t->out.oom || !push(&o->names, &o->n, strdup(name)) ||
      !push(&o->exprs, &o->nexprs,
            strndup((char *)t->out.data + at, t->out.len - at)))
    return fail(t, RPG_OOM, "out of memory");
  return true;
}

static void outs_free(outs_t *o) {
  free_strings(o->names, o->n);
  free_strings(o->exprs, o->nexprs);
  free(o->types);
  memset(o, 0, sizeof *o);
}

/* The name PostgreSQL gives an output column with no alias. */
static const char *out_name(tr_t *t, const PgQuery__Node *n) {
  const char *name = NULL;
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_COLUMN_REF: {
    col_t c;
    return column_of(t, n->column_ref, &c) ? c.name : NULL;
  }
  case PG_QUERY__NODE__NODE_FUNC_CALL:
    return func_name(n->func_call);
  case PG_QUERY__NODE__NODE_SQLVALUE_FUNCTION:
    switch (n->sqlvalue_function->op) {
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_CATALOG:
      return "current_catalog";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_ROLE:
      return "current_role";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_SESSION_USER:
      return "session_user";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_USER:
      return "user";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_DATE:
      return "current_date";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIME:
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIME_N:
      return "current_time";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIME:
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIME_N:
      return "localtime";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIMESTAMP:
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_CURRENT_TIMESTAMP_N:
      return "current_timestamp";
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIMESTAMP:
    case PG_QUERY__SQLVALUE_FUNCTION_OP__SVFOP_LOCALTIMESTAMP_N:
      return "localtimestamp";
    default:
      return value_function(n) != NULL ? value_function(n) : "?column?";
    }
  case PG_QUERY__NODE__NODE_TYPE_CAST: {
    const PgQuery__TypeName *tn = n->type_cast->type_name;
    name = out_name(t, n->type_cast->arg);
    if (name != NULL && strcmp(name, "?column?") != 0)
      return name;
    return tn->n_names ? string_of(tn->names[tn->n_names - 1]) : name;
  }
  case PG_QUERY__NODE__NODE_CASE_EXPR:
    name = n->case_expr->defresult ? out_name(t, n->case_expr->defresult) : NULL;
    return name != NULL && strcmp(name, "?column?") != 0 ? name : "case";
  case PG_QUERY__NODE__NODE_COALESCE_EXPR:
    return "coalesce";
  case PG_QUERY__NODE__NODE_A_EXPR:
    if (n->a_expr->kind == PG_QUERY__A__EXPR__KIND__AEXPR_NULLIF)
      return "nullif";
    return "?column?";
  case PG_QUERY__NODE__NODE_SUB_LINK: {
    /* a subquery for its value is named as its one column is */
    const PgQuery__SubLink *l = n->sub_link;
    const PgQuery__SelectStmt *q =
        l->subselect != NULL && l->subselect->node_case == PG_QUERY__NODE__NODE_SELECT_STMT
            ? l->subselect->select_stmt
            : NULL;
    if (l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXISTS_SUBLINK)
      return "exists";
    if (l->sub_link_type != PG_QUERY__SUB_LINK_TYPE__EXPR_SUBLINK || q == NULL ||
        q->n_target_list != 1 ||
        q->target_list[0]->node_case != PG_QUERY__NODE__NODE_RES_TARGET)
      return "?column?";
    const PgQuery__ResTarget *r = q->target_list[0]->res_target;
    if (r->name != NULL && r->name[0] != '\0')
      return r->name;
    if (r->val != NULL && r->val->node_case == PG_QUERY__NODE__NODE_FUNC_CALL)
      return func_name(r->val->func_call);
    if (r->val != NULL && r->val->node_case == PG_QUERY__NODE__NODE_COLUMN_REF &&
        r->val->column_ref->n_fields > 0 &&
        string_of(r->val->column_ref->fields[r->val->column_ref->n_fields - 1]) != NULL)
      return string_of(r->val->column_ref->fields[r->val->column_ref->n_fields - 1]);
    return "?column?";
  }
  default:
    return "?column?";
  }
}

/* The output a bare name in ORDER BY means: its index, -1 when no output
 * has the name, -2 when outputs that differ share it. */
static int find_out(const outs_t *o, const char *name) {
  int found = -1;
  bool folded = name_is_folded(name);
  for (int i = 0; i < o->n; i++) {
    if (strcmp(o->names[i], name) != 0 &&
        !(folded && strcasecmp(o->names[i], name) == 0))
      continue;
    if (found >= 0 && strcmp(o->exprs[found], o->exprs[i]) != 0)
      return -2;
    if (found < 0)
      found = i;
  }
  return found;
}

static void tr_targets(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o) {
  for (size_t i = 0; i < s->n_target_list && !t->failed; i++) {
    const PgQuery__ResTarget *r = s->target_list[i]->res_target;
    const PgQuery__ColumnRef *ref =
        r->val->node_case == PG_QUERY__NODE__NODE_COLUMN_REF
            ? r->val->column_ref
            : NULL;

    /* `*` and `tbl.*`: every column of every entry, or of the one named. */
    if (ref != NULL && ref->fields[ref->n_fields - 1]->node_case ==
                           PG_QUERY__NODE__NODE_A_STAR) {
      const char *q = ref->n_fields == 2 ? string_of(ref->fields[0]) : NULL;
      bool any = false;
      if (ref->n_fields > 2 || (ref->n_fields == 2 && q == NULL)) {
        unsupported(t, "this column reference");
        return;
      }
      if (t->grp != NULL) {
        unsupported(t, "* in a grouped query");
        return;
      }
      for (int i = 0; i < t->nsrcs; i++) {
        const source_t *src = &t->srcs[i];
        if (q != NULL && (src->name == NULL || !same_name(q, src->name)))
          continue;
        any = true;
        for (int c = 0; c < src->ncols; c++) {
          col_t col = {src->cols[c].name, ref_of(src, c), src->cols[c].type};
          if (!outs_add(t, o, col.name, NULL, &col))
            return;
        }
      }
      if (!any && q != NULL)
        fail(t, RPG_NO_TABLE, "missing FROM-clause entry for table \"%s\"", q);
      else if (!any)
        fail(t, RPG_SYNTAX, "SELECT * with no tables specified is not valid");
      if (t->failed)
        return;
      continue;
    }

    const char *name = r->name;
    if (name == NULL || *name == '\0')
      name = out_name(t, r->val);
    if (t->failed || name == NULL)
      return;
    if (!outs_add(t, o, name, r->val, NULL))
      return;
  }
}

/* ORDER BY takes an output's name, position or expression, or, when the
 * rows sorted are the table's own (`rows`), a column of the table. */
static void tr_sort(tr_t *t, const PgQuery__SelectStmt *s, const outs_t *o,
                    bool rows, bool distinct) {
  for (size_t i = 0; i < s->n_sort_clause && !t->failed; i++) {
    const PgQuery__SortBy *by = s->sort_clause[i]->sort_by;
    bool desc = by->sortby_dir == PG_QUERY__SORT_BY_DIR__SORTBY_DESC;
    if (by->sortby_dir == PG_QUERY__SORT_BY_DIR__SORTBY_USING) {
      unsupported(t, "ORDER BY ... USING");
      return;
    }
    /* rayforce sorts nulls as the smallest value. */
    if (by->sortby_nulls == (desc ? PG_QUERY__SORT_BY_NULLS__SORTBY_NULLS_FIRST
                                  : PG_QUERY__SORT_BY_NULLS__SORTBY_NULLS_LAST)) {
      unsupported(t, desc ? "DESC NULLS FIRST" : "ASC NULLS LAST");
      return;
    }

    int out = -1;
    col_t col = {0};
    const PgQuery__Node *n = by->node;
    if (n->node_case == PG_QUERY__NODE__NODE_A_CONST &&
        n->a_const->val_case == PG_QUERY__A__CONST__VAL_IVAL) {
      out = n->a_const->ival->ival - 1;
      if (out < 0 || out >= o->n) {
        fail(t, "42P10", "ORDER BY position %d is not in select list", out + 1);
        return;
      }
    } else {
      const PgQuery__ColumnRef *ref =
          n->node_case == PG_QUERY__NODE__NODE_COLUMN_REF ? n->column_ref : NULL;
      const char *name =
          ref && ref->n_fields == 1 ? string_of(ref->fields[0]) : NULL;
      if (name != NULL)
        out = find_out(o, name);
      if (out == -2) {
        fail(t, RPG_AMBIGUOUS, "ORDER BY \"%s\" is ambiguous", name);
        return;
      }
      char *text = out < 0 ? expr_text(t, n, true) : NULL;
      for (int k = 0; text != NULL && out < 0 && k < o->n; k++)
        if (strcmp(text, o->exprs[k]) == 0)
          out = k;
      /* A group key or an aggregate is a column of the inner select, which
       * the outer one can sort by without selecting it. */
      if (out < 0 && text != NULL && t->grp != NULL && !distinct &&
          text[0] == '_' && text[strspn(text, "_ag0123456789")] == '\0') {
        emit(t, desc ? " desc: " : " asc: ");
        emit(t, text);
        free(text);
        continue;
      }
      free(text);
      if (out < 0 && ref != NULL && rows) {
        if (!column_of(t, ref, &col))
          return;
      } else if (out < 0) {
        unsupported(t, "ORDER BY an expression that is not in the select list");
        return;
      }
    }

    emit(t, desc ? " desc: " : " asc: ");
    if (col.ref != NULL) {
      emit(t, col.ref);
    } else {
      char key[24];
      snprintf(key, sizeof key, "_c%d", out);
      emit(t, key);
    }
  }
}

/* LIMIT or OFFSET as a non-negative integer constant. */
static bool limit_of(tr_t *t, const PgQuery__Node *n, const char *what,
                     int32_t *out) {
  n = uncast(n);
  if (n->node_case == PG_QUERY__NODE__NODE_PARAM_REF && t->describe) {
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    tr_param(t, n->param_ref, RAY_I64);
    rpg_buf_t unused = swap_out(t, saved);
    rpg_buf_free(&unused);
    *out = 1;
    return !t->failed;
  }
  /* a parameter's value comes as a string of its digits */
  const char *s = is_string_const(n) ? n->a_const->sval->sval : NULL;
  if (s != NULL && *s != '\0' && strlen(s) < 10 && s[strspn(s, "0123456789")] == '\0') {
    *out = atoi(s);
    return true;
  }
  if (n->node_case != PG_QUERY__NODE__NODE_A_CONST ||
      n->a_const->val_case != PG_QUERY__A__CONST__VAL_IVAL ||
      n->a_const->ival->ival < 0)
    return fail(t, RPG_UNSUPPORTED,
                "%s takes a non-negative integer constant", what);
  *out = n->a_const->ival->ival;
  return true;
}

static void scope_free(tr_t *t) {
  for (int i = 0; i < t->nsrcs; i++) {
    source_t *s = &t->srcs[i];
    for (int c = 0; c < s->ncols; c++) {
      if (s->refs != NULL)
        free(s->refs[c]);
      if (s->own != NULL)
        free((char *)s->own[c].name);
    }
    free(s->refs);
    free(s->own);
  }
  free(t->srcs);
  t->srcs = NULL;
  t->nsrcs = 0;
}

static source_t *add_source(tr_t *t, const char *name) {
  source_t *p = realloc(t->srcs, ((size_t)t->nsrcs + 1) * sizeof *p);
  if (p == NULL) {
    fail(t, RPG_OOM, "out of memory");
    return NULL;
  }
  t->srcs = p;
  p[t->nsrcs] = (source_t){.name = name, .id = t->ids++};
  return &p[t->nsrcs++];
}

/* A FROM entry whose columns are a query's outputs, after "(xcol " and the
 * query: they are renamed _s0, _s1, ... here. A select makes its outputs
 * one after another, each seeing those before it, so one read under the
 * names it writes, _c0, _c1, ..., would read its own outputs. */
static void add_query_source(tr_t *t, const char *name, const outs_t *o) {
  source_t *s = add_source(t, name);
  if (s == NULL)
    return;
  emit(t, " [");
  for (int c = 0; c < o->n; c++) {
    char ref[24];
    snprintf(ref, sizeof ref, "%s_s%d", c ? " " : "", c);
    emit(t, ref);
  }
  emit(t, "])");
  s->own = calloc((size_t)o->n + 1, sizeof *s->own);
  s->refs = calloc((size_t)o->n + 1, sizeof *s->refs);
  s->cols = s->own;
  for (int c = 0; s->own != NULL && s->refs != NULL && c < o->n; c++) {
    char ref[24];
    snprintf(ref, sizeof ref, "_s%d", c);
    s->own[c] = (rpg_column_t){strdup(o->names[c]), o->types[c]};
    s->refs[c] = strdup(ref);
    s->ncols = c + 1;
    if (s->own[c].name == NULL || s->refs[c] == NULL)
      break;
  }
  if (s->ncols != o->n || s->own == NULL || s->refs == NULL)
    fail(t, RPG_OOM, "out of memory");
}

/* The table a name in FROM stands for. Without a schema it is one of
 * pg_catalog's before one of rayforce's, as PostgreSQL's search path has
 * it; "public" is where rayforce's tables are. */
static const rpg_table_t *table_named(const tr_t *t, const PgQuery__RangeVar *rv,
                                      bool *is_ambiguous) {
  const char *q = rv->schemaname != NULL && *rv->schemaname ? rv->schemaname : NULL;
  const char *name = rv->relname;
  const rpg_table_t *found = NULL;
  bool folded = name_is_folded(name), ambiguous = false;
  for (int pass = 0; pass < 2 && found == NULL; pass++) {
    for (int i = 0; i < t->schema->ntables; i++) {
      const rpg_table_t *tb = &t->schema->tables[i];
      bool user = tb->schema == NULL;
      if (user != (pass == 1) ||
          (q != NULL && strcmp(q, user ? "public" : tb->schema) != 0) ||
          (q == NULL && !user && strcmp(tb->schema, "pg_catalog") != 0))
        continue;
      if (strcmp(tb->name, name) == 0) {
        found = tb;
        ambiguous = false;
        break;
      }
      if (folded && strcasecmp(tb->name, name) == 0) {
        ambiguous = found != NULL;
        found = tb;
      }
    }
  }
  *is_ambiguous = ambiguous;
  return found;
}

/* Note that the statement reads the catalog, or rayforce's tables: it may
 * not read both. */
static bool reads(tr_t *t, bool catalog) {
  if (t->ntables > 0 && catalog != t->res->catalog)
    return unsupported(t, "a statement that reads both the catalog and a table");
  t->ntables++;
  t->res->catalog = catalog;
  return true;
}

static const rpg_table_t *find_table(tr_t *t, const PgQuery__RangeVar *rv) {
  const char *q = rv->schemaname != NULL && *rv->schemaname ? rv->schemaname : NULL;
  const char *name = rv->relname;
  bool ambiguous;
  const rpg_table_t *found = table_named(t, rv, &ambiguous);
  if (found == NULL) {
    fail(t, RPG_NO_TABLE, "relation \"%s%s%s\" does not exist", q ? q : "",
         q ? "." : "", name);
  } else if (ambiguous) {
    fail(t, RPG_AMBIGUOUS, "relation \"%s\" is ambiguous", name);
  } else if (reads(t, found->schema != NULL)) {
    return found;
  }
  return NULL;
}

/* Whether an item of FROM has no rows whatever the tables hold: a row of
 * an always empty table would be needed for one. */
static bool from_empty(const tr_t *t, const PgQuery__Node *n) {
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_RANGE_VAR: {
    const PgQuery__RangeVar *rv = n->range_var;
    bool ambiguous;
    for (int i = 0; i < t->nctes; i++)
      if (strcmp(t->ctes[i].name, rv->relname) == 0)
        return false;
    const rpg_table_t *tb = table_named(t, rv, &ambiguous);
    return tb != NULL && tb->empty;
  }
  case PG_QUERY__NODE__NODE_JOIN_EXPR: {
    const PgQuery__JoinExpr *j = n->join_expr;
    bool l = from_empty(t, j->larg), r = from_empty(t, j->rarg);
    return j->jointype == PG_QUERY__JOIN_TYPE__JOIN_INNER   ? l || r
           : j->jointype == PG_QUERY__JOIN_TYPE__JOIN_LEFT  ? l
           : j->jointype == PG_QUERY__JOIN_TYPE__JOIN_RIGHT ? r
                                                            : l && r;
  }
  case PG_QUERY__NODE__NODE_RANGE_SUBSELECT:
    return n->range_subselect->subquery->node_case ==
               PG_QUERY__NODE__NODE_SELECT_STMT &&
           query_empty(t, n->range_subselect->subquery->select_stmt);
  default:
    return false;
  }
}

/* Whether a WHERE clause asks for the table a type is the row of, by
 * oid = typrelid: no type of this catalog is one, so no row is found. */
static bool no_type_table(const PgQuery__Node *w) {
  if (w == NULL)
    return false;
  if (w->node_case == PG_QUERY__NODE__NODE_BOOL_EXPR &&
      w->bool_expr->boolop == PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR) {
    for (size_t i = 0; i < w->bool_expr->n_args; i++)
      if (no_type_table(w->bool_expr->args[i]))
        return true;
    return false;
  }
  if (w->node_case != PG_QUERY__NODE__NODE_A_EXPR ||
      w->a_expr->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP || w->a_expr->lexpr == NULL ||
      op_name(w->a_expr) == NULL || strcmp(op_name(w->a_expr), "=") != 0)
    return false;
  const char *l = column_name(w->a_expr->lexpr), *r = column_name(w->a_expr->rexpr);
  return l != NULL && r != NULL &&
         ((strcmp(l, "oid") == 0 && strcmp(r, "typrelid") == 0) ||
          (strcmp(l, "typrelid") == 0 && strcmp(r, "oid") == 0));
}

static bool query_empty(const tr_t *t, const PgQuery__SelectStmt *s) {
  if (s->op != PG_QUERY__SET_OPERATION__SETOP_NONE)
    return query_empty(t, s->larg) && query_empty(t, s->rarg);
  if (s->n_group_clause == 0) /* an aggregate of no rows is still a row */
    for (size_t i = 0; i < s->n_target_list; i++)
      if (has_agg(s->target_list[i]->res_target->val))
        return false;
  if (t->res->catalog && no_type_table(s->where_clause))
    return true;
  for (size_t i = 0; i < s->n_from_clause; i++)
    if (from_empty(t, s->from_clause[i]))
      return true;
  return false;
}

/* The result of a query that query_empty says has no rows: its columns,
 * named as PostgreSQL names them, and no more of it read. A column whose
 * type its expression does not tell without the tables is text. false: the
 * columns cannot be told so, and nothing is written. */
static bool tr_empty(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o) {
  while (s->op != PG_QUERY__SET_OPERATION__SETOP_NONE)
    s = s->larg;
  for (size_t i = 0; i < s->n_target_list; i++) {
    const PgQuery__Node *v = s->target_list[i]->res_target->val;
    if (v->node_case != PG_QUERY__NODE__NODE_COLUMN_REF)
      continue;
    const PgQuery__ColumnRef *c = v->column_ref;
    if (c->n_fields == 0 ||
        c->fields[c->n_fields - 1]->node_case != PG_QUERY__NODE__NODE_STRING)
      return false; /* `*` needs the tables */
  }
  if (!reads(t, true))
    return true;
  rpg_buf_t cols = {0};
  emit(t, "(table [");
  for (size_t i = 0; i < s->n_target_list && !t->failed; i++) {
    const PgQuery__ResTarget *rt = s->target_list[i]->res_target;
    const PgQuery__Node *v = rt->val;
    const char *name = rt->name != NULL && *rt->name ? rt->name : NULL;
    if (name == NULL && v->node_case == PG_QUERY__NODE__NODE_COLUMN_REF)
      name = string_of(v->column_ref->fields[v->column_ref->n_fields - 1]);
    else if (name == NULL && v->node_case == PG_QUERY__NODE__NODE_FUNC_CALL)
      name = func_name(v->func_call);
    if (name == NULL)
      name = "?column?";
    int8_t type = type_of(t, v);
    if (type_symbol(type) == NULL)
      type = RAY_STR;
    char key[24];
    snprintf(key, sizeof key, "%s_c%d", i ? " " : "", o->n);
    emit(t, key);
    const char *parts[] = {" (as ", type_symbol(type), " [])"};
    for (int k = 0; k < 3; k++)
      rpg_put_bytes(&cols, parts[k], strlen(parts[k]));
    int8_t *types = realloc(o->types, ((size_t)o->n + 1) * sizeof *types);
    if (types != NULL) {
      o->types = types;
      types[o->n] = type;
    }
    if (types == NULL || !push(&o->exprs, &o->nexprs, strdup(key + (i ? 1 : 0))) ||
        !push(&o->names, &o->n, strdup(name)))
      fail(t, RPG_OOM, "out of memory");
  }
  emit(t, "] (list");
  if (cols.len > 0)
    rpg_put_bytes(&t->out, cols.data, cols.len);
  emit(t, "))");
  if (cols.oom)
    fail(t, RPG_OOM, "out of memory");
  rpg_buf_free(&cols);
  return true;
}

static void emit_table(tr_t *t, const rpg_table_t *tb) {
  if (tb->schema != NULL)
    EMIT(t, tb->schema, "_");
  emit(t, tb->name);
}

/* Make the table a statement changes the one its expressions read. */
static bool use_table(tr_t *t, const PgQuery__RangeVar *rv) {
  const rpg_table_t *tb = find_table(t, rv);
  if (tb != NULL && tb->schema != NULL) {
    fail(t, "42501", "permission denied for table %s", tb->name);
    return false;
  }
  source_t *s = tb ? add_source(t, rv->alias ? rv->alias->aliasname : tb->name)
                   : NULL;
  if (s == NULL)
    return false;
  s->cols = tb->cols;
  s->ncols = tb->ncols;
  t->table = tb;
  return true;
}

static void tr_query(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o);

/* One side of a join: its rows under names no other side has, with the
 * join's keys beside them. */
static void emit_side(tr_t *t, rpg_buf_t *text, int lo, int hi, int join,
                      char **keys, int nkeys) {
  char name[32];
  emit(t, "(select {from: ");
  emit_buf(t, text);
  for (int k = 0; k < nkeys; k++) {
    snprintf(name, sizeof name, " _j%d_%d: ", join, k);
    EMIT(t, name, keys[k]);
  }
  for (int i = lo; i < hi && !t->failed; i++) {
    source_t *s = &t->srcs[i];
    char **refs = calloc((size_t)s->ncols + 1, sizeof *refs);
    for (int c = 0; refs != NULL && c < s->ncols; c++) {
      snprintf(name, sizeof name, "_s%d_%d", s->id, c);
      EMIT(t, " ", name, ": ", ref_of(s, c));
      if ((refs[c] = strdup(name)) == NULL)
        fail(t, RPG_OOM, "out of memory");
    }
    if (refs == NULL) {
      fail(t, RPG_OOM, "out of memory");
      break;
    }
    for (int c = 0; s->refs != NULL && c < s->ncols; c++)
      free(s->refs[c]);
    free(s->refs);
    s->refs = refs;
  }
  emit(t, "})");
}

/* A join key as both sides can compare it. */
static char *key_text(const col_t *c, int8_t other) {
  bool number = is_int(c->type) || is_float(c->type);
  int8_t to = c->type == other                           ? c->type
              : is_int(c->type) && is_int(other)         ? RAY_I64
              : number && (is_int(other) || is_float(other)) ? RAY_F64
              : is_text(c->type) && is_text(other)       ? RAY_STR
                                                         : c->type;
  size_t cap = strlen(c->ref) + 16;
  char *text = malloc(cap);
  if (text != NULL && to != c->type)
    snprintf(text, cap, "(as %s %s)", type_symbol(to), c->ref);
  else if (text != NULL)
    strcpy(text, c->ref);
  return text;
}

static void tr_from(tr_t *t, const PgQuery__Node *n);

/* A FROM entry for an always empty table where it has no row to give: each
 * of its columns is a NULL. */
static void add_nulls(tr_t *t, const PgQuery__RangeVar *rv, const rpg_table_t *tb) {
  source_t *s = t->failed ? NULL
                          : add_source(t, rv->alias ? rv->alias->aliasname : tb->name);
  if (s == NULL)
    return;
  s->cols = tb->cols;
  s->refs = calloc((size_t)tb->ncols + 1, sizeof *s->refs);
  for (int c = 0; s->refs != NULL && c < tb->ncols; c++) {
    int8_t ty = tb->cols[c].type;
    s->refs[c] = strdup(ty == RAY_I32 ? "0Ni" : ty == RAY_BOOL ? "false" : "\"\"");
    if (s->refs[c] == NULL)
      break;
    s->ncols = c + 1;
  }
  if (s->ncols != tb->ncols)
    fail(t, RPG_OOM, "out of memory");
}

static void tr_join(tr_t *t, const PgQuery__JoinExpr *j) {
  const char *fn = j->jointype == PG_QUERY__JOIN_TYPE__JOIN_INNER  ? "inner-join"
                   : j->jointype == PG_QUERY__JOIN_TYPE__JOIN_LEFT ||
                             j->jointype == PG_QUERY__JOIN_TYPE__JOIN_RIGHT
                       ? "left-join"
                   : j->jointype == PG_QUERY__JOIN_TYPE__JOIN_FULL ? "full-join"
                                                                   : NULL;
  const char *refused = j->is_natural        ? "NATURAL JOIN"
                        : j->n_using_clause  ? "JOIN ... USING"
                        : j->alias           ? "an alias of a join"
                        : fn == NULL         ? "this join type"
                        : j->quals == NULL   ? "CROSS JOIN"
                                             : NULL;
  if (refused != NULL && !j->is_natural && j->n_using_clause == 0 &&
      j->quals == NULL && fn != NULL && j->alias == NULL)
    refused = "CROSS JOIN";
  /* An outer join onto an always empty table is the other side alone, the
   * table's columns NULL beside it whatever the condition. */
  const PgQuery__Node *kept = NULL, *none = NULL;
  if (j->jointype == PG_QUERY__JOIN_TYPE__JOIN_LEFT && from_empty(t, j->rarg))
    kept = j->larg, none = j->rarg;
  else if (j->jointype == PG_QUERY__JOIN_TYPE__JOIN_RIGHT && from_empty(t, j->larg))
    kept = j->rarg, none = j->larg;
  if (kept != NULL && !j->is_natural && j->n_using_clause == 0 && j->alias == NULL &&
      none->node_case == PG_QUERY__NODE__NODE_RANGE_VAR &&
      (none->range_var->alias == NULL || none->range_var->alias->n_colnames == 0)) {
    bool ambiguous;
    const rpg_table_t *tb = table_named(t, none->range_var, &ambiguous);
    if (none == j->larg)
      add_nulls(t, none->range_var, tb);
    tr_from(t, kept);
    if (none == j->rarg)
      add_nulls(t, none->range_var, tb);
    return;
  }
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }

  int join = t->ids++;
  int l0 = t->nsrcs;
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  tr_from(t, j->larg);
  rpg_buf_t left = swap_out(t, (rpg_buf_t){0});
  int l1 = t->nsrcs;
  tr_from(t, j->rarg);
  rpg_buf_t right = swap_out(t, saved);
  int r1 = t->nsrcs;

  /* The condition is taken apart at its ANDs: an equality of a column of
   * each side is a key, the rest filters the joined rows. */
  bool conj = j->quals->node_case == PG_QUERY__NODE__NODE_BOOL_EXPR &&
              j->quals->bool_expr->boolop == PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR;
  PgQuery__Node *const *terms = conj ? j->quals->bool_expr->args : &j->quals;
  size_t nterms = conj ? j->quals->bool_expr->n_args : 1;
  char **lkeys = NULL, **rkeys = NULL;
  int nl = 0, nr = 0;
  bool *rest = calloc(nterms, sizeof *rest);
  size_t nrest = 0;
  if (rest == NULL)
    fail(t, RPG_OOM, "out of memory");
  for (size_t i = 0; i < nterms && !t->failed; i++) {
    const PgQuery__AExpr *e =
        terms[i]->node_case == PG_QUERY__NODE__NODE_A_EXPR ? terms[i]->a_expr : NULL;
    const char *op = e && e->n_name == 1 ? string_of(e->name[0]) : NULL;
    const char *q, *name;
    col_t a, b;
    int sa = -1, sb = -1;
    if (e != NULL && e->kind == PG_QUERY__A__EXPR__KIND__AEXPR_OP && op != NULL &&
        strcmp(op, "=") == 0 && e->lexpr != NULL &&
        e->lexpr->node_case == PG_QUERY__NODE__NODE_COLUMN_REF &&
        e->rexpr->node_case == PG_QUERY__NODE__NODE_COLUMN_REF) {
      if (ref_names(e->lexpr->column_ref, &q, &name))
        sa = lookup(t, l0, r1, q, name, &a);
      if (ref_names(e->rexpr->column_ref, &q, &name))
        sb = lookup(t, l0, r1, q, name, &b);
    }
    if (sa < 0 || sb < 0 || (sa < l1) == (sb < l1)) {
      rest[i] = true;
      nrest++;
      continue;
    }
    const col_t *l = sa < l1 ? &a : &b, *r = sa < l1 ? &b : &a;
    if (!push(&lkeys, &nl, key_text(l, r->type)) ||
        !push(&rkeys, &nr, key_text(r, l->type)))
      fail(t, RPG_OOM, "out of memory");
  }

  /* What an outer join asks of the side that may be missing alone picks
   * the rows of that side to join. */
  bool outer_l = j->jointype == PG_QUERY__JOIN_TYPE__JOIN_LEFT;
  bool outer_r = j->jointype == PG_QUERY__JOIN_TYPE__JOIN_RIGHT;
  rpg_buf_t picked = {0};
  int npicked = 0;
  for (size_t i = 0; i < nterms && !t->failed && (outer_l || outer_r); i++) {
    char *cond = rest[i] ? side_text(t, terms[i], outer_l ? l1 : l0,
                                     outer_l ? r1 : l1)
                         : NULL;
    if (cond == NULL)
      continue;
    rpg_put_bytes(&picked, " ", 1);
    rpg_put_bytes(&picked, cond, strlen(cond));
    free(cond);
    rest[i] = false;
    nrest--;
    npicked++;
  }
  if (npicked > 0) {
    rpg_buf_t *side = outer_l ? &right : &left, with = {0};
    const char *head = "(select {from: ";
    const char *mid = npicked > 1 ? " where: (and" : " where:";
    const char *tail = npicked > 1 ? ")})" : "})";
    rpg_put_bytes(&with, head, strlen(head));
    rpg_put_bytes(&with, side->data, side->len);
    rpg_put_bytes(&with, mid, strlen(mid));
    rpg_put_bytes(&with, picked.data, picked.len);
    rpg_put_bytes(&with, tail, strlen(tail));
    if (with.oom || picked.oom)
      fail(t, RPG_OOM, "out of memory");
    rpg_buf_free(side);
    *side = with;
  }
  rpg_buf_free(&picked);

  if (!t->failed) {
    char key[32];
    bool swap = j->jointype == PG_QUERY__JOIN_TYPE__JOIN_RIGHT;
    if (nrest > 0)
      emit(t, "(select {from: ");
    EMIT(t, "(", fn, " [");
    for (int k = 0; k < nl; k++) {
      snprintf(key, sizeof key, "%s_j%d_%d", k ? " " : "", join, k);
      emit(t, key);
    }
    emit(t, "] ");
    if (swap)
      emit_side(t, &right, l1, r1, join, rkeys, nr);
    else
      emit_side(t, &left, l0, l1, join, lkeys, nl);
    emit(t, " ");
    if (swap)
      emit_side(t, &left, l0, l1, join, lkeys, nl);
    else
      emit_side(t, &right, l1, r1, join, rkeys, nr);
    emit(t, ")");
    if (nrest > 0) {
      emit(t, nrest > 1 ? " where: (and" : " where:");
      for (size_t i = 0; i < nterms; i++) {
        if (!rest[i])
          continue;
        emit(t, " ");
        tr_expr(t, terms[i], RAY_BOOL);
      }
      emit(t, nrest > 1 ? ")})" : "})");
    }
    if (nl == 0)
      unsupported(t, "a join with no equality between columns of its sides");
    else if (nrest > 0 && j->jointype != PG_QUERY__JOIN_TYPE__JOIN_INNER)
      unsupported(t, "an outer join on a condition between its sides that is "
                     "no equality of columns");
  }

  rpg_buf_free(&left);
  rpg_buf_free(&right);
  free_strings(lkeys, nl);
  free_strings(rkeys, nr);
  free(rest);
}

/* The search path as a table, the way pgjdbc writes it to rank the types
 * by: pg_namespace joined USING (nspname) to current_schemas() spread by
 * generate_series(), giving nspoid, nspname and r, the schema's place. */
static bool search_path_table(const PgQuery__SelectStmt *s) {
  if (s->n_target_list != 3 || s->n_from_clause != 1 || s->where_clause != NULL ||
      s->from_clause[0]->node_case != PG_QUERY__NODE__NODE_JOIN_EXPR)
    return false;
  static const char *const want[] = {"nspoid", "nspname", "r"};
  for (int i = 0; i < 3; i++) {
    const PgQuery__ResTarget *rt = s->target_list[i]->res_target;
    const char *name = rt->name != NULL && *rt->name ? rt->name : column_name(rt->val);
    if (name == NULL || strcmp(name, want[i]) != 0)
      return false;
  }
  const PgQuery__JoinExpr *j = s->from_clause[0]->join_expr;
  if (j->jointype != PG_QUERY__JOIN_TYPE__JOIN_INNER || j->n_using_clause != 1 ||
      strcmp(string_of(j->using_clause[0]), "nspname") != 0 ||
      j->larg->node_case != PG_QUERY__NODE__NODE_RANGE_VAR ||
      strcmp(j->larg->range_var->relname, "pg_namespace") != 0 ||
      j->rarg->node_case != PG_QUERY__NODE__NODE_RANGE_SUBSELECT ||
      j->rarg->range_subselect->subquery->node_case != PG_QUERY__NODE__NODE_SELECT_STMT)
    return false;
  const PgQuery__SelectStmt *in = j->rarg->range_subselect->subquery->select_stmt;
  if (in->n_from_clause != 1 ||
      in->from_clause[0]->node_case != PG_QUERY__NODE__NODE_RANGE_FUNCTION)
    return false;
  const PgQuery__RangeFunction *f = in->from_clause[0]->range_function;
  const PgQuery__Node *call = f->n_functions == 1 && f->functions[0]->node_case == PG_QUERY__NODE__NODE_LIST &&
                                      f->functions[0]->list->n_items > 0
                                  ? f->functions[0]->list->items[0]
                                  : NULL;
  return call != NULL && call->node_case == PG_QUERY__NODE__NODE_FUNC_CALL &&
         strcmp(func_name(call->func_call), "generate_series") == 0;
}

/* Write a FROM item as the table it is, and add its entries to the scope. */
static void tr_from(tr_t *t, const PgQuery__Node *n) {
  if (t->failed)
    return;
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_RANGE_VAR: {
    const PgQuery__RangeVar *rv = n->range_var;
    const char *alias = rv->alias ? rv->alias->aliasname : NULL;
    if (rv->alias != NULL && rv->alias->n_colnames > 0) {
      unsupported(t, "column aliases in FROM");
      return;
    }
    for (int i = t->nctes; i-- > 0;) {
      if (strcmp(t->ctes[i].name, rv->relname) != 0)
        continue;
      EMIT(t, "(xcol ", t->ctes[i].text);
      add_query_source(t, alias ? alias : t->ctes[i].name, &t->ctes[i].outs);
      return;
    }
    const rpg_table_t *tb = find_table(t, rv);
    source_t *s = tb ? add_source(t, alias ? alias : tb->name) : NULL;
    if (s == NULL)
      return;
    s->cols = tb->cols;
    s->ncols = tb->ncols;
    emit_table(t, tb);
    break;
  }
  case PG_QUERY__NODE__NODE_RANGE_SUBSELECT: {
    const PgQuery__RangeSubselect *r = n->range_subselect;
    outs_t o = {0};
    if (r->lateral || (r->alias != NULL && r->alias->n_colnames > 0) ||
        r->subquery->node_case != PG_QUERY__NODE__NODE_SELECT_STMT) {
      unsupported(t, r->lateral ? "LATERAL" : "this subquery in FROM");
      return;
    }
    emit(t, "(xcol ");
    if (search_path_table(r->subquery->select_stmt)) {
      /* the one schema of the search path: its oid, its name, its place */
      char *names[] = {"nspoid", "nspname", "r"};
      int8_t types[] = {RAY_I32, RAY_STR, RAY_I32};
      emit(t, "(table [_c0 _c1 _c2] (list (as 'I32 [2200]) (as 'STR [\"public\"]) "
              "(as 'I32 [1])))");
      add_query_source(t, r->alias ? r->alias->aliasname : NULL,
                       &(outs_t){.names = names, .types = types, .n = 3});
      break;
    }
    tr_query(t, r->subquery->select_stmt, &o);
    if (!t->failed)
      add_query_source(t, r->alias ? r->alias->aliasname : NULL, &o);
    outs_free(&o);
    break;
  }
  case PG_QUERY__NODE__NODE_JOIN_EXPR:
    tr_join(t, n->join_expr);
    break;
  default:
    unsupported(t, node_name(n));
  }
}

/* The expression a GROUP BY item stands for: itself, or the output it names
 * by position or, when no column has the name, by alias. */
static const PgQuery__Node *group_item(tr_t *t, const PgQuery__SelectStmt *s,
                                       const PgQuery__Node *n) {
  int out = -1;
  if (n->node_case == PG_QUERY__NODE__NODE_A_CONST &&
      n->a_const->val_case == PG_QUERY__A__CONST__VAL_IVAL) {
    out = n->a_const->ival->ival - 1;
    if (out < 0 || out >= (int)s->n_target_list) {
      fail(t, "42P10", "GROUP BY position %d is not in select list", out + 1);
      return NULL;
    }
  } else if (n->node_case == PG_QUERY__NODE__NODE_COLUMN_REF &&
             n->column_ref->n_fields == 1) {
    const char *name = string_of(n->column_ref->fields[0]);
    col_t c;
    if (name != NULL && lookup(t, 0, t->nsrcs, NULL, name, &c) == COL_ABSENT)
      for (size_t i = 0; i < s->n_target_list && out < 0; i++)
        if (strcmp(s->target_list[i]->res_target->name, name) == 0)
          out = (int)i;
  }
  return out < 0 ? n : s->target_list[out]->res_target->val;
}

static void joins_free(joins_t *joins) {
  for (int i = 0; i < joins->n; i++) {
    free(joins->v[i].sig);
    free(joins->v[i].keys);
    free(joins->v[i].left);
    free(joins->v[i].right);
  }
  free(joins->v);
  memset(joins, 0, sizeof *joins);
}

/* A query, written to the output; its columns are _c0, _c1, ... and `o`
 * tells their names and types. Its FROM is a scope of its own. */
/* LIMIT and OFFSET, as the take: of a select. */
static void tr_limit(tr_t *t, const PgQuery__SelectStmt *s) {
  int32_t count = 0, offset = 0;
  bool limited = s->limit_count != NULL;
  if (s->limit_offset != NULL && limit_of(t, s->limit_offset, "OFFSET", &offset) && !limited)
    count = INT32_MAX; /* OFFSET alone: every row behind it */
  if ((limited && limit_of(t, s->limit_count, "LIMIT", &count)) || (!limited && offset > 0)) {
    char take[48];
    if (offset > 0)
      snprintf(take, sizeof take, " take: [%d %d]", offset, count);
    else
      snprintf(take, sizeof take, " take: %d", count);
    emit(t, take);
  }
}

static void tr_body(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o) {
  if (query_empty(t, s) && tr_empty(t, s, o))
    return;
  /* A UNION with a side that has no rows is its other side, each row once
   * unless it is UNION ALL; its columns are named by the left. */
  if (s->op == PG_QUERY__SET_OPERATION__SETOP_UNION && s->n_sort_clause == 0 &&
      s->limit_count == NULL && s->limit_offset == NULL &&
      query_empty(t, s->larg) != query_empty(t, s->rarg)) {
    bool left = query_empty(t, s->rarg);
    emit(t, s->all ? "" : "(distinct ");
    tr_query(t, left ? s->larg : s->rarg, o);
    emit(t, s->all ? "" : ")");
    outs_t named = {0};
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    bool told = left || t->failed || (tr_empty(t, s->larg, &named) && named.n == o->n);
    rpg_buf_t unused = swap_out(t, saved);
    rpg_buf_free(&unused);
    if (!told)
      unsupported(t, "a set operation");
    for (int i = 0; i < named.n && told && !left && !t->failed; i++) {
      char *name = o->names[i];
      o->names[i] = named.names[i];
      named.names[i] = name;
    }
    outs_free(&named);
    return;
  }
  /* UNION ALL: the rows of one side, then of the other, column by column
   * of one type; sorted and cut by the names and places of its outputs. */
  if (s->op == PG_QUERY__SET_OPERATION__SETOP_UNION && s->all) {
    outs_t right = {0};
    rpg_buf_t query = swap_out(t, (rpg_buf_t){0});
    tr_query(t, s->larg, o);
    rpg_buf_t lside = swap_out(t, (rpg_buf_t){0});
    tr_query(t, s->rarg, &right);
    rpg_buf_t rside = swap_out(t, query);
    if (!t->failed && right.n != o->n)
      fail(t, RPG_SYNTAX, "each UNION query must have the same number of columns");
    /* Numbers of two kinds are made the wider, and text of two kinds
     * text, on the side that is not: as PostgreSQL does. */
    int8_t *to = calloc((size_t)o->n + 1, 1);
    bool lcast = false, rcast = false;
    if (to == NULL)
      fail(t, RPG_OOM, "out of memory");
    for (int i = 0; i < o->n && !t->failed; i++) {
      int8_t l = o->types[i], r = right.types[i];
      to[i] = l == r                         ? l
              : is_int(l) && is_int(r)       ? RAY_I64
              : is_number(l) && is_number(r) ? RAY_F64
              : is_text(l) && is_text(r)     ? RAY_STR
                                             : 0;
      if (l != r && to[i] == 0)
        fail(t, "42804",
             "UNION types of column %d cannot be matched: a cast on one side makes them one",
             i + 1);
      lcast = lcast || l != to[i];
      rcast = rcast || r != to[i];
    }
    emit(t, "(select {from: (union-all ");
    for (int side = 0; side < 2 && !t->failed; side++) {
      const int8_t *was = side ? right.types : o->types;
      bool cast = side ? rcast : lcast;
      emit(t, side ? " " : "");
      emit(t, cast ? "(select {from: " : "");
      emit_buf(t, side ? &rside : &lside);
      for (int i = 0; cast && i < o->n; i++) {
        char col[64];
        if (was[i] == to[i])
          snprintf(col, sizeof col, " _c%d: _c%d", i, i);
        else
          snprintf(col, sizeof col, " _c%d: (as %s _c%d)", i, type_symbol(to[i]), i);
        emit(t, col);
      }
      emit(t, cast ? "})" : "");
    }
    emit(t, ")");
    for (int i = 0; i < o->n && !t->failed; i++)
      o->types[i] = to[i];
    free(to);
    rpg_buf_free(&lside);
    rpg_buf_free(&rside);
    outs_free(&right);
    tr_sort(t, s, o, false, true);
    tr_limit(t, s);
    emit(t, "})");
    return;
  }
  bool distinct = s->n_distinct_clause > 0;
  const char *refused =
      distinct && s->distinct_clause[0]->node_case != PG_QUERY__NODE__NODE__NOT_SET
          ? "DISTINCT ON"
      : s->group_distinct                                     ? "GROUP BY DISTINCT"
      : s->into_clause                                        ? "SELECT INTO"
      : s->n_window_clause                                    ? "WINDOW"
      : s->n_values_lists                                     ? "VALUES"
      : s->n_locking_clause                                   ? "FOR UPDATE"
      : s->op != PG_QUERY__SET_OPERATION__SETOP_NONE          ? "a set operation"
      : s->limit_option == PG_QUERY__LIMIT_OPTION__LIMIT_OPTION_WITH_TIES
          ? "WITH TIES"
      : s->n_from_clause > 2 ? "more than two items in FROM"
      : s->n_from_clause == 2 && s->where_clause == NULL ? "CROSS JOIN"
                                                         : NULL;
  for (size_t i = 0; i < s->n_target_list && refused == NULL; i++)
    if (s->target_list[i]->node_case == PG_QUERY__NODE__NODE_RES_TARGET &&
        has_over(s->target_list[i]->res_target->val))
      refused = "a window function";
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }

  bool grouped = s->n_group_clause > 0 || s->having_clause != NULL;
  for (size_t i = 0; i < s->n_target_list && !grouped; i++)
    grouped = has_agg(s->target_list[i]->res_target->val);

  /* The clauses are written apart and put together at the end, since the
   * aggregates of the inner select are only known once the outer is. */
  group_t grp = {0};
  rpg_buf_t from = {0}, where = {0}, targets = {0}, having = {0}, sort = {0};
  rpg_buf_t query = swap_out(t, (rpg_buf_t){0});
  /* A subquery is joined to FROM where what is written of it stands in a
   * select over FROM itself: in WHERE, and among columns not grouped. */
  joins_t joins = {0}, *around = t->joins;
  t->joins = NULL;

  /* With no FROM the expressions are evaluated once: over a table of one
   * row. */
  if (s->n_from_clause == 2) {
    /* FROM a, b WHERE ... is a JOIN b ON ...: the equalities between
     * their columns are its keys. */
    PgQuery__JoinExpr j = PG_QUERY__JOIN_EXPR__INIT;
    j.jointype = PG_QUERY__JOIN_TYPE__JOIN_INNER;
    j.larg = s->from_clause[0];
    j.rarg = s->from_clause[1];
    j.quals = s->where_clause;
    tr_join(t, &j);
  } else if (s->n_from_clause > 0) {
    tr_from(t, s->from_clause[0]);
  } else {
    emit(t, "(table [_] (list [0]))");
  }
  from = swap_out(t, (rpg_buf_t){0});

  t->joins = s->n_from_clause == 1 ? &joins : NULL;
  if (s->where_clause != NULL && s->n_from_clause != 2) {
    emit(t, " where: ");
    tr_expr(t, s->where_clause, RAY_BOOL);
  }
  where = swap_out(t, (rpg_buf_t){0});

  for (size_t i = 0; i < s->n_group_clause && !t->failed; i++) {
    const PgQuery__Node *item = group_item(t, s, s->group_clause[i]);
    if (item == NULL)
      break;
    char *text = expr_text(t, item, false);
    if (text == NULL)
      tr_expr(t, item, 0); /* reports why */
    if (!t->failed && !push(&grp.keys, &grp.nkeys, text))
      fail(t, RPG_OOM, "out of memory");
  }
  t->out.len = 0;

  if (grouped)
    t->grp = &grp;
  tr_targets(t, s, o);
  targets = swap_out(t, (rpg_buf_t){0});
  t->joins = NULL;
  if (s->having_clause != NULL) {
    emit(t, " where: ");
    tr_expr(t, s->having_clause, RAY_BOOL);
  }
  having = swap_out(t, (rpg_buf_t){0});
  tr_sort(t, s, o, !grouped && !distinct, distinct);
  t->grp = NULL;

  tr_limit(t, s);
  sort = swap_out(t, query);
  t->joins = around;
  for (int i = 0; i < joins.n && !t->failed; i++) {
    rpg_buf_t with = swap_out(t, (rpg_buf_t){0});
    EMIT(t, "(left-join ", joins.v[i].keys, " (update {from: ");
    emit_buf(t, &from);
    EMIT(t, joins.v[i].left, "}) ", joins.v[i].right, ")");
    rpg_buf_free(&from);
    from = swap_out(t, with);
  }
  joins_free(&joins);

  if (distinct)
    emit(t, "(select {from: (distinct ");
  emit(t, "(select {from: ");
  if (grouped) {
    char key[24];
    emit(t, "(select {from: ");
    emit_buf(t, &from);
    if (grp.nkeys > 0)
      emit(t, " by: {");
    for (int i = 0; i < grp.nkeys; i++) {
      snprintf(key, sizeof key, "%s_g%d: ", i ? " " : "", i);
      emit(t, key);
      emit(t, grp.keys[i]);
    }
    if (grp.nkeys > 0)
      emit(t, "}");
    for (int i = 0; i < grp.naggs; i++) {
      snprintf(key, sizeof key, " _a%d: ", i);
      emit(t, key);
      emit(t, grp.aggs[i]);
    }
    emit_buf(t, &where);
    emit(t, "})");
    emit_buf(t, &targets);
    emit_buf(t, &having);
  } else {
    emit_buf(t, &from);
    emit_buf(t, &targets);
    emit_buf(t, &where);
  }
  if (distinct)
    emit(t, "}))");
  emit_buf(t, &sort);
  emit(t, "})");

  rpg_buf_free(&from);
  rpg_buf_free(&where);
  rpg_buf_free(&targets);
  rpg_buf_free(&having);
  free_strings(grp.keys, grp.nkeys);
  free_strings(grp.aggs, grp.naggs);
}

static void tr_query(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o) {
  source_t *srcs = t->srcs;
  int nsrcs = t->nsrcs, nctes = t->nctes;
  group_t *grp = t->grp;
  t->srcs = NULL;
  t->nsrcs = 0;
  t->grp = NULL;

  if (s->with_clause != NULL && s->with_clause->recursive)
    unsupported(t, "WITH RECURSIVE");
  for (size_t i = 0; s->with_clause && i < s->with_clause->n_ctes && !t->failed; i++) {
    const PgQuery__CommonTableExpr *c = s->with_clause->ctes[i]->common_table_expr;
    cte_t cte = {.name = c->ctename};
    if (c->ctequery->node_case != PG_QUERY__NODE__NODE_SELECT_STMT ||
        c->n_aliascolnames > 0 || c->search_clause || c->cycle_clause) {
      unsupported(t, "this WITH query");
      break;
    }
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    tr_query(t, c->ctequery->select_stmt, &cte.outs);
    rpg_put_bytes(&t->out, "", 1);
    rpg_buf_t text = swap_out(t, saved);
    cte_t *p = realloc(t->ctes, ((size_t)t->nctes + 1) * sizeof *p);
    if (t->failed || text.oom || p == NULL) {
      fail(t, RPG_OOM, "out of memory");
      rpg_buf_free(&text);
      outs_free(&cte.outs);
      if (p != NULL)
        t->ctes = p;
      break;
    }
    cte.text = (char *)text.data;
    t->ctes = p;
    p[t->nctes++] = cte;
  }
  if (!t->failed)
    tr_body(t, s, o);

  while (t->nctes > nctes) {
    cte_t *c = &t->ctes[--t->nctes];
    free(c->text);
    outs_free(&c->outs);
  }
  scope_free(t);
  t->srcs = srcs;
  t->nsrcs = nsrcs;
  t->grp = grp;
}

static void subs_free(subs_t *subs) {
  free_strings(subs->texts, subs->n);
  memset(subs, 0, sizeof *subs);
}

/* `body`, which names the subqueries of `subs`, as Rayfall that runs them
 * first: ((fn [_q0 _q1] body) text0 text1). */
static void emit_with_subs(tr_t *t, const char *body, const subs_t *subs) {
  char name[16];
  if (subs->n == 0) {
    emit(t, body);
    return;
  }
  emit(t, "((fn [");
  for (int i = 0; i < subs->n; i++) {
    snprintf(name, sizeof name, i ? " _q%d" : "_q%d", i);
    emit(t, name);
  }
  EMIT(t, "] ", body, ")");
  for (int i = 0; i < subs->n; i++)
    EMIT(t, " ", subs->texts[i]);
  emit(t, ")");
}

/* The name `text`, which is taken, is run under: one it has already if
 * the same was asked for before. */
static void emit_sub(tr_t *t, char *text) {
  subs_t *subs = t->subs;
  char name[16];
  int i = 0;
  while (text != NULL && i < subs->n && strcmp(subs->texts[i], text) != 0)
    i++;
  if (text == NULL || (i == subs->n && !push(&subs->texts, &subs->n, text))) {
    free(text);
    fail(t, RPG_OOM, "out of memory");
    return;
  }
  if (subs->texts[i] != text)
    free(text);
  snprintf(name, sizeof name, "_q%d", i);
  emit(t, name);
}

/* A subquery of an expression as Rayfall, owned, its outputs in `o`: with
 * its own subqueries run first, so that it stands by itself. It sees no
 * column of the query around it. NULL when it does not translate: then
 * with `why` nothing is reported, and why not is there, to be freed. */
static char *sub_text(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o, char state[6],
                      char **why) {
  subs_t own = {0};
  tr_t in = *t;
  in.out = (rpg_buf_t){0};
  in.subs = &own;
  in.sublevel++;
  if (in.sublevel > MAX_SUBQUERIES)
    fail(&in, "54001", "subqueries are nested too deep");
  else if (s->with_clause != NULL)
    unsupported(&in, "WITH in a subquery of an expression");
  else
    tr_query(&in, s, o);
  rpg_put_bytes(&in.out, "", 1);
  t->ctes = in.ctes;
  t->ids = in.ids;
  t->ntables = in.ntables;
  char *text = NULL;
  if (in.out.oom && !in.failed)
    fail(&in, RPG_OOM, "out of memory");
  if (!in.failed) {
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    emit_with_subs(t, (char *)in.out.data, &own);
    rpg_put_bytes(&t->out, "", 1);
    rpg_buf_t done = swap_out(t, saved);
    if (done.oom) {
      rpg_buf_free(&done);
      fail(&in, RPG_OOM, "out of memory");
    } else {
      text = (char *)done.data;
    }
  }
  rpg_buf_free(&in.out);
  subs_free(&own);
  if (in.failed && why != NULL) {
    /* the failure is the caller's to weigh: another reading may do */
    memcpy(state, t->res->sqlstate, 6);
    *why = t->res->error;
    t->res->error = NULL;
    memset(t->res->sqlstate, 0, 6);
  } else if (in.failed) {
    t->failed = true;
  }
  return text;
}

/* Whether `expr` speaks of the subquery's own tables alone: as its WHERE,
 * or as its one column, whose type is then *type. */
static bool inner_only(tr_t *t, const PgQuery__SelectStmt *s, PgQuery__Node *expr, bool as_where,
                       int8_t *type) {
  PgQuery__Integer i1 = PG_QUERY__INTEGER__INIT;
  PgQuery__AConst c1 = PG_QUERY__A__CONST__INIT;
  PgQuery__ResTarget target = PG_QUERY__RES_TARGET__INIT;
  PgQuery__Node one = PG_QUERY__NODE__INIT, target_node = PG_QUERY__NODE__INIT;
  PgQuery__Node *targets[1] = {&target_node};
  PgQuery__SelectStmt p = *s;
  i1.ival = 1;
  c1.val_case = PG_QUERY__A__CONST__VAL_IVAL;
  c1.ival = &i1;
  one.node_case = PG_QUERY__NODE__NODE_A_CONST;
  one.a_const = &c1;
  target.val = as_where ? &one : expr;
  target_node.node_case = PG_QUERY__NODE__NODE_RES_TARGET;
  target_node.res_target = &target;
  p.target_list = targets;
  p.n_target_list = 1;
  p.where_clause = as_where ? expr : NULL;
  p.limit_count = p.limit_offset = p.having_clause = NULL;
  p.n_sort_clause = p.n_distinct_clause = p.n_group_clause = 0;
  outs_t o = {0};
  char state[6], *why = NULL;
  char *text = sub_text(t, &p, &o, state, &why);
  bool ok = text != NULL && !t->failed;
  if (ok && type != NULL)
    *type = o.n == 1 ? o.types[0] : 0;
  free(text);
  free(why);
  outs_free(&o);
  return ok;
}

/* The type of the one column of a subquery, 0 when it is not known. */
static int8_t sub_type(tr_t *t, const PgQuery__SelectStmt *s) {
  for (int i = 0; i < *t->nsubtypes; i++)
    if ((*t->subtypes)[i].stmt == s)
      return (*t->subtypes)[i].type;
  rpg_sql_t scratch = {.catalog = t->res->catalog};
  tr_t probe = *t;
  probe.res = &scratch;
  probe.failed = false;
  outs_t o = {0};
  char state[6], *why = NULL;
  char *text = sub_text(&probe, s, &o, state, &why);
  t->ctes = probe.ctes;
  int8_t type = text != NULL && o.n == 1 ? o.types[0] : 0;
  /* one that names a column of the query around it: its column is of
   * its own tables, and of the type it has over them */
  if (text == NULL && s->n_target_list == 1 &&
      s->target_list[0]->node_case == PG_QUERY__NODE__NODE_RES_TARGET &&
      s->target_list[0]->res_target->val != NULL)
    (void)inner_only(&probe, s, s->target_list[0]->res_target->val, false, &type);
  t->ctes = probe.ctes;
  free(text);
  free(why);
  free(scratch.error);
  free(scratch.ptypes);
  outs_free(&o);
  subtype_t *known = realloc(*t->subtypes, ((size_t)*t->nsubtypes + 1) * sizeof *known);
  if (known != NULL) {
    known[*t->nsubtypes] = (subtype_t){s, type};
    *t->subtypes = known;
    ++*t->nsubtypes;
  }
  return type;
}

/* EXISTS (SELECT ... FROM b WHERE b.k = a.k AND ...), which names a column
 * of the query around it: where one equality alone does, and nothing is
 * grouped or cut, it is a.k IN (SELECT b.k FROM b WHERE ...). That
 * subquery as Rayfall, owned, with *outer the column it is asked of; NULL
 * when the subquery is not such a one. */
static char *decorrelate(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o,
                         const PgQuery__Node **outer) {
  const PgQuery__Node *w = s->where_clause;
  if (w == NULL || s->n_group_clause > 0 || s->having_clause != NULL ||
      s->op != PG_QUERY__SET_OPERATION__SETOP_NONE || s->n_values_lists > 0 ||
      s->limit_offset != NULL || s->n_distinct_clause > 0)
    return NULL;
  /* LIMIT 1, which some write here, takes nothing from whether there is a row */
  if (s->limit_count != NULL &&
      (s->limit_count->node_case != PG_QUERY__NODE__NODE_A_CONST ||
       s->limit_count->a_const->val_case != PG_QUERY__A__CONST__VAL_IVAL ||
       s->limit_count->a_const->ival->ival < 1))
    return NULL;
  for (size_t i = 0; i < s->n_target_list; i++)
    if (s->target_list[i]->node_case != PG_QUERY__NODE__NODE_RES_TARGET ||
        s->target_list[i]->res_target->val == NULL ||
        has_agg(s->target_list[i]->res_target->val))
      return NULL; /* an aggregate is a row whatever it counts */
  bool all = w->node_case == PG_QUERY__NODE__NODE_BOOL_EXPR &&
             w->bool_expr->boolop == PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR;
  size_t n = all ? w->bool_expr->n_args : 1;
  PgQuery__Node **args = all ? w->bool_expr->args : (PgQuery__Node **)&s->where_clause;
  PgQuery__Node **rest = malloc(n * sizeof *rest);
  char *text = NULL;
  for (size_t i = 0; rest != NULL && text == NULL && i < n && !t->failed; i++) {
    const PgQuery__AExpr *e = args[i]->node_case == PG_QUERY__NODE__NODE_A_EXPR ? args[i]->a_expr : NULL;
    if (e == NULL || e->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP || e->lexpr == NULL ||
        e->rexpr == NULL || op_name(e) == NULL || strcmp(op_name(e), "=") != 0)
      continue;
    size_t left = 0;
    for (size_t k = 0; k < n; k++)
      if (k != i)
        rest[left++] = args[k];
    for (int side = 0; side < 2 && text == NULL && !t->failed; side++) {
      PgQuery__Node *inner = side ? e->rexpr : e->lexpr, *out = side ? e->lexpr : e->rexpr;
      if (uncast(out)->node_case != PG_QUERY__NODE__NODE_COLUMN_REF)
        continue;
      PgQuery__ResTarget target = PG_QUERY__RES_TARGET__INIT;
      PgQuery__Node target_node = PG_QUERY__NODE__INIT, where_node = PG_QUERY__NODE__INIT;
      PgQuery__Node *targets[1] = {&target_node};
      PgQuery__BoolExpr others = PG_QUERY__BOOL_EXPR__INIT;
      PgQuery__SelectStmt c = *s;
      target.val = inner;
      target_node.node_case = PG_QUERY__NODE__NODE_RES_TARGET;
      target_node.res_target = &target;
      others.boolop = PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR;
      others.args = rest;
      others.n_args = left;
      where_node.node_case = PG_QUERY__NODE__NODE_BOOL_EXPR;
      where_node.bool_expr = &others;
      c.target_list = targets;
      c.n_target_list = 1;
      c.where_clause = left == 0 ? NULL : left == 1 ? rest[0] : &where_node;
      c.limit_count = NULL;
      c.n_sort_clause = 0;
      char state[6], *why = NULL;
      outs_free(o);
      text = sub_text(t, &c, o, state, &why);
      free(why);
      *outer = out;
    }
  }
  free(rest);
  return text;
}

/* What is being written, ended, as the subquery it is: its name stands in
 * its place in `saved`, which is written on. */
static void end_sub(tr_t *t, rpg_buf_t saved) {
  rpg_put_bytes(&t->out, "", 1);
  rpg_buf_t sub = swap_out(t, saved);
  if (sub.oom || t->failed) {
    rpg_buf_free(&sub);
    if (!t->failed)
      fail(t, RPG_OOM, "out of memory");
    return;
  }
  emit_sub(t, (char *)sub.data);
}

static void cat(rpg_buf_t *b, const char *s) { rpg_put_bytes(b, s, strlen(s)); }

/* A subquery that names columns of the query around it, each held equal
 * in its WHERE to an expression of its own tables, the rest of the WHERE
 * of those tables alone:
 *
 *   (SELECT sum(b.v) FROM b WHERE b.k = a.k AND b.j = a.j AND b.ok)
 *
 * It is SELECT b.k, b.j, sum(b.v) FROM b WHERE b.ok GROUP BY b.k, b.j, one
 * row for each pair, to which the rows of the query are joined by a.k and
 * a.j: the sum is a column of the join, NULL where no row was joined.
 * EXISTS is whether one was, and x IN (...) is EXISTS with x for one more
 * key. Written here is that column; the join is added to the FROM of the
 * SELECT being read. false: the subquery is not of this kind, or does
 * not stand where a join can be added, and nothing is written. */
static bool tr_joined(tr_t *t, const PgQuery__SubLink *l) {
  static const PgQuery__ResTarget target0 = PG_QUERY__RES_TARGET__INIT;
  static const PgQuery__NullTest test0 = PG_QUERY__NULL_TEST__INIT;
  static const PgQuery__Node node0 = PG_QUERY__NODE__INIT;
  const PgQuery__SelectStmt *s = l->subselect->select_stmt;
  bool exists = l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXISTS_SUBLINK;
  bool in = l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__ANY_SUBLINK;
  const PgQuery__Node *w = s->where_clause;
  if (w == NULL || s->n_group_clause > 0 || s->having_clause != NULL ||
      s->op != PG_QUERY__SET_OPERATION__SETOP_NONE || s->n_values_lists > 0 ||
      s->limit_offset != NULL || s->n_distinct_clause > 0 || s->n_window_clause > 0 ||
      s->n_locking_clause > 0 || s->with_clause != NULL || (!exists && s->n_target_list != 1))
    return false;
  bool cut = s->limit_count != NULL;
  if (cut && (s->limit_count->node_case != PG_QUERY__NODE__NODE_A_CONST ||
              s->limit_count->a_const->val_case != PG_QUERY__A__CONST__VAL_IVAL ||
              s->limit_count->a_const->ival->ival < 1))
    return false;
  /* LIMIT 2 of two rows is two rows still, where one value is asked for */
  cut = cut && (exists || in || s->limit_count->a_const->ival->ival == 1);
  for (size_t i = 0; i < s->n_target_list; i++)
    if (s->target_list[i]->node_case != PG_QUERY__NODE__NODE_RES_TARGET ||
        s->target_list[i]->res_target->val == NULL ||
        ((exists || in) && has_agg(s->target_list[i]->res_target->val)))
      return false; /* an aggregate there is a row whatever it counts */
  PgQuery__Node *val = exists ? NULL : s->target_list[0]->res_target->val;
  bool scalar = !exists && !in, agg = scalar && has_agg(val);
  /* of aggregates, one alone: count() of no rows is 0, and what is made
   * of several could not be told from NULL */
  if ((agg && agg_name(val) == NULL) || (scalar && !agg && s->n_sort_clause > 0))
    return false;
  bool counted = agg && strcmp(agg_name(val), "count") == 0;
  bool once = scalar && !agg && !cut; /* two rows for one key are refused */

  bool all = w->node_case == PG_QUERY__NODE__NODE_BOOL_EXPR &&
             w->bool_expr->boolop == PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR;
  size_t n = all ? w->bool_expr->n_args : 1, left = 0;
  PgQuery__Node **args = all ? w->bool_expr->args : (PgQuery__Node **)&s->where_clause;
  PgQuery__Node **rest = malloc((n + MAX_KEYS + 1) * sizeof *rest);
  PgQuery__Node *inner[MAX_KEYS + 1];
  const PgQuery__Node *outer[MAX_KEYS + 1];
  int nk = 0;
  bool ok = rest != NULL;
  for (size_t i = 0; ok && i < n; i++) {
    if (inner_only(t, s, args[i], true, NULL)) {
      rest[left++] = args[i];
      continue;
    }
    const PgQuery__AExpr *e = args[i]->node_case == PG_QUERY__NODE__NODE_A_EXPR ? args[i]->a_expr : NULL;
    ok = !t->failed && nk < MAX_KEYS && e != NULL && e->kind == PG_QUERY__A__EXPR__KIND__AEXPR_OP &&
         e->lexpr != NULL && e->rexpr != NULL && op_name(e) != NULL && strcmp(op_name(e), "=") == 0;
    if (!ok)
      break;
    bool first = inner_only(t, s, e->lexpr, false, NULL);
    ok = first || inner_only(t, s, e->rexpr, false, NULL);
    inner[nk] = first ? e->lexpr : e->rexpr;
    outer[nk++] = first ? e->rexpr : e->lexpr;
  }
  ok = ok && nk > 0;
  if (ok && in) {
    inner[nk] = val;
    outer[nk++] = l->testexpr;
  }
  /* what it is held equal to is a column: an expression might speak of
   * both queries, and be read as of this one */
  for (int k = 0; ok && k < nk; k++)
    ok = outer[k] != NULL && uncast(outer[k])->node_case == PG_QUERY__NODE__NODE_COLUMN_REF &&
         uncast(inner[k])->node_case != PG_QUERY__NODE__NODE_A_CONST;
  if (!ok) {
    free(rest);
    return false;
  }

  /* SELECT keys, value FROM ... WHERE rest AND each key IS NOT NULL GROUP BY keys */
  PgQuery__ResTarget target[MAX_KEYS + 3];
  PgQuery__NullTest test[MAX_KEYS + 1];
  PgQuery__Node target_node[MAX_KEYS + 3], test_node[MAX_KEYS + 1], *targets[MAX_KEYS + 3];
  PgQuery__String count_name = PG_QUERY__STRING__INIT, min_name = PG_QUERY__STRING__INIT;
  PgQuery__FuncCall count = PG_QUERY__FUNC_CALL__INIT, min = PG_QUERY__FUNC_CALL__INIT;
  PgQuery__Node count_node = node0, min_node = node0, count_str = node0, min_str = node0;
  PgQuery__Node *count_names[1] = {&count_str}, *min_names[1] = {&min_str}, *min_args[1] = {val};
  PgQuery__BoolExpr others = PG_QUERY__BOOL_EXPR__INIT;
  PgQuery__Node where_node = node0;
  PgQuery__SelectStmt q = *s;
  count_name.sval = "count";
  count_str.node_case = PG_QUERY__NODE__NODE_STRING;
  count_str.string = &count_name;
  count.funcname = count_names;
  count.n_funcname = 1;
  count.agg_star = true;
  count_node.node_case = PG_QUERY__NODE__NODE_FUNC_CALL;
  count_node.func_call = &count;
  min_name.sval = "min";
  min_str.node_case = PG_QUERY__NODE__NODE_STRING;
  min_str.string = &min_name;
  min.funcname = min_names;
  min.n_funcname = 1;
  min.args = min_args;
  min.n_args = 1;
  min_node.node_case = PG_QUERY__NODE__NODE_FUNC_CALL;
  min_node.func_call = &min;
  int nt = 0;
  for (int k = 0; k < nk; k++) {
    target[nt] = target0;
    target[nt++].val = inner[k];
    test[k] = test0;
    test[k].arg = inner[k];
    test[k].nulltesttype = PG_QUERY__NULL_TEST_TYPE__IS_NOT_NULL;
    test_node[k] = node0;
    test_node[k].node_case = PG_QUERY__NODE__NODE_NULL_TEST;
    test_node[k].null_test = &test[k];
    rest[left++] = &test_node[k];
  }
  target[nt] = target0;
  target[nt++].val = !scalar ? &count_node : agg ? val : &min_node;
  if (once) {
    target[nt] = target0;
    target[nt++].val = &count_node;
  }
  for (int i = 0; i < nt; i++) {
    target_node[i] = node0;
    target_node[i].node_case = PG_QUERY__NODE__NODE_RES_TARGET;
    target_node[i].res_target = &target[i];
    targets[i] = &target_node[i];
  }
  others.boolop = PG_QUERY__BOOL_EXPR_TYPE__AND_EXPR;
  others.args = rest;
  others.n_args = left;
  where_node.node_case = PG_QUERY__NODE__NODE_BOOL_EXPR;
  where_node.bool_expr = &others;
  q.target_list = targets;
  q.n_target_list = (size_t)nt;
  q.group_clause = inner;
  q.n_group_clause = (size_t)nk;
  q.where_clause = left == 1 ? rest[0] : &where_node;
  q.limit_count = NULL;
  q.n_sort_clause = 0;
  outs_t o = {0};
  char state[6], *why = NULL;
  char *text = sub_text(t, &q, &o, state, &why);
  free(why);
  free(rest);
  if (text == NULL || o.n != nt) {
    free(text);
    outs_free(&o);
    return false;
  }

  /* From here it is of this kind: what fails is told. The keys as each
   * side has them, made of one type where they are of two. */
  rpg_buf_t sig = {0}, lside = {0}, rside = {0}, keys = {0}, table = {0};
  char *kx[MAX_KEYS + 1] = {0};
  const char *as[MAX_KEYS + 1];
  bool lcast[MAX_KEYS + 1], rcast[MAX_KEYS + 1];
  for (int k = 0; k < nk && !t->failed; k++) {
    int8_t xt = type_of(t, outer[k]), it = o.types[k];
    int8_t to = xt == it || xt == 0 || it == 0       ? 0
                : is_int(xt) && is_int(it)           ? RAY_I64
                : is_number(xt) && is_number(it)     ? RAY_F64
                : is_text(xt) && is_text(it)         ? RAY_STR
                                                     : -1;
    if (to < 0) {
      unsupported(t, "a subquery tied to the query around it by columns of two types");
      break;
    }
    as[k] = to ? type_symbol(to) : NULL;
    lcast[k] = to && xt != to;
    rcast[k] = to && it != to;
    kx[k] = capture(t, outer[k], it);
    if (kx[k] != NULL) {
      cat(&sig, lcast[k] ? as[k] : "");
      cat(&sig, kx[k]);
      cat(&sig, " ");
    }
  }
  /* the table, run before the query; with two rows for a key, where one
   * value is asked for, it is refused */
  char last[16], name[16] = "";
  snprintf(last, sizeof last, "'_c%d", nt - 1);
  cat(&table, once ? "((fn [_r] (if (> (max (at _r " : "");
  cat(&table, once ? last : "");
  cat(&table, once ? ")) 1) (raise \"[21000] more than one row returned by a subquery used as "
                     "an expression\") _r)) "
                   : "");
  cat(&table, text);
  cat(&table, once ? ")" : "");
  rpg_put_bytes(&table, "", 1);
  free(text);
  if (!t->failed && !table.oom) {
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    emit_sub(t, (char *)table.data);
    memset(&table, 0, sizeof table);
    if (t->out.len < sizeof name)
      memcpy(name, t->out.data, t->out.len);
    rpg_buf_t unused = swap_out(t, saved);
    rpg_buf_free(&unused);
  }
  rpg_buf_free(&table);
  cat(&sig, name);
  cat(&sig, exists || in ? " e" : counted ? " c" : " v");
  rpg_put_bytes(&sig, "", 1);
  joins_t *joins = t->joins;
  int at = 0;
  while (!sig.oom && at < joins->n && strcmp(joins->v[at].sig, (char *)sig.data) != 0)
    at++;
  if (!t->failed && !sig.oom && at == joins->n) {
    char col[40];
    int id = t->ids++;
    cat(&keys, "[");
    cat(&rside, "(select {from: ");
    cat(&rside, name);
    for (int k = 0; k < nk; k++) {
      snprintf(col, sizeof col, "_e%d_%d", id, k);
      cat(&keys, k ? " " : "");
      cat(&keys, col);
      cat(&lside, " ");
      cat(&lside, col);
      cat(&lside, lcast[k] ? ": (as " : ": ");
      cat(&lside, lcast[k] ? as[k] : "");
      cat(&lside, lcast[k] ? " " : "");
      cat(&lside, kx[k]);
      cat(&lside, lcast[k] ? ")" : "");
      cat(&rside, " ");
      cat(&rside, col);
      cat(&rside, rcast[k] ? ": (as " : ": ");
      cat(&rside, rcast[k] ? as[k] : "");
      snprintf(col, sizeof col, rcast[k] ? " _c%d)" : "_c%d", k);
      cat(&rside, col);
    }
    snprintf(col, sizeof col, " _d%d_v: _c%d})", id, nk);
    cat(&rside, col);
    cat(&keys, "]");
    rpg_put_bytes(&keys, "", 1);
    rpg_put_bytes(&lside, "", 1);
    rpg_put_bytes(&rside, "", 1);
    join_t *v = realloc(joins->v, ((size_t)joins->n + 1) * sizeof *v);
    if (v != NULL)
      joins->v = v;
    if (v == NULL || keys.oom || lside.oom || rside.oom) {
      fail(t, RPG_OOM, "out of memory");
    } else {
      v[joins->n++] = (join_t){(char *)sig.data, (char *)keys.data, (char *)lside.data,
                               (char *)rside.data, id};
      memset(&sig, 0, sizeof sig);
      memset(&keys, 0, sizeof keys);
      memset(&lside, 0, sizeof lside);
      memset(&rside, 0, sizeof rside);
    }
  }
  if (sig.oom && !t->failed)
    fail(t, RPG_OOM, "out of memory");
  if (!t->failed) {
    char col[24];
    snprintf(col, sizeof col, "_d%d_v", joins->v[at].id);
    if (exists || in)
      EMIT(t, "(not (nil? ", col, "))");
    else if (counted)
      EMIT(t, "(if (nil? ", col, ") 0 ", col, ")");
    else
      emit(t, col);
  }
  rpg_buf_free(&sig);
  rpg_buf_free(&keys);
  rpg_buf_free(&lside);
  rpg_buf_free(&rside);
  for (int k = 0; k < nk; k++)
    free(kx[k]);
  outs_free(&o);
  return true;
}

/* A subquery in an expression: x IN (SELECT ...), EXISTS (SELECT ...), and
 * (SELECT ...) for its one value. */
static void tr_sublink(tr_t *t, const PgQuery__SubLink *l) {
  const PgQuery__SelectStmt *s = l->subselect->select_stmt;
  bool exists = l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXISTS_SUBLINK;
  bool scalar = l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__EXPR_SUBLINK;
  bool in = l->sub_link_type == PG_QUERY__SUB_LINK_TYPE__ANY_SUBLINK &&
            (l->n_oper_name == 0 || (l->n_oper_name == 1 && string_of(l->oper_name[0]) != NULL &&
                                     strcmp(string_of(l->oper_name[0]), "=") == 0));
  const PgQuery__Node *x = in ? l->testexpr : NULL;
  if ((!exists && !scalar && !in) ||
      (in && (x == NULL || x->node_case == PG_QUERY__NODE__NODE_ROW_EXPR))) {
    unsupported(t, "this subquery");
    return;
  }
  outs_t o = {0};
  char state[6] = "", *why = NULL;
  char *text = sub_text(t, s, &o, state, &why);
  /* a name it does not know may be a column of the query around it */
  bool named = why != NULL && (strcmp(state, RPG_NO_COLUMN) == 0 ||
                               strncmp(why, "missing FROM-clause entry", 25) == 0);
  if (text == NULL && named && exists && (text = decorrelate(t, s, &o, &x)) != NULL) {
    exists = false;
    in = true;
  }
  if (text == NULL && named && !t->failed && t->joins != NULL && t->grp == NULL &&
      tr_joined(t, l)) {
    free(why);
    outs_free(&o);
    return;
  }
  if (text == NULL && why != NULL && !t->failed)
    fail(t, state,
         named ? "%s; a subquery may name a column of the query around it as equal to one "
                 "of its own, in its WHERE"
               : "%s",
         why);
  free(why);
  if (text == NULL || t->failed) {
    free(text);
    outs_free(&o);
    return;
  }
  int8_t type = o.n >= 1 ? o.types[0] : 0;
  if (!exists && o.n != 1) {
    fail(t, RPG_SYNTAX, in ? "subquery has too many columns" : "subquery must return only one column");
  } else if (exists) {
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    EMIT(t, "(> (count ", text, ") 0)");
    end_sub(t, saved);
  } else if (scalar) {
    /* of no rows it is NULL, which is given the type the column has */
    const char *sym = type_symbol(type);
    rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
    EMIT(t, sym ? "(as " : "", sym ? sym : "", sym ? " " : "",
         "((fn [_x] (if (> (count _x) 1) (raise \"[21000] more than one row returned by a "
         "subquery used as an expression\") (first _x))) (at ",
         text, " '_c0))", sym ? ")" : "");
    end_sub(t, saved);
  } else {
    /* text is compared as text, whichever of rayforce's two kinds it is */
    int8_t xt = type_of(t, x);
    bool as_text = is_text(xt) && is_text(type) && xt != type;
    if (xt != 0 && type != 0 && xt != type && !as_text && !(is_number(xt) && is_number(type))) {
      unsupported(t, "IN of a subquery of another type");
    } else {
      emit(t, as_text && xt != RAY_STR ? "(in (as 'STR " : "(in ");
      tr_expr(t, x, type);
      emit(t, as_text && xt != RAY_STR ? ") " : " ");
      rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
      EMIT(t, as_text && type != RAY_STR ? "(as 'STR (at " : "(at ", text, " '_c0)",
           as_text && type != RAY_STR ? ")" : "");
      end_sub(t, saved);
      emit(t, ")");
    }
  }
  free(text);
  outs_free(&o);
}

static void tr_select(tr_t *t, const PgQuery__SelectStmt *s, rpg_sql_t *stmt) {
  outs_t o = {0};
  tr_query(t, s, &o);
  strcpy(stmt->tag, "SELECT");
  stmt->kind = RPG_ROWS;
  stmt->names = o.names;
  stmt->types = o.types;
  stmt->ncols = o.n;
  o.names = NULL;
  o.types = NULL;
  o.n = 0;
  outs_free(&o);
}

/* A name rayforce can bind: a table or a column to create. */
static bool plain_name(tr_t *t, const char *s) {
  if ((isalpha((unsigned char)*s) || *s == '_') &&
      s[strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                  "0123456789_")] == '\0')
    return true;
  return fail(t, RPG_UNSUPPORTED, "the name \"%s\" is not supported", s);
}

static void tr_create(tr_t *t, const PgQuery__CreateStmt *c, rpg_sql_t *stmt) {
  const char *name = c->relation->relname;
  const char *refused =
      c->n_inh_relations                       ? "INHERITS"
      : c->partspec || c->partbound            ? "a partitioned table"
      : c->of_typename                         ? "a typed table"
      : c->n_constraints                       ? "a table constraint"
      : c->n_options                           ? "WITH options"
      : c->relation->relpersistence[0] != 'p'  ? "a temporary or unlogged table"
      : c->n_table_elts == 0                   ? "a table with no columns"
                                               : NULL;
  if (c->n_table_elts > MAX_COLUMNS) {
    fail(t, "54011", "tables can have at most %d columns", MAX_COLUMNS);
    return;
  }
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }
  /* Tables are made in public, and nowhere else. */
  const char *in = c->relation->schemaname;
  if (in != NULL && *in != '\0' && strcmp(in, "public") != 0) {
    if (strcmp(in, "pg_catalog") == 0 || strcmp(in, "information_schema") == 0)
      fail(t, "42501", "permission denied for schema %s", in);
    else
      fail(t, "3F000", "schema \"%s\" does not exist", in);
    return;
  }
  strcpy(stmt->tag, "CREATE TABLE");
  stmt->kind = RPG_DONE;
  stmt->ddl = true;
  for (int i = 0; i < t->schema->ntables; i++) {
    if (t->schema->tables[i].schema != NULL || /* the catalog's own */
        strcmp(t->schema->tables[i].name, name) != 0)
      continue;
    if (c->if_not_exists)
      emit(t, "0");
    else
      fail(t, RPG_DUP_TABLE, "relation \"%s\" already exists", name);
    return;
  }
  if (!plain_name(t, name))
    return;

  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  for (size_t i = 0; i < c->n_table_elts && !t->failed; i++) {
    const PgQuery__ColumnDef *d =
        c->table_elts[i]->node_case == PG_QUERY__NODE__NODE_COLUMN_DEF
            ? c->table_elts[i]->column_def
            : NULL;
    int8_t type = d ? type_named(d->type_name) : 0;
    if (d == NULL)
      unsupported(t, "a table constraint");
    else if (d->n_constraints || d->raw_default || d->identity[0] ||
             d->generated[0] || d->coll_clause)
      fail(t, RPG_UNSUPPORTED,
           "a constraint or default on column \"%s\" is not supported",
           d->colname);
    else if (type == 0)
      fail(t, RPG_UNSUPPORTED, "the type of column \"%s\" is not supported",
           d->colname);
    else if (plain_name(t, d->colname))
      EMIT(t, " (as ", type_symbol(type), " [])");
  }
  rpg_buf_t cols = swap_out(t, saved);

  /* The name may be held by what is no table, a function of rayforce's
   * among them, and is then not to be taken from it. */
  EMIT(t, "(if (in '", name, " (key (env 0))) (raise \"[42710] \\\"", name,
       "\\\" is already a name in rayforce, and not of a table\") ");
  EMIT(t, "(do (set ", name, " (table [");
  for (size_t i = 0; i < c->n_table_elts && !t->failed; i++)
    EMIT(t, i ? " " : "", c->table_elts[i]->column_def->colname);
  emit(t, "] (list");
  emit_buf(t, &cols);
  emit(t, "))) 0))");
}

static void tr_drop(tr_t *t, const PgQuery__DropStmt *d, rpg_sql_t *stmt) {
  if (d->remove_type != PG_QUERY__OBJECT_TYPE__OBJECT_TABLE) {
    unsupported(t, "DROP of anything but a table");
    return;
  }
  strcpy(stmt->tag, "DROP TABLE");
  stmt->kind = RPG_DONE;
  stmt->ddl = true;
  emit(t, "(do");
  for (size_t i = 0; i < d->n_objects && !t->failed; i++) {
    const PgQuery__List *q = d->objects[i]->list;
    const char *name = string_of(q->items[q->n_items - 1]);
    const char *in = q->n_items > 1 ? string_of(q->items[q->n_items - 2]) : NULL;
    /* One of rayforce's tables alone: the catalog's are not to be dropped. */
    bool folded = name_is_folded(name), system = false;
    int ti = -1;
    for (int k = 0; k < t->schema->ntables; k++) {
      const rpg_table_t *tb = &t->schema->tables[k];
      if (tb->schema != NULL) {
        system = system || (strcmp(tb->name, name) == 0 &&
                            strcmp(tb->schema, in ? in : "pg_catalog") == 0);
      } else if (in != NULL && strcmp(in, "public") != 0) {
        continue;
      } else if (strcmp(tb->name, name) == 0) {
        ti = k;
        break;
      } else if (folded && strcasecmp(tb->name, name) == 0) {
        ti = ti == -1 ? k : -2;
      }
    }
    if (ti >= 0)
      EMIT(t, " (del ", t->schema->tables[ti].name, ")");
    else if (ti == -2)
      fail(t, RPG_AMBIGUOUS, "table \"%s\" is ambiguous", name);
    else if (system)
      fail(t, "42501", "permission denied: \"%s\" is a system catalog", name);
    else if (!d->missing_ok)
      fail(t, RPG_NO_TABLE, "table \"%s\" does not exist", name);
  }
  emit(t, " 0)");
}

/* Refuse a constant its column cannot keep, which rayforce would cut to
 * fit. The least value of an integer type is rayforce's NULL of it, as the
 * uuid of all zeros is of a uuid. */
static void check_range(tr_t *t, const rpg_column_t *col, const PgQuery__Node *v) {
  char num[16];
  const char *s = NULL;
  if (v->node_case == PG_QUERY__NODE__NODE_TYPE_CAST)
    v = v->type_cast->arg;
  if (v->node_case != PG_QUERY__NODE__NODE_A_CONST || v->a_const->isnull)
    return;
  switch (v->a_const->val_case) {
  case PG_QUERY__A__CONST__VAL_IVAL:
    snprintf(num, sizeof num, "%d", v->a_const->ival->ival);
    s = num;
    break;
  case PG_QUERY__A__CONST__VAL_FVAL:
    s = v->a_const->fval->fval;
    break;
  case PG_QUERY__A__CONST__VAL_SVAL:
    s = v->a_const->sval->sval;
    break;
  default:
    return;
  }
  const char *name = NULL;
  char *end;
  errno = 0;
  if (col->type == RAY_GUID) {
    if (strlen(s) >= 32 && s[strspn(s, "0-{}")] == '\0')
      name = "uuid";
  } else if (is_float(col->type)) {
    double d = strtod(s, &end);
    if (*s != '\0' && *end == '\0' &&
        /* 0x1.ffffffp+127: half way from the greatest float to the next, were there one */
        (errno == ERANGE ? fabs(d) > 1
                         : col->type == RAY_F32 && d - d == 0 && fabs(d) >= 0x1.ffffffp+127))
      name = col->type == RAY_F32 ? "real" : "double precision";
  } else if (is_int(col->type) && col->type != RAY_U8 && is_whole(s)) {
    long long n = strtoll(s, &end, 10);
    long long max = col->type == RAY_I16 ? INT16_MAX : col->type == RAY_I32 ? INT32_MAX
                                                                           : INT64_MAX;
    if (errno == ERANGE || n > max || n < -max)
      name = col->type == RAY_I16 ? "smallint" : col->type == RAY_I32 ? "integer" : "bigint";
  }
  if (name != NULL)
    fail(t, RPG_OUT_OF_RANGE, "value \"%s\" is out of range for type %s", s, name);
}

/* The text of a string literal, or of one under a cast; NULL for another. */
static const char *string_value(const PgQuery__Node *n) {
  if (n->node_case == PG_QUERY__NODE__NODE_TYPE_CAST)
    n = n->type_cast->arg;
  return is_string_const(n) ? n->a_const->sval->sval : NULL;
}

/* A column of nulls, n long, for the columns an INSERT does not name. */
static void emit_nulls(tr_t *t, const rpg_column_t *col, size_t n) {
  if (col->type == RAY_BOOL || col->type == RAY_U8) {
    fail(t, RPG_UNSUPPORTED, "column \"%s\" cannot hold a NULL", col->name);
    return;
  }
  EMIT(t, " (as ", type_symbol(col->type), " [");
  for (size_t i = 0; i < n; i++) {
    emit(t, i ? " " : "");
    emit(t, col->type == RAY_GUID ? NIL_UUID : is_text(col->type) ? "\"\"" : "0Nl");
  }
  emit(t, "])");
}

static void tr_insert(tr_t *t, const PgQuery__InsertStmt *ins, rpg_sql_t *stmt) {
  const PgQuery__SelectStmt *sel =
      ins->select_stmt && ins->select_stmt->node_case == PG_QUERY__NODE__NODE_SELECT_STMT
          ? ins->select_stmt->select_stmt
          : NULL;
  const char *refused = ins->on_conflict_clause    ? "ON CONFLICT"
                        : ins->with_clause         ? "WITH"
                        : !sel                     ? "INSERT of default values"
                        : sel->n_values_lists == 0 ? "INSERT ... SELECT"
                                                   : NULL;
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }
  if (!use_table(t, ins->relation))
    return;
  const rpg_table_t *tb = t->table;
  for (int c = 0; c < tb->ncols; c++) {
    if (type_symbol(tb->cols[c].type) != NULL)
      continue;
    fail(t, RPG_UNSUPPORTED,
         "INSERT into a table whose column \"%s\" has a type with no PostgreSQL "
         "type is not supported",
         tb->cols[c].name);
    return;
  }

  /* source[c]: which value of a row goes to column c, -1 for none. */
  int *source = malloc(((size_t)tb->ncols + 1) * sizeof *source);
  if (source == NULL) {
    fail(t, RPG_OOM, "out of memory");
    return;
  }
  size_t width = ins->n_cols;
  for (int c = 0; c < tb->ncols; c++)
    source[c] = ins->n_cols ? -1 : c;
  for (size_t i = 0; i < ins->n_cols && !t->failed; i++) {
    const char *name = ins->cols[i]->res_target->name;
    int c = find_name(name, tb->cols, tb->ncols, sizeof(rpg_column_t));
    if (c == -1)
      fail(t, RPG_NO_COLUMN, "column \"%s\" does not exist", name);
    else if (c == -2)
      fail(t, RPG_AMBIGUOUS, "column \"%s\" is ambiguous", name);
    else if (source[c] >= 0)
      fail(t, RPG_DUP_COLUMN, "column \"%s\" specified more than once", name);
    else
      source[c] = (int)i;
  }

  size_t nrows = sel->n_values_lists;
  bool clocks = false; /* a value is the time it is */
  for (size_t r = 0; r < nrows && !t->failed; r++) {
    const PgQuery__List *row = sel->values_lists[r]->list;
    if (ins->n_cols == 0 && r == 0)
      width = row->n_items;
    if (row->n_items != width || width > (size_t)tb->ncols)
      fail(t, RPG_SYNTAX, row->n_items > width || width > (size_t)tb->ncols
                              ? "INSERT has more expressions than target columns"
                              : "INSERT has more target columns than expressions");
    for (size_t i = 0; i < row->n_items && !t->failed; i++) {
      const PgQuery__Node *v = uncast(row->items[i]);
      if (is_clock(v) && ins->n_returning_list > 0)
        /* what is returned is the values written out again, and the
         * time would be another by then */
        unsupported(t, "RETURNING where a value is the time it is");
      else if (is_clock(v))
        clocks = true;
      else if (v->node_case != PG_QUERY__NODE__NODE_A_CONST &&
               v->node_case != PG_QUERY__NODE__NODE_PARAM_REF)
        unsupported(t, "INSERT of a value that is neither a constant nor the time it is");
    }
  }

  EMIT(t, "(do (insert '", tb->name, " (list");
  size_t *at = calloc((size_t)tb->ncols + 1, sizeof *at); /* where each column's values begin */
  for (int c = 0; c < tb->ncols && !t->failed && at != NULL; c++) {
    const rpg_column_t *col = &tb->cols[c];
    at[c] = t->out.len;
    if (source[c] < 0 || (size_t)source[c] >= width) {
      emit_nulls(t, col, nrows);
      continue;
    }
    /* a vector is written of constants alone: where one of the column's
     * values is the time it is, they are a list, made the vector */
    bool listed = col->type == RAY_TIMESPAN; /* nor is there an interval to write in one */
    for (size_t r = 0; clocks && r < nrows && !t->failed; r++) {
      if (!is_clock(uncast(sel->values_lists[r]->list->items[source[c]])))
        continue;
      listed = true;
      if (col->type != RAY_DATE && col->type != RAY_TIME && col->type != RAY_TIMESTAMP)
        fail(t, "42804", "column \"%s\" is of a type that holds no date or time", col->name);
    }
    EMIT(t, " (as ", type_symbol(col->type), listed ? " (list " : " [");
    for (size_t r = 0; r < nrows && !t->failed; r++) {
      const PgQuery__Node *v = uncast(sel->values_lists[r]->list->items[source[c]]);
      const char *text;
      bool null = v->node_case == PG_QUERY__NODE__NODE_A_CONST && v->a_const->isnull;
      emit(t, r ? " " : "");
      if (null && (col->type == RAY_BOOL || col->type == RAY_U8))
        fail(t, RPG_UNSUPPORTED, "column \"%s\" cannot hold a NULL", col->name);
      else if (null)
        /* a vector literal takes a null of its elements' own kind */
        emit(t, is_text(col->type)           ? "\"\""
                : col->type == RAY_GUID      ? NIL_UUID
                : is_float(col->type)        ? "0Nf"
                : col->type == RAY_DATE      ? "0Nd"
                : col->type == RAY_TIME      ? "0Nt"
                : col->type == RAY_TIMESTAMP ? "0Np"
                : col->type == RAY_TIMESPAN  ? "0Nn"
                                             : "0Nl");
      else if (check_range(t, col, v), t->failed)
        ;
      else if (col->type == RAY_GUID && (text = string_value(v)) != NULL)
        emit_string(t, text); /* the vector is cast as a whole */
      else if (is_int(col->type) && v->node_case == PG_QUERY__NODE__NODE_A_CONST &&
               v->a_const->val_case == PG_QUERY__A__CONST__VAL_FVAL &&
               !is_whole(v->a_const->fval->fval)) {
        /* a fraction is rounded as a cast rounds it, to the even neighbour
         * from one half; the vector's cast would cut it off */
        double d = rint(strtod(v->a_const->fval->fval, NULL));
        double max = col->type == RAY_I16 ? INT16_MAX : col->type == RAY_I32 ? INT32_MAX
                                                                           : 0x1p63;
        char whole[32];
        snprintf(whole, sizeof whole, "%.0f", d);
        if (!(fabs(d) <= max) || (col->type == RAY_I64 && fabs(d) >= max))
          fail(t, RPG_OUT_OF_RANGE, "value \"%s\" is out of range for type %s",
               v->a_const->fval->fval,
               col->type == RAY_I16 ? "smallint" : col->type == RAY_I32 ? "integer" : "bigint");
        else
          emit(t, whole);
      } else
        tr_expr(t, v, col->type);
    }
    emit(t, listed ? "))" : "])");
  }
  if (at == NULL) {
    fail(t, RPG_OOM, "out of memory");
  } else if (ins->n_returning_list == 0) {
    emit(t, ")) 0)");
    snprintf(stmt->tag, sizeof stmt->tag, "INSERT 0 %zu", nrows);
    stmt->kind = RPG_DONE;
  } else if (!t->failed) {
    /* RETURNING: the rows as they were written, which are at hand. */
    at[tb->ncols] = t->out.len;
    rpg_buf_t names = {0}, values = {0};
    int8_t *types = malloc((size_t)tb->ncols * (ins->n_returning_list + 1));
    for (size_t i = 0; i < ins->n_returning_list && !t->failed && types != NULL; i++) {
      const PgQuery__ResTarget *rt = ins->returning_list[i]->res_target;
      const PgQuery__ColumnRef *ref =
          rt->val->node_case == PG_QUERY__NODE__NODE_COLUMN_REF ? rt->val->column_ref : NULL;
      const char *name = ref != NULL && ref->n_fields > 0 ? string_of(ref->fields[ref->n_fields - 1])
                                                         : NULL;
      bool star = ref != NULL && ref->n_fields > 0 &&
                  ref->fields[ref->n_fields - 1]->node_case == PG_QUERY__NODE__NODE_A_STAR;
      int c = star ? 0 : name ? find_name(name, tb->cols, tb->ncols, sizeof(rpg_column_t)) : -1;
      if (ref == NULL) {
        unsupported(t, "RETURNING of what is not a column of the table");
        break;
      }
      if (c < 0) {
        fail(t, RPG_NO_COLUMN, "column \"%s\" does not exist", name);
        break;
      }
      for (int last = star ? tb->ncols - 1 : c; c <= last && !t->failed; c++) {
        const char *label = !star && rt->name != NULL && *rt->name != '\0' ? rt->name : tb->cols[c].name;
        if (!plain_name(t, label) || !push(&stmt->names, &stmt->ncols, strdup(label))) {
          if (!t->failed)
            fail(t, RPG_OOM, "out of memory");
          break;
        }
        types[stmt->ncols - 1] = tb->cols[c].type;
        if (names.len > 0)
          rpg_put_bytes(&names, " ", 1);
        rpg_put_bytes(&names, label, strlen(label));
        rpg_put_bytes(&values, t->out.data + at[c], at[c + 1] - at[c]);
      }
    }
    emit(t, ")) (table [");
    emit_buf(t, &names);
    emit(t, "] (list");
    emit_buf(t, &values);
    emit(t, ")))");
    if (types == NULL)
      fail(t, RPG_OOM, "out of memory");
    stmt->types = types;
    strcpy(stmt->tag, "INSERT 0");
    stmt->kind = RPG_ROWS;
  }
  free(at);
  free(source);
}

/* UPDATE and DELETE answer how many rows they changed: counted first, by
 * the same WHERE. `change` is the statement, `where` its WHERE clause as
 * written into it, or empty. The count is the first of a list whose second
 * is the change, and not a variable the change is written under: a column
 * or a table of the variable's name would be taken for it. */
static void emit_counted(tr_t *t, rpg_buf_t *change, rpg_buf_t *where) {
  emit(t, "(first (list (count ");
  if (where->len > 0) {
    EMIT(t, "(select {from: ", t->table->name);
    emit_buf(t, where);
    emit(t, "})) ");
  } else {
    EMIT(t, t->table->name, ") ");
  }
  emit_buf(t, change);
  emit(t, "))");
  rpg_buf_free(where);
}

static void tr_where(tr_t *t, const PgQuery__Node *where, rpg_buf_t *out) {
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  if (where != NULL) {
    emit(t, " where: ");
    tr_expr(t, where, RAY_BOOL);
  }
  *out = swap_out(t, saved);
}

/* RETURNING of an UPDATE or a DELETE: SELECT <list> FROM <table> WHERE
 * <where>, into `rows`, with the result described in `stmt`. */
static void returning(tr_t *t, PgQuery__Node **list, size_t n, PgQuery__RangeVar *rel,
                      PgQuery__Node *where, rpg_sql_t *stmt, rpg_buf_t *rows) {
  PgQuery__Node from = PG_QUERY__NODE__INIT;
  PgQuery__Node *froms[] = {&from};
  PgQuery__SelectStmt sel = PG_QUERY__SELECT_STMT__INIT;
  from.node_case = PG_QUERY__NODE__NODE_RANGE_VAR;
  from.range_var = rel;
  sel.op = PG_QUERY__SET_OPERATION__SETOP_NONE;
  sel.target_list = list;
  sel.n_target_list = n;
  sel.from_clause = froms;
  sel.n_from_clause = 1;
  sel.where_clause = where;
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  tr_select(t, &sel, stmt);
  *rows = swap_out(t, saved);
}

/* Whether the text of a WHERE clause has the column's name in it: by the
 * letters, so a string that has them counts too. */
static bool mentions(const rpg_buf_t *where, const char *name) {
  size_t n = strlen(name);
  for (size_t i = 0; i + n <= where->len; i++)
    if (memcmp(where->data + i, name, n) == 0 &&
        (i == 0 || !(isalnum(where->data[i - 1]) || where->data[i - 1] == '_')) &&
        (i + n == where->len || !(isalnum(where->data[i + n]) || where->data[i + n] == '_')))
      return true;
  return false;
}

static void tr_update(tr_t *t, const PgQuery__UpdateStmt *u, rpg_sql_t *stmt) {
  const char *refused = u->n_from_clause      ? "UPDATE ... FROM"
                        : u->with_clause      ? "WITH"
                                              : NULL;
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }
  if (!use_table(t, u->relation))
    return;

  rpg_buf_t where, change;
  tr_where(t, u->where_clause, &where);
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  emit(t, "(update {");
  for (size_t i = 0; i < u->n_target_list && !t->failed; i++) {
    const PgQuery__ResTarget *r = u->target_list[i]->res_target;
    int c = find_name(r->name, t->table->cols, t->table->ncols, sizeof(rpg_column_t));
    if (r->n_indirection > 0)
      unsupported(t, "assignment to a part of a column");
    else if (c == -1)
      fail(t, RPG_NO_COLUMN, "column \"%s\" does not exist", r->name);
    else if (c == -2)
      fail(t, RPG_AMBIGUOUS, "column \"%s\" is ambiguous", r->name);
    else if (r->val->node_case == PG_QUERY__NODE__NODE_SET_TO_DEFAULT)
      unsupported(t, "DEFAULT");
    else if (strcmp(t->table->cols[c].name, "from") == 0 ||
             strcmp(t->table->cols[c].name, "where") == 0 ||
             strcmp(t->table->cols[c].name, "by") == 0)
      /* rayforce's update reads these as its own, not as a column to set */
      fail(t, RPG_UNSUPPORTED, "UPDATE of a column named \"%s\" is not supported",
           t->table->cols[c].name);
    else if (u->n_returning_list > 0 && mentions(&where, t->table->cols[c].name))
      /* the rows are read back by the WHERE, which must find them again */
      unsupported(t, "UPDATE ... RETURNING that sets a column of its WHERE");
    else {
      EMIT(t, t->table->cols[c].name, ": ");
      check_range(t, &t->table->cols[c], r->val);
      tr_convert(t, r->val, t->table->cols[c].type);
      emit(t, " ");
    }
  }
  EMIT(t, "from: '", t->table->name);
  rpg_put_bytes(&t->out, where.data, where.len);
  emit(t, "})");
  change = swap_out(t, saved);
  if (u->n_returning_list > 0 && !t->failed) {
    /* the rows after the change, found by the same WHERE */
    rpg_buf_t rows;
    returning(t, u->returning_list, u->n_returning_list, u->relation, u->where_clause, stmt, &rows);
    emit(t, "(do ");
    emit_buf(t, &change);
    emit(t, " ");
    emit_buf(t, &rows);
    emit(t, ")");
    rpg_buf_free(&where);
    strcpy(stmt->tag, "UPDATE");
    return;
  }
  emit_counted(t, &change, &where);
  strcpy(stmt->tag, "UPDATE");
  stmt->kind = RPG_COUNT;
}

static void tr_delete(tr_t *t, const PgQuery__DeleteStmt *d, rpg_sql_t *stmt) {
  const char *refused = d->n_using_clause     ? "DELETE ... USING"
                        : d->with_clause      ? "WITH"
                                              : NULL;
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }
  if (!use_table(t, d->relation))
    return;

  rpg_buf_t where, change;
  tr_where(t, d->where_clause, &where);
  rpg_buf_t saved = swap_out(t, (rpg_buf_t){0});
  if (where.len > 0) {
    EMIT(t, "(delete {from: '", t->table->name);
    rpg_put_bytes(&t->out, where.data, where.len);
    emit(t, "})");
  } else {
    /* rayforce's delete wants a where: an emptied copy does the same. */
    EMIT(t, "(set ", t->table->name, " (take ", t->table->name, " 0))");
  }
  change = swap_out(t, saved);
  if (d->n_returning_list > 0 && !t->failed) {
    /* the rows as they were, read before they go */
    rpg_buf_t rows;
    returning(t, d->returning_list, d->n_returning_list, d->relation, d->where_clause, stmt, &rows);
    emit(t, "(first (list ");
    emit_buf(t, &rows);
    emit(t, " ");
    emit_buf(t, &change);
    emit(t, "))");
    rpg_buf_free(&where);
    strcpy(stmt->tag, "DELETE");
    return;
  }
  emit_counted(t, &change, &where);
  strcpy(stmt->tag, "DELETE");
  stmt->kind = RPG_COUNT;
}

/* An isolation level is taken when it is READ COMMITTED, which is what a
 * client has, or READ UNCOMMITTED, which PostgreSQL takes for it. Above it,
 * a statement that sees what the one before it did not is not isolated as
 * asked, so REPEATABLE READ and SERIALIZABLE are refused wherever they are
 * asked for: in BEGIN, SET TRANSACTION, SET SESSION CHARACTERISTICS and
 * SET transaction_isolation. Whether `level` was refused. */
static bool isolation_refused(tr_t *t, const char *level) {
  if (strcasecmp(level, "read committed") == 0 || strcasecmp(level, "read uncommitted") == 0)
    return false;
  if (strcasecmp(level, "serializable") == 0)
    unsupported(t, "the isolation level SERIALIZABLE");
  else if (strcasecmp(level, "repeatable read") == 0)
    unsupported(t, "the isolation level REPEATABLE READ");
  else
    fail(t, "22023", "invalid value for parameter \"transaction_isolation\": \"%s\"", level);
  return true;
}

/* The level an option of a transaction asks for, or NULL when it asks for
 * none. */
static const char *isolation_of(const PgQuery__Node *n) {
  const PgQuery__DefElem *d =
      n != NULL && n->node_case == PG_QUERY__NODE__NODE_DEF_ELEM ? n->def_elem : NULL;
  const PgQuery__AConst *c =
      d != NULL && d->arg != NULL && d->arg->node_case == PG_QUERY__NODE__NODE_A_CONST
          ? d->arg->a_const
          : NULL;
  return c != NULL && strcmp(d->defname, "transaction_isolation") == 0 &&
                 c->val_case == PG_QUERY__A__CONST__VAL_SVAL
             ? c->sval->sval
             : NULL;
}

/* SET and RESET: there is nothing to set, so one is taken when it changes
 * nothing in what is answered, and refused when it asks for anything else.
 * A setting is taken to the value it has; these have no say in an answer. */
static void tr_set(tr_t *t, const PgQuery__VariableSetStmt *v, rpg_sql_t *stmt) {
  static const char *const idle[] = {"application_name", "extra_float_digits",
                                     "client_min_messages"};
  static const char *const also[][2] = {{"client_encoding", "UTF-8"},
                                        {"client_encoding", "UNICODE"},
                                        {"DateStyle", "ISO"},
                                        {"search_path", "public"}};
  bool reset = v->kind == PG_QUERY__VARIABLE_SET_KIND__VAR_RESET ||
               v->kind == PG_QUERY__VARIABLE_SET_KIND__VAR_SET_DEFAULT;
  bool fine = v->kind == PG_QUERY__VARIABLE_SET_KIND__VAR_RESET_ALL;
  char value[128] = "";
  if (v->kind == PG_QUERY__VARIABLE_SET_KIND__VAR_SET_MULTI) {
    /* An isolation level, taken as BEGIN takes it: each one given is looked
     * at, and nothing else may be set. */
    fine = v->n_args > 0;
    for (size_t i = 0; i < v->n_args && fine; i++)
      fine = isolation_of(v->args[i]) != NULL;
    if (!fine) {
      unsupported(t, "this SET form");
      return;
    }
    for (size_t i = 0; i < v->n_args; i++)
      if (isolation_refused(t, isolation_of(v->args[i])))
        return;
  }
  if (!reset && !fine && v->kind != PG_QUERY__VARIABLE_SET_KIND__VAR_SET_VALUE) {
    unsupported(t, "this SET form");
    return;
  }
  for (size_t i = 0; i < sizeof idle / sizeof *idle && !fine; i++)
    fine = strcasecmp(v->name, idle[i]) == 0;
  for (size_t i = 0; i < v->n_args && !fine; i++) {
    const PgQuery__Node *n = uncast(v->args[i]);
    const PgQuery__AConst *c = n->node_case == PG_QUERY__NODE__NODE_A_CONST ? n->a_const : NULL;
    size_t len = strlen(value);
    if (c != NULL && c->val_case == PG_QUERY__A__CONST__VAL_SVAL)
      snprintf(value + len, sizeof value - len, "%s%s", i ? ", " : "", c->sval->sval);
    else if (c != NULL && c->val_case == PG_QUERY__A__CONST__VAL_IVAL)
      snprintf(value + len, sizeof value - len, "%s%d", i ? ", " : "", c->ival->ival);
    else
      value[0] = '\0', i = v->n_args;
  }
  if (!fine && !reset && (strcasecmp(v->name, "transaction_isolation") == 0 ||
                          strcasecmp(v->name, "default_transaction_isolation") == 0)) {
    /* the level by its setting's name, taken as SET TRANSACTION takes it */
    if (isolation_refused(t, value))
      return;
    fine = true;
  }
  const char *now = fine ? NULL : setting(v->name);
  fine = fine || (now != NULL && (reset || strcasecmp(now, value) == 0));
  for (size_t i = 0; i < sizeof also / sizeof *also && !fine && now != NULL; i++)
    fine = strcasecmp(v->name, also[i][0]) == 0 && strcasecmp(value, also[i][1]) == 0;
  if (!fine && now != NULL) {
    fail(t, RPG_UNSUPPORTED, "%s cannot be set to anything but %s", v->name, now);
  } else if (!fine) {
    fail(t, "42704", "unrecognized configuration parameter \"%s\"", v->name);
  } else {
    emit(t, "0");
    strcpy(stmt->tag, v->kind == PG_QUERY__VARIABLE_SET_KIND__VAR_RESET ||
                              v->kind == PG_QUERY__VARIABLE_SET_KIND__VAR_RESET_ALL
                          ? "RESET"
                          : "SET");
    stmt->kind = RPG_DONE;
  }
}

/* Whether `sql` may be deeper than the stack is: the parser, which follows
 * a statement down on the stack as this translator does, has no limit of
 * its own. An expression is no deeper than it has tokens, so a run of more
 * than MAX_RUN of them with no comma or semicolon between is too long:
 * counted inside each pair of brackets apart, a bracketed part for one
 * token, since a comma in f(a, b) ends no run of what stands around it.
 * Brackets go MAX_NESTING deep, and a statement has MAX_SETOPS set
 * operations, which nest though commas stand between them. */
static bool too_long_a_run(const char *sql) {
  PgQueryScanResult scanned = pg_query_scan(sql);
  PgQuery__ScanResult *scan =
      scanned.error == NULL
          ? pg_query__scan_result__unpack(NULL, scanned.pbuf.len,
                                          (const uint8_t *)scanned.pbuf.data)
          : NULL;
  size_t run[MAX_NESTING + 1] = {0}, setops = 0;
  int depth = 0;
  bool too = false;
  for (size_t i = 0; scan != NULL && i < scan->n_tokens && !too; i++) {
    int k = scan->tokens[i]->token;
    if (k == PG_QUERY__TOKEN__ASCII_40 || k == PG_QUERY__TOKEN__ASCII_91) {
      too = ++run[depth] > MAX_RUN || ++depth > MAX_NESTING;
      if (!too)
        run[depth] = 0;
    } else if (k == PG_QUERY__TOKEN__ASCII_41 || k == PG_QUERY__TOKEN__ASCII_93) {
      depth -= depth > 0;
    } else if (k == PG_QUERY__TOKEN__ASCII_44) {
      run[depth] = 0;
    } else if (k == PG_QUERY__TOKEN__ASCII_59 && depth == 0) {
      run[0] = setops = 0;
    } else {
      setops += k == PG_QUERY__TOKEN__UNION || k == PG_QUERY__TOKEN__INTERSECT ||
                k == PG_QUERY__TOKEN__EXCEPT;
      too = ++run[depth] > MAX_RUN || setops > MAX_SETOPS;
    }
  }
  if (scan != NULL)
    pg_query__scan_result__free_unpacked(scan, NULL);
  pg_query_free_scan_result(scanned);
  return too;
}

struct rpg_parsed {
  PgQueryProtobufParseResult parsed;
  PgQuery__ParseResult *tree;
};

rpg_parsed_t *rpg_sql_parse(const char *sql, rpg_sql_t *out) {
  memset(out, 0, sizeof *out);
  tr_t t = {.res = out};
  rpg_parsed_t *p = calloc(1, sizeof *p);
  if (p == NULL) {
    fail(&t, RPG_OOM, "out of memory");
    return NULL;
  }
  if (too_long_a_run(sql)) {
    fail(&t, "54001",
         "a statement of more than %d tokens with no comma between, of brackets more "
         "than %d deep, or of more than %d set operations is not supported",
         MAX_RUN, MAX_NESTING, MAX_SETOPS);
    free(p);
    return NULL;
  }
  p->parsed = pg_query_parse_protobuf(sql);
  if (p->parsed.error != NULL) {
    fail(&t, RPG_SYNTAX, "%s", p->parsed.error->message);
  } else {
    p->tree = pg_query__parse_result__unpack(NULL, p->parsed.parse_tree.len,
                                             (const uint8_t *)p->parsed.parse_tree.data);
    if (p->tree == NULL)
      fail(&t, RPG_OOM, "out of memory");
  }
  if (p->tree == NULL) {
    rpg_sql_parsed_free(p);
    return NULL;
  }
  return p;
}

int rpg_sql_count(const rpg_parsed_t *p) {
  return (int)p->tree->n_stmts;
}

void rpg_sql_parsed_free(rpg_parsed_t *p) {
  if (p == NULL)
    return;
  if (p->tree != NULL)
    pg_query__parse_result__free_unpacked(p->tree, NULL);
  pg_query_free_protobuf_parse_result(p->parsed);
  free(p);
}

/* BEGIN, COMMIT and ROLLBACK: there is nothing for rayforce to evaluate,
 * which has no transactions. The host keeps what the client is told of its
 * transaction; here the statement is named, and what cannot be kept at all
 * is refused: a level of isolation above READ COMMITTED, which a statement
 * that sees what the one before it did not is not, a savepoint, a
 * transaction of two phases. */
static void tr_transaction(tr_t *t, const PgQuery__TransactionStmt *s, rpg_sql_t *out) {
  switch (s->kind) {
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_BEGIN:
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_START:
    out->kind = RPG_BEGIN;
    strcpy(out->tag, s->kind == PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_BEGIN
                         ? "BEGIN"
                         : "START TRANSACTION");
    break;
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_COMMIT:
    out->kind = RPG_COMMIT;
    strcpy(out->tag, "COMMIT");
    break;
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_ROLLBACK:
    out->kind = RPG_ROLLBACK;
    strcpy(out->tag, "ROLLBACK");
    break;
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_SAVEPOINT:
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_RELEASE:
  case PG_QUERY__TRANSACTION_STMT_KIND__TRANS_STMT_ROLLBACK_TO:
    unsupported(t, "a savepoint");
    return;
  default:
    unsupported(t, "a prepared transaction");
    return;
  }
  if (s->chain) {
    unsupported(t, "AND CHAIN");
    return;
  }
  for (size_t i = 0; i < s->n_options; i++) {
    const PgQuery__DefElem *d = s->options[i]->node_case == PG_QUERY__NODE__NODE_DEF_ELEM
                                    ? s->options[i]->def_elem
                                    : NULL;
    const PgQuery__AConst *c =
        d != NULL && d->arg != NULL && d->arg->node_case == PG_QUERY__NODE__NODE_A_CONST
            ? d->arg->a_const
            : NULL;
    if (c == NULL)
      continue;
    const char *level = isolation_of(s->options[i]);
    if (level != NULL && isolation_refused(t, level))
      return;
    if (strcmp(d->defname, "transaction_read_only") == 0)
      out->read_only = c->val_case == PG_QUERY__A__CONST__VAL_IVAL && c->ival->ival != 0;
  }
  emit(t, "0");
}

static bool translate_at(const rpg_parsed_t *p, int at, const rpg_schema_t *schema,
                         rpg_sql_t *out, bool describe) {
  memset(out, 0, sizeof *out);
  subs_t subs = {0};
  subtype_t *subtypes = NULL;
  int nsubtypes = 0;
  tr_t t = {.schema = schema, .res = out, .describe = describe, .subs = &subs,
            .subtypes = &subtypes, .nsubtypes = &nsubtypes};
  const PgQuery__ParseResult *tree = p->tree;

  if (at < (int)tree->n_stmts) {
    const PgQuery__Node *stmt = tree->stmts[at]->stmt;
    switch (stmt->node_case) {
    case PG_QUERY__NODE__NODE_SELECT_STMT:
      tr_select(&t, stmt->select_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_CREATE_STMT:
      tr_create(&t, stmt->create_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_DROP_STMT:
      tr_drop(&t, stmt->drop_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_INSERT_STMT:
      tr_insert(&t, stmt->insert_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_UPDATE_STMT:
      tr_update(&t, stmt->update_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_DELETE_STMT:
      tr_delete(&t, stmt->delete_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_DEALLOCATE_STMT: {
      const char *name = stmt->deallocate_stmt->name;
      bool all = stmt->deallocate_stmt->isall || name == NULL || *name == '\0';
      strcpy(out->tag, all ? "DEALLOCATE ALL" : "DEALLOCATE");
      out->kind = RPG_DEALLOCATE;
      emit(&t, "0");
      if (!all && !push(&out->names, &out->ncols, strdup(name)))
        fail(&t, RPG_OOM, "out of memory");
      break;
    }
    case PG_QUERY__NODE__NODE_DISCARD_STMT: {
      /* What a pool sends to make a connection new again. Of a session
       * there is nothing here but its prepared statements, which ALL
       * forgets; plans, sequences and temporary tables there are none. */
      static const char *const tags[] = {"DISCARD ALL", "DISCARD PLANS", "DISCARD SEQUENCES",
                                         "DISCARD TEMP"};
      int which = (int)stmt->discard_stmt->target - PG_QUERY__DISCARD_MODE__DISCARD_ALL;
      if (which < 0 || which > 3) {
        unsupported(&t, "this DISCARD");
        break;
      }
      strcpy(out->tag, tags[which]);
      out->kind = which == 0 ? RPG_DEALLOCATE : RPG_DONE;
      emit(&t, "0");
      break;
    }
    case PG_QUERY__NODE__NODE_VARIABLE_SHOW_STMT: {
      const char *name = stmt->variable_show_stmt->name;
      const char *value = setting(name);
      int8_t *types = malloc(sizeof *types);
      if (value == NULL) {
        fail(&t, "42704", "unrecognized configuration parameter \"%s\"", name);
      } else if (types == NULL || !push(&out->names, &out->ncols, strdup(name))) {
        fail(&t, RPG_OOM, "out of memory");
      } else {
        emit(&t, "(table [_c0] (list (as 'STR [");
        emit_string(&t, value);
        emit(&t, "])))");
        types[0] = RAY_STR;
        out->types = types;
        types = NULL;
        out->kind = RPG_ROWS;
        strcpy(out->tag, "SHOW");
      }
      free(types);
      break;
    }
    case PG_QUERY__NODE__NODE_VARIABLE_SET_STMT:
      tr_set(&t, stmt->variable_set_stmt, out);
      break;
    case PG_QUERY__NODE__NODE_TRANSACTION_STMT:
      tr_transaction(&t, stmt->transaction_stmt, out);
      break;
    default:
      unsupported(&t, node_name(stmt));
    }
    rpg_put_bytes(&t.out, "", 1);
    if (subs.n > 0 && !t.failed && !t.out.oom) {
      /* the subqueries of its expressions are run before the statement */
      rpg_buf_t body = swap_out(&t, (rpg_buf_t){0});
      emit_with_subs(&t, (char *)body.data, &subs);
      rpg_put_bytes(&t.out, "", 1);
      rpg_buf_free(&body);
    }
    if (!t.failed && !t.out.oom && strstr((char *)t.out.data, "_clk") != NULL) {
      rpg_buf_t body = swap_out(&t, (rpg_buf_t){0});
      EMIT(&t, "((fn [_clk] ", (char *)body.data, ") (.time.utc))");
      rpg_put_bytes(&t.out, "", 1);
      rpg_buf_free(&body);
    }
    if (t.out.oom)
      fail(&t, RPG_OOM, "out of memory");
    if (!t.failed) {
      out->rayfall = (char *)t.out.data;
      memset(&t.out, 0, sizeof t.out);
    }
    if ((int)tree->n_stmts > at + 1)
      out->next = (size_t)tree->stmts[at + 1]->stmt_location;
  }

  rpg_buf_free(&t.out);
  scope_free(&t);
  free(t.ctes);
  subs_free(&subs);
  free(subtypes);
  return !t.failed;
}

bool rpg_sql_translate_at(const rpg_parsed_t *p, int at, const rpg_schema_t *schema,
                          rpg_sql_t *out) {
  return translate_at(p, at, schema, out, false);
}

static bool translate(const char *sql, const rpg_schema_t *schema,
                      rpg_sql_t *out, bool describe) {
  rpg_parsed_t *p = rpg_sql_parse(sql, out);
  if (p == NULL)
    return false;
  bool ok = translate_at(p, 0, schema, out, describe);
  rpg_sql_parsed_free(p);
  return ok;
}

bool rpg_sql_translate(const char *sql, const rpg_schema_t *schema,
                       rpg_sql_t *out) {
  return translate(sql, schema, out, false);
}

bool rpg_sql_describe(const char *sql, const rpg_schema_t *schema,
                      rpg_sql_t *out) {
  return translate(sql, schema, out, true);
}

static bool bind_fail(rpg_sql_t *out, const char *sqlstate, const char *fmt,
                      int n) {
  char msg[96];
  snprintf(msg, sizeof msg, fmt, n);
  memcpy(out->sqlstate, sqlstate, 6);
  out->error = strdup(msg);
  return false;
}

/* A parameter's value as a literal the translator reads in its type. */
static bool put_literal(rpg_buf_t *b, const rpg_param_t *p) {
  const char *s = p->text;
  if (s == NULL) {
    rpg_put_bytes(b, " NULL ", 6);
    return true;
  }
  bool number = is_int(p->type) || is_float(p->type);
  if (number) {
    /* Bare when it is a plain number; "NaN" and the like stay quoted. */
    const char *d = s + (*s == '-');
    size_t n = strspn(d, is_int(p->type) ? "0123456789" : "0123456789.eE+-");
    char *end;
    number = *d >= '0' && *d <= '9' && d[n] == '\0';
    /* one number: "1-1" is of the same letters, and would be worked out */
    number = number && (strtod(s, &end), *end == '\0');
  }
  if (number || (p->type == RAY_BOOL && (strcmp(s, "true") == 0 ||
                                         strcmp(s, "false") == 0))) {
    rpg_put_bytes(b, " ", 1);
    rpg_put_bytes(b, s, strlen(s));
    rpg_put_bytes(b, " ", 1);
    return true;
  }
  if (p->type == RAY_BOOL && (strcmp(s, "t") == 0 || strcmp(s, "f") == 0)) {
    rpg_put_cstr(b, *s == 't' ? " true " : " false ");
    b->len--;
    return true;
  }
  rpg_put_bytes(b, " '", 2);
  for (; *s; s++)
    rpg_put_bytes(b, *s == '\'' ? "''" : s, *s == '\'' ? 2 : 1);
  rpg_put_bytes(b, "' ", 2);
  return true;
}

char *rpg_sql_bind(const char *sql, const rpg_param_t *params, int nparams,
                   rpg_sql_t *out) {
  memset(out, 0, sizeof *out);
  PgQueryScanResult scanned = pg_query_scan(sql);
  PgQuery__ScanResult *scan = NULL;
  rpg_buf_t b = {0};
  bool ok = true;
  if (scanned.error != NULL) {
    memcpy(out->sqlstate, RPG_SYNTAX, 6);
    out->error = strdup(scanned.error->message);
    ok = false;
  } else {
    scan = pg_query__scan_result__unpack(NULL, scanned.pbuf.len,
                                         (const uint8_t *)scanned.pbuf.data);
    if (scan == NULL)
      ok = bind_fail(out, RPG_OOM, "out of memory", 0);
  }

  size_t at = 0;
  for (size_t i = 0; ok && i < scan->n_tokens; i++) {
    const PgQuery__ScanToken *k = scan->tokens[i];
    if (k->token != PG_QUERY__TOKEN__PARAM)
      continue;
    int n = atoi(sql + k->start + 1);
    if (n < 1 || n > nparams) {
      ok = bind_fail(out, RPG_NO_PARAM, "there is no parameter $%d", n);
      break;
    }
    rpg_put_bytes(&b, sql + at, (size_t)k->start - at);
    put_literal(&b, &params[n - 1]);
    at = (size_t)k->end;
  }
  if (ok) {
    rpg_put_cstr(&b, sql + at);
    if (b.oom)
      ok = bind_fail(out, RPG_OOM, "out of memory", 0);
  }

  if (scan != NULL)
    pg_query__scan_result__free_unpacked(scan, NULL);
  pg_query_free_scan_result(scanned);
  if (!ok) {
    rpg_buf_free(&b);
    return NULL;
  }
  return (char *)b.data;
}

void rpg_sql_free(rpg_sql_t *out) {
  free(out->types);
  free(out->ptypes);
  free_strings(out->names, out->ncols);
  free(out->rayfall);
  free(out->error);
  memset(out, 0, sizeof *out);
}
