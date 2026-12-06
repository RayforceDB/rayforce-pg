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
 * The system catalog a PostgreSQL client reads to learn what tables there
 * are: tables of pg_catalog and information_schema, filled from the tables
 * of rayforce. They live in a runtime of the host's, apart from the data.
 */

#ifndef RAYFORCE_PG_CATALOG_H
#define RAYFORCE_PG_CATALOG_H

#include "rpg_sql.h"
#include "rpg_wire.h"

/* The catalog's tables, for a schema given to the translator beside the
 * tables of rayforce. Each has its `schema` set, and is read in Rayfall
 * under the name <schema>_<name>. */
extern const rpg_table_t rpg_catalog_tables[];
extern const int rpg_catalog_ntables;

/* Append to `out` the Rayfall that sets the catalog's tables to describe
 * the tables of `schema` that are not themselves the catalog's. Check
 * out->oom. */
void rpg_catalog_define(const rpg_schema_t *schema, rpg_buf_t *out);

#endif /* RAYFORCE_PG_CATALOG_H */
