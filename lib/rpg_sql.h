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


/*
 * rpg_sql — PostgreSQL statements as Rayfall source.
 *
 * The text is parsed by PostgreSQL's own parser (libpg_query), so every
 * statement PostgreSQL accepts is read. What rayforce cannot run is refused
 * with SQLSTATE 0A000, naming the construct.
 */

#ifndef RAYFORCE_PG_SQL_H
#define RAYFORCE_PG_SQL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The tables a statement may name, as the host knows them. */
typedef struct {
  const char *name;
  int8_t type; /* rayforce vector type: RAY_I64, ... */
} rpg_column_t;

typedef struct {
  const char *name;
  const rpg_column_t *cols;
  int ncols;
  const char *schema; /* NULL: a table of rayforce. Else "pg_catalog" or
                         "information_schema": a table of the catalog, which
                         Rayfall reads under the name <schema>_<name> */
  bool empty; /* a table of the catalog for what rayforce has none of: no
                 row is ever in it, and a query that needs one has none
                 either, whatever else it says */
} rpg_table_t;

/* The PostgreSQL types a column of rayforce is shown as. */
typedef struct {
  uint32_t oid;
  const char *name; /* pg_type.typname: "int8" */
  const char *sql;  /* as format_type writes it: "bigint" */
} rpg_pg_type_t;
extern const rpg_pg_type_t rpg_pg_types[];
extern const int rpg_npg_types;

/* The settings SHOW, current_setting() and pg_settings tell of. */
typedef struct {
  const char *name;
  const char *value;
} rpg_setting_t;
extern const rpg_setting_t rpg_settings[];
extern const int rpg_nsettings;

typedef struct {
  const rpg_table_t *tables;
  int ntables;
} rpg_schema_t;

typedef enum {
  RPG_ROWS,  /* rayfall evaluates to the result table */
  RPG_COUNT, /* to the number of rows changed, which follows the tag */
  RPG_DONE,  /* to nothing of interest: the tag is complete */
  RPG_DEALLOCATE, /* nothing to evaluate: the host forgets the prepared
                     statement names[0] names, or all of them when ncols is 0 */
  RPG_BEGIN,    /* nothing to evaluate: the host begins a transaction, one
                   that only reads when read_only is set */
  RPG_COMMIT,   /* nothing to evaluate: the host ends its transaction */
  RPG_ROLLBACK, /* as RPG_COMMIT, and what the transaction did is given up */
} rpg_kind_t;

typedef struct {
  char *rayfall; /* NULL when the text holds no statement */
  rpg_kind_t kind;
  char tag[32]; /* command tag: "SELECT", "UPDATE", "INSERT 0 2" */
  bool ddl;     /* the statement changes the schema */
  bool read_only; /* RPG_BEGIN: the transaction is READ ONLY */
  bool catalog; /* the statement reads the catalog's tables, and so runs
                   where they are; no statement reads both kinds */
  char **names; /* RPG_ROWS: the result's column names, in order */
  int8_t *types; /* and their rayforce types, 0 where none could be told */
  int ncols;
  int8_t *ptypes; /* rpg_sql_describe: the type of $1, $2, ..., 0 for none */
  int nparams;
  size_t next;      /* offset of the text after this statement, 0 at the end */
  char sqlstate[6]; /* set, with error, when the translation failed */
  char *error;
} rpg_sql_t;

/* All the statements of `sql`, parsed once: what a text of many statements
 * is translated from, each in its turn. NULL when the text cannot be
 * parsed, with out->error and out->sqlstate saying why; free `out` with
 * rpg_sql_free then. */
typedef struct rpg_parsed rpg_parsed_t;
rpg_parsed_t *rpg_sql_parse(const char *sql, rpg_sql_t *out);
int rpg_sql_count(const rpg_parsed_t *p);
void rpg_sql_parsed_free(rpg_parsed_t *p);

/* rpg_sql_translate of statement `at`, counted from 0, of a parsed text;
 * of a text with no statement, at 0, it is the empty statement. */
bool rpg_sql_translate_at(const rpg_parsed_t *p, int at, const rpg_schema_t *schema,
                          rpg_sql_t *out);

/* Translate the first statement of `sql`; a caller runs it and goes on from
 * out->next, with the schema read again after a statement that changed it.
 * true: `out` holds the statement. false: out->error and out->sqlstate say
 * why; a syntax error anywhere in the text fails the first statement. Free
 * `out` with rpg_sql_free either way.
 *
 * A name PostgreSQL folded to lower case (written without quotes) matches a
 * table or column of any case when exactly one does. */
bool rpg_sql_translate(const char *sql, const rpg_schema_t *schema,
                       rpg_sql_t *out);

/* As rpg_sql_translate, for a statement that may hold parameters: out tells
 * the type each stands for, by where it stands, and the result's columns.
 * out->rayfall is not to be run: the parameters have no values in it. */
bool rpg_sql_describe(const char *sql, const rpg_schema_t *schema,
                      rpg_sql_t *out);

/* A parameter's value: as text in its type's input syntax, NULL for a NULL,
 * and the rayforce type it is known to be of, 0 when it is not known. */
typedef struct {
  const char *text;
  int8_t type;
} rpg_param_t;

/* `sql` with each $n replaced by the literal params[n - 1] is, to give to
 * rpg_sql_translate: owned by the caller. NULL, with out->error and
 * out->sqlstate set, when a parameter has no value or `sql` does not scan. */
char *rpg_sql_bind(const char *sql, const rpg_param_t *params, int nparams,
                   rpg_sql_t *out);

void rpg_sql_free(rpg_sql_t *out);

#endif /* RAYFORCE_PG_SQL_H */
