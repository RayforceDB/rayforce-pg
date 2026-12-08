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


#include "rpg_wire.h"

#include <stdlib.h>
#include <string.h>

/* ---- Output buffer ---- */

void rpg_buf_free(rpg_buf_t *b) {
  free(b->data);
  memset(b, 0, sizeof *b);
}

/* Room for n more bytes; NULL once the buffer is out of memory. */
static uint8_t *rpg_reserve(rpg_buf_t *b, size_t n) {
  if (b->oom)
    return NULL;
  if (n > b->cap - b->len) {
    size_t cap = b->cap ? b->cap : 256;
    while (cap - b->len < n) {
      if (cap > SIZE_MAX / 2) {
        b->oom = true;
        return NULL;
      }
      cap *= 2;
    }
    uint8_t *p = realloc(b->data, cap);
    if (p == NULL) {
      b->oom = true;
      return NULL;
    }
    b->data = p;
    b->cap = cap;
  }
  uint8_t *at = b->len ? b->data + b->len : b->data; /* nothing is added to NULL */
  b->len += n;
  return at;
}

static void rpg_store_u32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static uint32_t rpg_load_u32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
         (uint32_t)p[3];
}

void rpg_put_bytes(rpg_buf_t *b, const void *p, size_t n) {
  uint8_t *at = rpg_reserve(b, n);
  if (at != NULL && n > 0)
    memcpy(at, p, n);
}

void rpg_put_u8(rpg_buf_t *b, uint8_t v) { rpg_put_bytes(b, &v, 1); }

void rpg_put_i16(rpg_buf_t *b, int16_t v) {
  uint8_t be[2] = {(uint8_t)((uint16_t)v >> 8), (uint8_t)v};
  rpg_put_bytes(b, be, 2);
}

void rpg_put_i32(rpg_buf_t *b, int32_t v) {
  uint8_t be[4];
  rpg_store_u32(be, (uint32_t)v);
  rpg_put_bytes(b, be, 4);
}

void rpg_put_i64(rpg_buf_t *b, int64_t v) {
  uint8_t be[8];
  rpg_store_u32(be, (uint32_t)((uint64_t)v >> 32));
  rpg_store_u32(be + 4, (uint32_t)(uint64_t)v);
  rpg_put_bytes(b, be, 8);
}

void rpg_put_cstr(rpg_buf_t *b, const char *s) {
  rpg_put_bytes(b, s, strlen(s) + 1);
}

size_t rpg_msg_begin(rpg_buf_t *b, char type) {
  rpg_put_u8(b, (uint8_t)type);
  size_t at = b->len;
  rpg_put_i32(b, 0);
  return at;
}

void rpg_msg_end(rpg_buf_t *b, size_t at) {
  if (!b->oom)
    rpg_store_u32(b->data + at, (uint32_t)(b->len - at));
}

size_t rpg_value_begin(rpg_buf_t *b) {
  size_t at = b->len;
  rpg_put_i32(b, 0);
  return at;
}

void rpg_value_end(rpg_buf_t *b, size_t at) {
  if (!b->oom)
    rpg_store_u32(b->data + at, (uint32_t)(b->len - at - 4));
}

void rpg_value_null(rpg_buf_t *b) { rpg_put_i32(b, -1); }

/* ---- Backend messages ---- */

void rpg_put_auth_ok(rpg_buf_t *b) {
  size_t at = rpg_msg_begin(b, 'R');
  rpg_put_i32(b, 0);
  rpg_msg_end(b, at);
}

void rpg_put_auth_cleartext(rpg_buf_t *b) {
  size_t at = rpg_msg_begin(b, 'R');
  rpg_put_i32(b, 3);
  rpg_msg_end(b, at);
}

void rpg_put_param_status(rpg_buf_t *b, const char *name, const char *value) {
  size_t at = rpg_msg_begin(b, 'S');
  rpg_put_cstr(b, name);
  rpg_put_cstr(b, value);
  rpg_msg_end(b, at);
}

void rpg_put_backend_key(rpg_buf_t *b, int32_t pid, int32_t key) {
  size_t at = rpg_msg_begin(b, 'K');
  rpg_put_i32(b, pid);
  rpg_put_i32(b, key);
  rpg_msg_end(b, at);
}

void rpg_put_ready(rpg_buf_t *b, char status) {
  size_t at = rpg_msg_begin(b, 'Z');
  rpg_put_u8(b, (uint8_t)status);
  rpg_msg_end(b, at);
}

void rpg_put_command_complete(rpg_buf_t *b, const char *tag) {
  size_t at = rpg_msg_begin(b, 'C');
  rpg_put_cstr(b, tag);
  rpg_msg_end(b, at);
}

void rpg_put_empty_query(rpg_buf_t *b) {
  size_t at = rpg_msg_begin(b, 'I');
  rpg_msg_end(b, at);
}

