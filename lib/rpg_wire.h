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
 * rpg_wire — PostgreSQL frontend/backend protocol v3 messages over byte
 * buffers. No sockets, no global state, no dependencies.
 */

#ifndef RAYFORCE_PG_WIRE_H
#define RAYFORCE_PG_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Output buffer ----
 *
 * A growing byte buffer the builders append to. Zero-initialise it; free it
 * with rpg_buf_free. A failed allocation sets `oom` and turns every later
 * write into a no-op, so a caller checks `oom` once, before sending. */
typedef struct {
  uint8_t *data;
  size_t len;
  size_t cap;
  bool oom;
} rpg_buf_t;

void rpg_buf_free(rpg_buf_t *b);

void rpg_put_u8(rpg_buf_t *b, uint8_t v);
void rpg_put_i16(rpg_buf_t *b, int16_t v);
void rpg_put_i32(rpg_buf_t *b, int32_t v);
void rpg_put_i64(rpg_buf_t *b, int64_t v);
void rpg_put_bytes(rpg_buf_t *b, const void *p, size_t n);
void rpg_put_cstr(rpg_buf_t *b, const char *s); /* with its NUL */

/* A length-prefixed span: begin reserves the int32, end writes it. A message
 * length counts itself; a value length (DataRow, Bind) does not. */
size_t rpg_msg_begin(rpg_buf_t *b, char type); /* -> offset for rpg_msg_end */
void rpg_msg_end(rpg_buf_t *b, size_t at);
size_t rpg_value_begin(rpg_buf_t *b);
void rpg_value_end(rpg_buf_t *b, size_t at);
void rpg_value_null(rpg_buf_t *b);

/* ---- Backend messages ---- */

void rpg_put_auth_ok(rpg_buf_t *b);
void rpg_put_auth_cleartext(rpg_buf_t *b);
void rpg_put_param_status(rpg_buf_t *b, const char *name, const char *value);
void rpg_put_backend_key(rpg_buf_t *b, int32_t pid, int32_t key);
/* status: 'I' idle, 'T' in a transaction, 'E' in a failed transaction. */
void rpg_put_ready(rpg_buf_t *b, char status);
void rpg_put_command_complete(rpg_buf_t *b, const char *tag);
void rpg_put_empty_query(rpg_buf_t *b);
void rpg_put_parse_complete(rpg_buf_t *b);
void rpg_put_bind_complete(rpg_buf_t *b);
void rpg_put_close_complete(rpg_buf_t *b);
void rpg_put_no_data(rpg_buf_t *b);
void rpg_put_portal_suspended(rpg_buf_t *b);
/* n: 0..65535. */
void rpg_put_param_desc(rpg_buf_t *b, const uint32_t *oids, int n);
/* severity: "ERROR", "FATAL", ...; sqlstate: five characters. */
void rpg_put_error(rpg_buf_t *b, const char *severity, const char *sqlstate,
                   const char *message);

/* RowDescription: begin, one field per column, rpg_msg_end. */
size_t rpg_row_desc_begin(rpg_buf_t *b, int16_t nfields);
void rpg_row_desc_field(rpg_buf_t *b, const char *name, uint32_t type_oid,
                        int16_t type_len, int32_t type_mod, int16_t format);

/* DataRow: begin, one value (rpg_value_*) per column, rpg_msg_end. */
size_t rpg_data_row_begin(rpg_buf_t *b, int16_t ncols);

/* ---- Frontend messages ----
 *
 * The readers look at `len` bytes at `buf` and answer RPG_OK with *used set
 * to the bytes the message took, RPG_MORE when it is not all there yet, or
 * RPG_INVALID for bytes that are no message. What they hand out points into
 * `buf`. */

#define RPG_OK 1
#define RPG_MORE 0
#define RPG_INVALID (-1)

#define RPG_MAX_STARTUP 10000        /* as PostgreSQL */
#define RPG_MAX_MSG (256 * 1024 * 1024) /* the core's IPC frame limit */

typedef enum {
  RPG_STARTUP,        /* protocol 3.x: params are set */
  RPG_SSL_REQUEST,
  RPG_GSSENC_REQUEST,
  RPG_CANCEL_REQUEST, /* cancel_pid and cancel_key are set */
} rpg_startup_kind_t;

typedef struct {
  rpg_startup_kind_t kind;
  int minor; /* protocol minor version of a RPG_STARTUP */
  const uint8_t *params;
  size_t params_len;
  int32_t cancel_pid;
  int32_t cancel_key;
} rpg_startup_t;

/* The first packet of a connection, which has no type byte. */
int rpg_read_startup(const uint8_t *buf, size_t len, rpg_startup_t *out,
                     size_t *used);
/* The value of a startup parameter ("user", "database"), or NULL. */
const char *rpg_startup_param(const rpg_startup_t *s, const char *name);

typedef struct {
  char type;
  const uint8_t *body;
  size_t len;
} rpg_msg_t;

/* Any later message: a type byte and a length-prefixed body. */
int rpg_read_msg(const uint8_t *buf, size_t len, rpg_msg_t *out, size_t *used);
/* The body as one NUL-terminated string (Query, PasswordMessage), or NULL
 * when it is not exactly that. */
const char *rpg_msg_cstr(const rpg_msg_t *m);

/* The messages of the extended protocol. Each reader is false for a body
 * that is not the message; what it gives points into the body. */

typedef struct {
  const char *name; /* "" for the unnamed statement */
  const char *sql;
  int nparams;         /* parameter types given, which may be fewer than $n */
  const uint8_t *oids; /* read with rpg_parse_oid */
} rpg_parse_t;

bool rpg_read_parse(const rpg_msg_t *m, rpg_parse_t *out);
uint32_t rpg_parse_oid(const rpg_parse_t *p, int i); /* 0: not given */

typedef struct {
  const char *portal;
  const char *stmt;
  int nparams;
  int nformats; /* of the parameters: 0, 1 for all, or one each */
  const uint8_t *formats;
  const uint8_t *params;
  int nresults; /* formats of the result's columns, counted likewise */
  const uint8_t *results;
  const uint8_t *seen; /* rpg_bind_param's own: where parameter nseen is */
  int nseen;
} rpg_bind_t;

bool rpg_read_bind(const rpg_msg_t *m, rpg_bind_t *out);
/* Parameter i: its format (0 text, 1 binary) and bytes, *data NULL for a
 * NULL. One after another they are found in the time of going through
 * them once. */
int16_t rpg_bind_param(rpg_bind_t *b, int i, const uint8_t **data, size_t *len);
int16_t rpg_bind_result_format(const rpg_bind_t *b, int col);

/* Describe and Close name a statement ('S') or a portal ('P'). */
typedef struct {
  char kind;
  const char *name;
} rpg_target_t;

bool rpg_read_target(const rpg_msg_t *m, rpg_target_t *out);

typedef struct {
  const char *portal;
  int32_t max_rows; /* 0: all */
} rpg_execute_t;

bool rpg_read_execute(const rpg_msg_t *m, rpg_execute_t *out);

#endif /* RAYFORCE_PG_WIRE_H */
