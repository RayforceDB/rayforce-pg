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
} rpg_table_t;

typedef struct {
  const rpg_table_t *tables;
  int ntables;
} rpg_schema_t;

typedef enum {
  RPG_ROWS,  /* rayfall evaluates to the result table */
  RPG_COUNT, /* to the number of rows changed, which follows the tag */
  RPG_DONE,  /* to nothing of interest: the tag is complete */
} rpg_kind_t;

typedef struct {
  char *rayfall; /* NULL when the text holds no statement */
  rpg_kind_t kind;
  char tag[32]; /* command tag: "SELECT", "UPDATE", "INSERT 0 2" */
  bool ddl;     /* the statement changes the schema */
  char **names; /* RPG_ROWS: the result's column names, in order */
  int ncols;
  size_t next;      /* offset of the text after this statement, 0 at the end */
  char sqlstate[6]; /* set, with error, when the translation failed */
  char *error;
} rpg_sql_t;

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
void rpg_sql_free(rpg_sql_t *out);

#endif /* RAYFORCE_PG_SQL_H */
