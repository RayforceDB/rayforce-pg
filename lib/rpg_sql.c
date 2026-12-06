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
#define RPG_GROUPING "42803"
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

typedef struct {
  const rpg_schema_t *schema;
  const rpg_table_t *table; /* the FROM table */
  const char *alias;        /* its alias, or NULL */
  group_t *grp;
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

static const rpg_column_t *find_column(tr_t *t, const char *name) {
  int i = find_name(name, t->table->cols, t->table->ncols, sizeof(rpg_column_t));
  if (i == -1)
    fail(t, RPG_NO_COLUMN, "column \"%s\" does not exist", name);
  else if (i == -2)
    fail(t, RPG_AMBIGUOUS, "column reference \"%s\" is ambiguous", name);
  return i < 0 ? NULL : &t->table->cols[i];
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
static const rpg_column_t *column_of(tr_t *t, const PgQuery__ColumnRef *c) {
  const char *col = c->n_fields ? string_of(c->fields[c->n_fields - 1]) : NULL;
  if (col == NULL || c->n_fields > 2) {
    unsupported(t, "this column reference");
    return NULL;
  }
  if (c->n_fields == 2) {
    const char *q = string_of(c->fields[0]);
    const char *want = t->alias ? t->alias : t->table->name;
    if (q == NULL || (strcmp(q, want) != 0 &&
                      !(name_is_folded(q) && strcasecmp(q, want) == 0))) {
      fail(t, RPG_NO_TABLE, "missing FROM-clause entry for table \"%s\"",
           q ? q : "");
      return NULL;
    }
  }
  return find_column(t, col);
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

/* Whether an aggregate is called anywhere in the expression. */
static bool has_agg(const PgQuery__Node *n) {
  if (n == NULL)
    return false;
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_FUNC_CALL:
    return agg_name(n) != NULL;
  case PG_QUERY__NODE__NODE_A_EXPR:
    return has_agg(n->a_expr->lexpr) || has_agg(n->a_expr->rexpr);
  case PG_QUERY__NODE__NODE_BOOL_EXPR:
    for (size_t i = 0; i < n->bool_expr->n_args; i++)
      if (has_agg(n->bool_expr->args[i]))
        return true;
    return false;
  case PG_QUERY__NODE__NODE_NULL_TEST:
    return has_agg(n->null_test->arg);
  default:
    return false;
  }
}

/* The rayforce type an expression evaluates to; 0 when it is not known, and
 * for a string literal, whose type PostgreSQL takes from where it stands. */
static int8_t type_of(tr_t *t, const PgQuery__Node *n) {
  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_A_CONST: {
    const PgQuery__AConst *c = n->a_const;
    if (c->isnull)
      return 0;
    switch (c->val_case) {
    case PG_QUERY__A__CONST__VAL_IVAL:
      return RAY_I64;
    case PG_QUERY__A__CONST__VAL_FVAL:
      return c->fval->fval[strspn(c->fval->fval, "0123456789")] ? RAY_F64
                                                                : RAY_I64;
    case PG_QUERY__A__CONST__VAL_BOOLVAL:
      return RAY_BOOL;
    default:
      return 0;
    }
  }
  case PG_QUERY__NODE__NODE_COLUMN_REF: {
    const PgQuery__ColumnRef *c = n->column_ref;
    const char *name = c->n_fields ? string_of(c->fields[c->n_fields - 1]) : NULL;
    int i = name ? find_name(name, t->table->cols, t->table->ncols,
                             sizeof(rpg_column_t))
                 : -1;
    return i < 0 ? 0 : t->table->cols[i].type;
  }
  case PG_QUERY__NODE__NODE_A_EXPR: {
    const PgQuery__AExpr *e = n->a_expr;
    const char *op = e->n_name == 1 ? string_of(e->name[0]) : NULL;
    if (e->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP || op == NULL)
      return 0;
    if (is_comparison(op))
      return RAY_BOOL;
    int8_t r = type_of(t, e->rexpr);
    int8_t l = e->lexpr ? type_of(t, e->lexpr) : r;
    if (is_float(l) || is_float(r))
      return RAY_F64;
    if (is_int(l) && is_int(r))
      return RAY_I64;
    return l ? l : r;
  }
  case PG_QUERY__NODE__NODE_BOOL_EXPR:
  case PG_QUERY__NODE__NODE_NULL_TEST:
    return RAY_BOOL;
  case PG_QUERY__NODE__NODE_FUNC_CALL: {
    const char *agg = agg_name(n);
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

static bool date_text(const char **s, char *out, size_t cap) {
  int y, m, d;
  if (!digits(s, 4, &y) || *(*s)++ != '-' || !digits(s, 2, &m) ||
      *(*s)++ != '-' || !digits(s, 2, &d) || m < 1 || m > 12 || d < 1 || d > 31)
    return false;
  snprintf(out, cap, "%04d.%02d.%02d", y, m, d);
  return true;
}

/* hh:mm[:ss[.f...]] with the fraction padded or cut to `frac` digits. */
static bool time_text(const char **s, int frac, char *out, size_t cap) {
  int h, m, sec = 0;
  char f[10] = "000000000";
  if (!digits(s, 2, &h) || *(*s)++ != ':' || !digits(s, 2, &m) || h > 23 || m > 59)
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

/* A string literal standing where a value of `type` is expected, as
 * PostgreSQL reads it: in that type's input syntax (ISO forms only). */
static void tr_literal(tr_t *t, const char *s, int8_t type) {
  char a[16], b[24];
  const char *p = s;
  switch (type) {
  case RAY_DATE:
    if (date_text(&p, a, sizeof a) && *p == '\0') {
      emit(t, a);
      return;
    }
    fail(t, RPG_BAD_DATETIME, "invalid input syntax for type date: \"%s\"", s);
    return;
  case RAY_TIME:
    if (time_text(&p, 3, b, sizeof b) && *p == '\0') {
      emit(t, b);
      return;
    }
    fail(t, RPG_BAD_DATETIME, "invalid input syntax for type time: \"%s\"", s);
    return;
  case RAY_TIMESTAMP:
    if (date_text(&p, a, sizeof a)) {
      bool ok = true;
      strcpy(b, "00:00:00.000000000");
      if (*p == ' ' || *p == 'T') {
        p++;
        ok = time_text(&p, 9, b, sizeof b);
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
  case RAY_TIMESPAN:
    unsupported(t, "an interval literal");
    return;
  default:
    break;
  }
  if (is_int(type) || is_float(type)) {
    char *end;
    double v = strtod(s, &end);
    bool whole = s[strspn(s, "+-0123456789")] == '\0';
    if (*s == '\0' || *end != '\0' || (is_int(type) && !whole)) {
      fail(t, RPG_BAD_TEXT, "invalid input syntax for type %s: \"%s\"",
           is_int(type) ? "integer" : "double precision", s);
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

/* `hint` is the type the constant stands next to, 0 for none. */
static void tr_const(tr_t *t, const PgQuery__AConst *c, int8_t hint) {
  char num[32];
  if (c->isnull) {
    unsupported(t, "a NULL literal");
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
    if (s[strspn(s, "0123456789")] == '\0') {
      emit(t, s);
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

static void tr_op(tr_t *t, const PgQuery__AExpr *e) {
  static const char *const map[][2] = {
      {"=", "=="},  {"<>", "!="}, {"!=", "!="}, {"<", "<"}, {"<=", "<="},
      {">", ">"},   {">=", ">="}, {"+", "+"},   {"-", "-"}, {"*", "*"},
      {"/", "/"},
  };
  const char *op = e->n_name == 1 ? string_of(e->name[0]) : NULL;
  if (e->kind != PG_QUERY__A__EXPR__KIND__AEXPR_OP || op == NULL) {
    unsupported(t, "this operator form");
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
  bool division = strcmp(op, "/") == 0, modulo = strcmp(op, "%") == 0;
  if ((division && !is_float(lt) && !is_float(rt)) || modulo) {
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
      const char *x = (char *)a.data, *y = (char *)b.data;
      const char *parts[] = {division ? "(+ (div " : "(- (% ", x, " ", y, ") ",
                             division ? "" : "(* ", division ? "" : y,
                             division ? "" : " ", "(as 'I64 (and (!= (% ", x, " ",
                             y, ") 0) (!= (< ", x, " 0) (< ", y, " 0)))))",
                             division ? "" : ")"};
      for (size_t i = 0; i < sizeof parts / sizeof *parts; i++)
        emit(t, parts[i]);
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
    emit(t, "(");
    emit(t, map[i][1]);
    emit(t, " ");
    tr_expr(t, e->lexpr, rt);
    emit(t, " ");
    tr_expr(t, e->rexpr, lt);
    emit(t, ")");
    return;
  }
  fail(t, RPG_UNSUPPORTED, "operator %s is not supported", op);
}

/* The expression as Rayfall text, owned, or NULL when it does not translate
 * (nothing is reported). With `outer`, as the outer select of a grouped
 * query writes it; else as written over the table's rows. */
static char *expr_text(tr_t *t, const PgQuery__Node *n, bool outer) {
  rpg_sql_t scratch = {0};
  tr_t probe = *t;
  probe.res = &scratch;
  probe.out = (rpg_buf_t){0};
  probe.failed = false;
  if (!outer)
    probe.grp = NULL;
  tr_expr(&probe, n, 0);
  rpg_put_bytes(&probe.out, "", 1);
  free(scratch.error);
  if (probe.failed || probe.out.oom) {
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
  if (f->agg_star ? strcmp(name, "count") != 0 || t->table->ncols == 0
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
    emit(t, t->table->cols[0].name);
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

static void tr_expr(tr_t *t, const PgQuery__Node *n, int8_t hint) {
  if (t->failed)
    return;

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
      const rpg_column_t *c = column_of(t, n->column_ref);
      if (c != NULL)
        fail(t, RPG_GROUPING,
             "column \"%s\" must appear in the GROUP BY clause or be used in "
             "an aggregate function",
             c->name);
      return;
    }
  }

  switch (n->node_case) {
  case PG_QUERY__NODE__NODE_FUNC_CALL: {
    const PgQuery__FuncCall *f = n->func_call;
    const char *agg = agg_name(n);
    if (agg != NULL) {
      tr_agg(t, f, agg);
    } else {
      const char *name =
          f->n_funcname ? string_of(f->funcname[f->n_funcname - 1]) : NULL;
      fail(t, RPG_UNSUPPORTED, "function %s is not supported", name ? name : "");
    }
    break;
  }
  case PG_QUERY__NODE__NODE_A_CONST:
    tr_const(t, n->a_const, hint);
    break;
  case PG_QUERY__NODE__NODE_COLUMN_REF: {
    const rpg_column_t *c = column_of(t, n->column_ref);
    if (c != NULL)
      emit(t, c->name);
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
typedef struct {
  char **names;
  char **exprs; /* the Rayfall text of each output */
  int n;
  int nexprs;
} outs_t;

/* Write output column `name`: its key, then the expression `write` gives
 * (a column name when n is NULL). */
static bool outs_add(tr_t *t, outs_t *o, const char *name,
                     const PgQuery__Node *n, const char *column) {
  char key[24];
  snprintf(key, sizeof key, " _c%d: ", o->n);
  emit(t, key);
  size_t at = t->out.len;
  if (n != NULL)
    tr_expr(t, n, 0);
  else
    emit(t, column);
  if (t->failed)
    return false;
  if (t->out.oom || !push(&o->names, &o->n, strdup(name)) ||
      !push(&o->exprs, &o->nexprs,
            strndup((char *)t->out.data + at, t->out.len - at)))
    return fail(t, RPG_OOM, "out of memory");
  return true;
}

static void tr_targets(tr_t *t, const PgQuery__SelectStmt *s, outs_t *o) {
  for (size_t i = 0; i < s->n_target_list && !t->failed; i++) {
    const PgQuery__ResTarget *r = s->target_list[i]->res_target;
    const PgQuery__ColumnRef *ref =
        r->val->node_case == PG_QUERY__NODE__NODE_COLUMN_REF
            ? r->val->column_ref
            : NULL;

    /* `*` and `tbl.*`: every column of the table. */
    if (ref != NULL && ref->fields[ref->n_fields - 1]->node_case ==
                           PG_QUERY__NODE__NODE_A_STAR) {
      if (ref->n_fields > 1) {
        unsupported(t, "a qualified *");
        return;
      }
      if (t->grp != NULL) {
        unsupported(t, "* in a grouped query");
        return;
      }
      for (int c = 0; c < t->table->ncols; c++)
        if (!outs_add(t, o, t->table->cols[c].name, NULL, t->table->cols[c].name))
          return;
      continue;
    }

    const char *name = r->name;
    if (name == NULL || *name == '\0') {
      const rpg_column_t *c = ref ? column_of(t, ref) : NULL;
      const char *agg = agg_name(r->val);
      if (t->failed)
        return;
      name = c ? c->name : agg ? agg : "?column?";
    }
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
    const rpg_column_t *col = NULL;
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
        out = find_name(name, o->names, o->n, sizeof *o->names);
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
        if ((col = column_of(t, ref)) == NULL)
          return;
      } else if (out < 0) {
        unsupported(t, "ORDER BY an expression that is not in the select list");
        return;
      }
    }

    emit(t, desc ? " desc: " : " asc: ");
    if (col != NULL) {
      emit(t, col->name);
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
  if (n->node_case != PG_QUERY__NODE__NODE_A_CONST ||
      n->a_const->val_case != PG_QUERY__A__CONST__VAL_IVAL ||
      n->a_const->ival->ival < 0)
    return fail(t, RPG_UNSUPPORTED,
                "%s takes a non-negative integer constant", what);
  *out = n->a_const->ival->ival;
  return true;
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
    if (name != NULL && find_name(name, t->table->cols, t->table->ncols,
                                  sizeof(rpg_column_t)) == -1)
      for (size_t i = 0; i < s->n_target_list && out < 0; i++)
        if (strcmp(s->target_list[i]->res_target->name, name) == 0)
          out = (int)i;
  }
  return out < 0 ? n : s->target_list[out]->res_target->val;
}

static void tr_select(tr_t *t, const PgQuery__SelectStmt *s, rpg_stmt_t *stmt) {
  bool distinct = s->n_distinct_clause > 0;
  const char *refused =
      distinct && s->distinct_clause[0]->node_case != PG_QUERY__NODE__NODE__NOT_SET
          ? "DISTINCT ON"
      : s->group_distinct                                     ? "GROUP BY DISTINCT"
      : s->into_clause                                        ? "SELECT INTO"
      : s->n_window_clause                                    ? "WINDOW"
      : s->n_values_lists                                     ? "VALUES"
      : s->n_locking_clause                                   ? "FOR UPDATE"
      : s->with_clause                                        ? "WITH"
      : s->op != PG_QUERY__SET_OPERATION__SETOP_NONE          ? "a set operation"
      : s->limit_option == PG_QUERY__LIMIT_OPTION__LIMIT_OPTION_WITH_TIES
          ? "WITH TIES"
      : s->n_from_clause == 0 ? "SELECT without FROM"
      : s->n_from_clause > 1  ? "more than one table in FROM"
      : s->from_clause[0]->node_case != PG_QUERY__NODE__NODE_RANGE_VAR
          ? node_name(s->from_clause[0])
          : NULL;
  if (refused != NULL) {
    unsupported(t, refused);
    return;
  }

  const PgQuery__RangeVar *from = s->from_clause[0]->range_var;
  int ti = find_name(from->relname, t->schema->tables, t->schema->ntables,
                     sizeof(rpg_table_t));
  if (ti == -1)
    fail(t, RPG_NO_TABLE, "relation \"%s\" does not exist", from->relname);
  else if (ti == -2)
    fail(t, RPG_AMBIGUOUS, "relation \"%s\" is ambiguous", from->relname);
  if (t->failed)
    return;
  t->table = &t->schema->tables[ti];
  t->alias = from->alias ? from->alias->aliasname : NULL;

  bool grouped = s->n_group_clause > 0 || s->having_clause != NULL;
  for (size_t i = 0; i < s->n_target_list && !grouped; i++)
    grouped = has_agg(s->target_list[i]->res_target->val);

  /* The clauses are written apart and put together at the end, since the
   * aggregates of the inner select are only known once the outer is. */
  group_t grp = {0};
  outs_t outs = {0};
  rpg_buf_t where = {0}, targets = {0}, having = {0}, sort = {0};
  rpg_buf_t query = swap_out(t, (rpg_buf_t){0});

  if (s->where_clause != NULL) {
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
  tr_targets(t, s, &outs);
  targets = swap_out(t, (rpg_buf_t){0});
  if (s->having_clause != NULL) {
    emit(t, " where: ");
    tr_expr(t, s->having_clause, RAY_BOOL);
  }
  having = swap_out(t, (rpg_buf_t){0});
  tr_sort(t, s, &outs, !grouped && !distinct, distinct);
  t->grp = NULL;

  int32_t count = 0, offset = 0;
  if (s->limit_offset != NULL && limit_of(t, s->limit_offset, "OFFSET", &offset) &&
      s->limit_count == NULL)
    unsupported(t, "OFFSET without LIMIT");
  if (s->limit_count != NULL && limit_of(t, s->limit_count, "LIMIT", &count)) {
    char take[48];
    if (offset > 0)
      snprintf(take, sizeof take, " take: [%d %d]", offset, count);
    else
      snprintf(take, sizeof take, " take: %d", count);
    emit(t, take);
  }
  sort = swap_out(t, query);

  if (distinct)
    emit(t, "(select {from: (distinct ");
  emit(t, "(select {from: ");
  if (grouped) {
    char key[24];
    emit(t, "(select {from: ");
    emit(t, t->table->name);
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
    emit(t, t->table->name);
    emit_buf(t, &targets);
    emit_buf(t, &where);
  }
  if (distinct)
    emit(t, "}))");
  emit_buf(t, &sort);
  emit(t, "})");

  rpg_buf_free(&where);
  rpg_buf_free(&targets);
  rpg_buf_free(&having);
  free_strings(grp.keys, grp.nkeys);
  free_strings(grp.aggs, grp.naggs);
  free_strings(outs.exprs, outs.nexprs);
  stmt->tag = "SELECT";
  stmt->names = outs.names;
  stmt->ncols = outs.n;
}

bool rpg_sql_translate(const char *sql, const rpg_schema_t *schema,
                       rpg_sql_t *out) {
  memset(out, 0, sizeof *out);
  tr_t t = {.schema = schema, .res = out};

  PgQueryProtobufParseResult parsed = pg_query_parse_protobuf(sql);
  PgQuery__ParseResult *tree = NULL;
  if (parsed.error != NULL) {
    fail(&t, RPG_SYNTAX, "%s", parsed.error->message);
  } else {
    tree = pg_query__parse_result__unpack(NULL, parsed.parse_tree.len,
                                          (const uint8_t *)parsed.parse_tree.data);
    if (tree == NULL)
      fail(&t, RPG_OOM, "out of memory");
  }

  if (tree != NULL && tree->n_stmts > 0) {
    out->stmts = calloc(tree->n_stmts, sizeof *out->stmts);
    if (out->stmts == NULL)
      fail(&t, RPG_OOM, "out of memory");
  }
  for (size_t i = 0; tree != NULL && i < tree->n_stmts && !t.failed; i++) {
    const PgQuery__Node *stmt = tree->stmts[i]->stmt;
    rpg_stmt_t *res = &out->stmts[out->nstmts++];
    if (stmt->node_case == PG_QUERY__NODE__NODE_SELECT_STMT)
      tr_select(&t, stmt->select_stmt, res);
    else
      unsupported(&t, node_name(stmt));
    rpg_put_bytes(&t.out, "", 1);
    if (t.out.oom)
      fail(&t, RPG_OOM, "out of memory");
    if (!t.failed) {
      res->rayfall = (char *)t.out.data;
      memset(&t.out, 0, sizeof t.out);
    }
  }

  rpg_buf_free(&t.out);
  if (tree != NULL)
    pg_query__parse_result__free_unpacked(tree, NULL);
  pg_query_free_protobuf_parse_result(parsed);
  return !t.failed;
}

void rpg_sql_free(rpg_sql_t *out) {
  for (int i = 0; i < out->nstmts; i++) {
    for (int c = 0; c < out->stmts[i].ncols; c++)
      free(out->stmts[i].names[c]);
    free(out->stmts[i].names);
    free(out->stmts[i].rayfall);
  }
  free(out->stmts);
  free(out->error);
  memset(out, 0, sizeof *out);
}