void rpg_put_error(rpg_buf_t *b, const char *severity, const char *sqlstate,
                   const char *message) {
  size_t at = rpg_msg_begin(b, 'E');
  rpg_put_u8(b, 'S');
  rpg_put_cstr(b, severity);
  rpg_put_u8(b, 'V');
  rpg_put_cstr(b, severity);
  rpg_put_u8(b, 'C');
  rpg_put_cstr(b, sqlstate);
  rpg_put_u8(b, 'M');
  rpg_put_cstr(b, message);
  rpg_put_u8(b, 0);
  rpg_msg_end(b, at);
}

static void put_empty(rpg_buf_t *b, char type) {
  rpg_msg_end(b, rpg_msg_begin(b, type));
}

void rpg_put_parse_complete(rpg_buf_t *b) { put_empty(b, '1'); }
void rpg_put_bind_complete(rpg_buf_t *b) { put_empty(b, '2'); }
void rpg_put_close_complete(rpg_buf_t *b) { put_empty(b, '3'); }
void rpg_put_no_data(rpg_buf_t *b) { put_empty(b, 'n'); }
void rpg_put_portal_suspended(rpg_buf_t *b) { put_empty(b, 's'); }

void rpg_put_param_desc(rpg_buf_t *b, const uint32_t *oids, int n) {
  size_t at = rpg_msg_begin(b, 't');
  rpg_put_i16(b, (int16_t)(uint16_t)n); /* the count is unsigned on the wire */
  for (int i = 0; i < n; i++)
    rpg_put_i32(b, (int32_t)oids[i]);
  rpg_msg_end(b, at);
}

size_t rpg_row_desc_begin(rpg_buf_t *b, int16_t nfields) {
  size_t at = rpg_msg_begin(b, 'T');
  rpg_put_i16(b, nfields);
  return at;
}

void rpg_row_desc_field(rpg_buf_t *b, const char *name, uint32_t type_oid,
                        int16_t type_len, int32_t type_mod, int16_t format) {
  rpg_put_cstr(b, name);
  rpg_put_i32(b, 0); /* table oid: not a table column */
  rpg_put_i16(b, 0); /* attribute number */
  rpg_put_i32(b, (int32_t)type_oid);
  rpg_put_i16(b, type_len);
  rpg_put_i32(b, type_mod);
  rpg_put_i16(b, format);
}

size_t rpg_data_row_begin(rpg_buf_t *b, int16_t ncols) {
  size_t at = rpg_msg_begin(b, 'D');
  rpg_put_i16(b, ncols);
  return at;
}

/* ---- Frontend messages ---- */

#define RPG_CODE_SSL 80877103u
#define RPG_CODE_GSSENC 80877104u
#define RPG_CODE_CANCEL 80877102u

int rpg_read_startup(const uint8_t *buf, size_t len, rpg_startup_t *out,
                     size_t *used) {
  if (len < 4)
    return RPG_MORE;
  uint32_t n = rpg_load_u32(buf);
  if (n < 8 || n > RPG_MAX_STARTUP)
    return RPG_INVALID;
  if (len < n)
    return RPG_MORE;

  uint32_t code = rpg_load_u32(buf + 4);
  memset(out, 0, sizeof *out);
  *used = n;

  if (code == RPG_CODE_SSL || code == RPG_CODE_GSSENC) {
    if (n != 8)
      return RPG_INVALID;
    out->kind = code == RPG_CODE_SSL ? RPG_SSL_REQUEST : RPG_GSSENC_REQUEST;
    return RPG_OK;
  }
  if (code == RPG_CODE_CANCEL) {
    if (n != 16)
      return RPG_INVALID;
    out->kind = RPG_CANCEL_REQUEST;
    out->cancel_pid = (int32_t)rpg_load_u32(buf + 8);
    out->cancel_key = (int32_t)rpg_load_u32(buf + 12);
    return RPG_OK;
  }
  if (code >> 16 != 3)
    return RPG_INVALID;

  /* name\0 value\0 ... \0: the list ends with an empty name. */
  if (n < 9 || buf[n - 1] != 0)
    return RPG_INVALID;
  out->kind = RPG_STARTUP;
  out->minor = (int)(code & 0xffff);
  out->params = buf + 8;
  out->params_len = n - 8;
  return RPG_OK;
}

const char *rpg_startup_param(const rpg_startup_t *s, const char *name) {
  if (s->kind != RPG_STARTUP)
    return NULL;
  const char *p = (const char *)s->params;
  const char *end = p + s->params_len;
  while (p < end && *p != '\0') {
    const char *key = p;
    p = memchr(p, 0, (size_t)(end - p));
    if (p == NULL || ++p >= end)
      return NULL;
    const char *value = p;
    p = memchr(p, 0, (size_t)(end - p));
    if (p == NULL)
      return NULL;
    p++;
    if (strcmp(key, name) == 0)
      return value;
  }
  return NULL;
}

