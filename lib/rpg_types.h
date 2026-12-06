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
 * rpg_types — rayforce values as PostgreSQL values.
 *
 *   rayforce    PostgreSQL
 *   BOOL        bool
 *   U8, I16     int2
 *   I32         int4
 *   I64         int8
 *   F32         float4
 *   F64         float8
 *   DATE        date
 *   TIME        time
 *   TIMESTAMP   timestamp   nanoseconds cut to microseconds
 *   TIMESPAN    interval    nanoseconds cut to microseconds
 *   GUID        uuid
 *   SYM, STR    text
 *
 * A rayforce null is a NULL; that includes the empty SYM and STR.
 */

#ifndef RAYFORCE_PG_TYPES_H
#define RAYFORCE_PG_TYPES_H

#include "rpg_wire.h"

#include <rayforce.h>

#define RPG_OID_BOOL 16
#define RPG_OID_INT8 20
#define RPG_OID_INT2 21
#define RPG_OID_INT4 23
#define RPG_OID_TEXT 25
#define RPG_OID_UNKNOWN 705
#define RPG_OID_FLOAT4 700
#define RPG_OID_FLOAT8 701
#define RPG_OID_BPCHAR 1042
#define RPG_OID_VARCHAR 1043
#define RPG_OID_DATE 1082
#define RPG_OID_TIME 1083
#define RPG_OID_TIMESTAMP 1114
#define RPG_OID_INTERVAL 1186
#define RPG_OID_UUID 2950

/* The PostgreSQL type a vector of this rayforce type is sent as, 0 when
 * there is none. */
uint32_t rpg_type_oid(int8_t ray_type);
/* pg_type.typlen of that type: its size in bytes, -1 for a varying one. */
int16_t rpg_type_len(uint32_t oid);

/* Append element i of `col` as one DataRow value in text format. `col` is a
 * vector of a type rpg_type_oid knows, and i is in range. */
void rpg_put_text(rpg_buf_t *b, ray_t *col, int64_t i);

/* The rayforce type values of a PostgreSQL type are read as, 0 for a type
 * with none. */
int8_t rpg_oid_type(uint32_t oid);

/* Write row i of col as a value of type `oid`, in text (format 0) or binary
 * (1). A number is given as any number type that holds it, and anything as
 * text. false, with nothing written, when the column cannot be given as
 * that type. */
bool rpg_put_value(rpg_buf_t *b, ray_t *col, int64_t i, uint32_t oid,
                   int16_t format);

/* Append to `out` the text, in the type's input syntax, of a value of type
 * `oid` given in binary. false when the bytes are no such value, or the type
 * has no binary form here. */
bool rpg_binary_text(uint32_t oid, const uint8_t *data, size_t len,
                     rpg_buf_t *out);

/* The SQLSTATE a rayforce error code ("type", "domain", ...) is reported
 * as; XX000 for a code with none of its own. */
const char *rpg_error_sqlstate(const char *ray_code);

#endif /* RAYFORCE_PG_TYPES_H */
