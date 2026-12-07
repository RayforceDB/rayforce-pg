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

/* Fuzz target: whatever bytes a client sends are read as messages, and every
 * part of a message that is found is looked at, within the bytes given. */

#include "rpg_types.h"
#include "rpg_wire.h"

#include <stdlib.h>
#include <string.h>

static volatile size_t sink;

static void touch(const char *s) {
  if (s != NULL)
    sink += strlen(s);
}

static void message(const rpg_msg_t *m) {
  rpg_parse_t p;
  rpg_bind_t b;
  rpg_target_t t;
  rpg_execute_t e;
  touch(rpg_msg_cstr(m));
  if (rpg_read_parse(m, &p)) {
    touch(p.name);
    touch(p.sql);
    for (int i = 0; i < p.nparams; i++)
      sink += rpg_parse_oid(&p, i);
  }
  if (rpg_read_bind(m, &b)) {
    static const uint32_t oids[] = {RPG_OID_BOOL,   RPG_OID_INT2, RPG_OID_INT4,
                                    RPG_OID_INT8,   RPG_OID_FLOAT4, RPG_OID_FLOAT8,
                                    RPG_OID_DATE,   RPG_OID_TIME, RPG_OID_TIMESTAMP,
                                    RPG_OID_UUID,   RPG_OID_TEXT, RPG_OID_INTERVAL};
    touch(b.portal);
    touch(b.stmt);
    for (int i = 0; i < b.nparams; i++) {
      const uint8_t *data;
      size_t len;
      sink += (size_t)rpg_bind_param(&b, i, &data, &len);
      for (size_t k = 0; data != NULL && k < len; k++)
        sink += data[k];
      for (size_t k = 0; data != NULL && k < sizeof oids / sizeof *oids; k++) {
        rpg_buf_t text = {0};
        if (rpg_binary_text(oids[k], data, len, &text))
          for (size_t j = 0; j < text.len; j++)
            sink += text.data[j];
        rpg_buf_free(&text);
      }
    }
    for (int i = 0; i < b.nresults + 1; i++)
      sink += (size_t)rpg_bind_result_format(&b, i);
  }
  if (rpg_read_target(m, &t))
    touch(t.name);
  if (rpg_read_execute(m, &e))
    touch(e.portal);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  /* A copy of the exact size, so that a read past it is seen. */
  uint8_t *buf = malloc(size ? size : 1);
  memcpy(buf, data, size);
  rpg_startup_t s;
  size_t used = 0, off = 0;
  if (rpg_read_startup(buf, size, &s, &used) == RPG_OK) {
    if (s.kind == RPG_STARTUP) {
      touch(rpg_startup_param(&s, "user"));
      touch(rpg_startup_param(&s, "database"));
    }
    off = used;
  }
  rpg_msg_t m;
  while (off < size && rpg_read_msg(buf + off, size - off, &m, &used) == RPG_OK) {
    message(&m);
    off += used;
  }
  free(buf);
  return 0;
}