int rpg_read_msg(const uint8_t *buf, size_t len, rpg_msg_t *out, size_t *used) {
  if (len < 5)
    return RPG_MORE;
  uint32_t n = rpg_load_u32(buf + 1);
  if (n < 4 || n > RPG_MAX_MSG)
    return RPG_INVALID;
  if (len - 1 < n)
    return RPG_MORE;
  out->type = (char)buf[0];
  out->body = buf + 5;
  out->len = n - 4;
  *used = (size_t)n + 1;
  return RPG_OK;
}

const char *rpg_msg_cstr(const rpg_msg_t *m) {
  if (m->len == 0 || memchr(m->body, 0, m->len) != m->body + m->len - 1)
    return NULL;
  return (const char *)m->body;
}

/* A cursor over a message body; `bad` once it has run past the end. */
typedef struct {
  const uint8_t *p;
  const uint8_t *end;
  bool bad;
} reader_t;

static const uint8_t *take(reader_t *r, size_t n) {
  if (r->bad || (size_t)(r->end - r->p) < n) {
    r->bad = true;
    return NULL;
  }
  const uint8_t *p = r->p;
  r->p += n;
  return p;
}

static const char *take_cstr(reader_t *r) {
  const uint8_t *nul = r->bad ? NULL : memchr(r->p, 0, (size_t)(r->end - r->p));
  if (nul == NULL) {
    r->bad = true;
    return NULL;
  }
  const char *s = (const char *)r->p;
  r->p = nul + 1;
  return s;
}

static int take_count(reader_t *r) {
  const uint8_t *p = take(r, 2);
  return p ? p[0] << 8 | p[1] : 0;
}

static bool done(const reader_t *r) { return !r->bad && r->p == r->end; }

bool rpg_read_parse(const rpg_msg_t *m, rpg_parse_t *out) {
  reader_t r = {m->body, m->body + m->len, false};
  out->name = take_cstr(&r);
  out->sql = take_cstr(&r);
  out->nparams = take_count(&r);
  out->oids = take(&r, (size_t)out->nparams * 4);
  return done(&r);
}

uint32_t rpg_parse_oid(const rpg_parse_t *p, int i) {
  return i < p->nparams ? rpg_load_u32(p->oids + (size_t)i * 4) : 0;
}

bool rpg_read_bind(const rpg_msg_t *m, rpg_bind_t *out) {
  reader_t r = {m->body, m->body + m->len, false};
  out->portal = take_cstr(&r);
  out->stmt = take_cstr(&r);
  out->nformats = take_count(&r);
  out->formats = take(&r, (size_t)out->nformats * 2);
  out->nparams = take_count(&r);
  out->params = r.p;
  out->seen = NULL;
  out->nseen = 0;
  for (int i = 0; i < out->nparams && !r.bad; i++) {
    const uint8_t *p = take(&r, 4);
    uint32_t n = p ? rpg_load_u32(p) : 0;
    if (n != UINT32_MAX)
      take(&r, n);
  }
  out->nresults = take_count(&r);
  out->results = take(&r, (size_t)out->nresults * 2);
  return done(&r) && (out->nformats <= 1 || out->nformats == out->nparams);
}

static int16_t format_at(const uint8_t *formats, int n, int i) {
  const uint8_t *p = n == 0 ? NULL : formats + (n == 1 ? 0 : (size_t)i * 2);
  return p != NULL && (n == 1 || i < n) ? (int16_t)(p[0] << 8 | p[1]) : 0;
}

int16_t rpg_bind_param(rpg_bind_t *b, int i, const uint8_t **data, size_t *len) {
  /* from where the last one asked for was found, when this is not before it */
  const uint8_t *p = b->seen != NULL && i >= b->nseen ? b->seen : b->params;
  for (int k = p == b->params ? 0 : b->nseen;; k++) {
    uint32_t n = rpg_load_u32(p);
    if (k == i) {
      b->seen = p;
      b->nseen = i;
      p += 4;
      *data = n == UINT32_MAX ? NULL : p;
      *len = n == UINT32_MAX ? 0 : n;
      return format_at(b->formats, b->nformats, i);
    }
    p += 4;
    if (n != UINT32_MAX)
      p += n;
  }
}

int16_t rpg_bind_result_format(const rpg_bind_t *b, int col) {
  return format_at(b->results, b->nresults, col);
}

bool rpg_read_target(const rpg_msg_t *m, rpg_target_t *out) {
  reader_t r = {m->body, m->body + m->len, false};
  const uint8_t *kind = take(&r, 1);
  out->kind = kind ? (char)*kind : 0;
  out->name = take_cstr(&r);
  return done(&r) && (out->kind == 'S' || out->kind == 'P');
}

bool rpg_read_execute(const rpg_msg_t *m, rpg_execute_t *out) {
  reader_t r = {m->body, m->body + m->len, false};
  out->portal = take_cstr(&r);
  const uint8_t *n = take(&r, 4);
  out->max_rows = n ? (int32_t)rpg_load_u32(n) : 0;
  return done(&r) && out->max_rows >= 0;
}
