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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);               \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

/* The buffer holds exactly these bytes. */
static void expect(const rpg_buf_t *b, const char *bytes, size_t n) {
  CHECK(!b->oom);
  CHECK(b->len == n);
  CHECK(memcmp(b->data, bytes, n) == 0);
}

static void test_backend(void) {
  rpg_buf_t b = {0};

  rpg_put_auth_ok(&b);
  expect(&b, "R\0\0\0\x08\0\0\0\0", 9);
  b.len = 0;

  rpg_put_auth_cleartext(&b);
  expect(&b, "R\0\0\0\x08\0\0\0\x03", 9);
  b.len = 0;

  rpg_put_param_status(&b, "a", "bc");
  expect(&b, "S\0\0\0\x09" "a\0bc\0", 10);
  b.len = 0;

  rpg_put_backend_key(&b, 1, 2);
  expect(&b, "K\0\0\0\x0c\0\0\0\x01\0\0\0\x02", 13);
  b.len = 0;

  rpg_put_ready(&b, 'I');
  expect(&b, "Z\0\0\0\x05I", 6);
  b.len = 0;

  rpg_put_command_complete(&b, "SELECT 1");
  expect(&b, "C\0\0\0\x0dSELECT 1\0", 14);
  b.len = 0;

  rpg_put_empty_query(&b);
  expect(&b, "I\0\0\0\x04", 5);
  b.len = 0;

  rpg_put_error(&b, "ERROR", "42601", "no");
  expect(&b, "E\0\0\0\x1eSERROR\0VERROR\0C42601\0Mno\0\0", 31);
  b.len = 0;

  size_t at = rpg_row_desc_begin(&b, 1);
  rpg_row_desc_field(&b, "x", 20, 8, -1, 0);
  rpg_msg_end(&b, at);
  expect(&b,
         "T\0\0\0\x1a\0\x01x\0\0\0\0\0\0\0\0\0\0\x14\0\x08\xff\xff\xff\xff\0\0",
         27);
  b.len = 0;

  at = rpg_data_row_begin(&b, 2);
  size_t v = rpg_value_begin(&b);
  rpg_put_bytes(&b, "42", 2);
  rpg_value_end(&b, v);
  rpg_value_null(&b);
  rpg_msg_end(&b, at);
  expect(&b, "D\0\0\0\x10\0\x02\0\0\0\x02" "42\xff\xff\xff\xff", 17);
  b.len = 0;

  rpg_put_i64(&b, 0x0102030405060708);
  expect(&b, "\x01\x02\x03\x04\x05\x06\x07\x08", 8);

  rpg_buf_free(&b);
}

static void test_startup(void) {
  rpg_startup_t s;
  size_t used = 0;

  const uint8_t ssl[] = {0, 0, 0, 8, 0x04, 0xd2, 0x16, 0x2f};
  CHECK(rpg_read_startup(ssl, 3, &s, &used) == RPG_MORE);
  CHECK(rpg_read_startup(ssl, 7, &s, &used) == RPG_MORE);
  CHECK(rpg_read_startup(ssl, 8, &s, &used) == RPG_OK);
  CHECK(s.kind == RPG_SSL_REQUEST && used == 8);

  const uint8_t cancel[] = {0, 0, 0, 16, 0x04, 0xd2, 0x16, 0x2e,
                            0, 0, 0, 7,  0,    0,    0,    9};
  CHECK(rpg_read_startup(cancel, sizeof cancel, &s, &used) == RPG_OK);
  CHECK(s.kind == RPG_CANCEL_REQUEST && s.cancel_pid == 7 && s.cancel_key == 9);

  const uint8_t start[] = "\0\0\0\x1d\0\x03\0\0user\0amy\0database\0d\0\0";
  CHECK(rpg_read_startup(start, sizeof start - 1, &s, &used) == RPG_OK);
  CHECK(s.kind == RPG_STARTUP && s.minor == 0 && used == 29);
  CHECK(strcmp(rpg_startup_param(&s, "user"), "amy") == 0);
  CHECK(strcmp(rpg_startup_param(&s, "database"), "d") == 0);
  CHECK(rpg_startup_param(&s, "options") == NULL);

  /* a value with no terminator before the final NUL is not read past */
  const uint8_t cut[] = "\0\0\0\x0d\0\x03\0\0user\0";
  CHECK(rpg_read_startup(cut, sizeof cut - 1, &s, &used) == RPG_OK);
  CHECK(rpg_startup_param(&s, "user") == NULL);

  const uint8_t v2[] = {0, 0, 0, 9, 0, 2, 0, 0, 0};
  CHECK(rpg_read_startup(v2, sizeof v2, &s, &used) == RPG_INVALID);
  const uint8_t tiny[] = {0, 0, 0, 7};
  CHECK(rpg_read_startup(tiny, sizeof tiny, &s, &used) == RPG_INVALID);
  const uint8_t huge[] = {0, 0, 0x27, 0x11};
  CHECK(rpg_read_startup(huge, sizeof huge, &s, &used) == RPG_INVALID);
  const uint8_t open[] = {0, 0, 0, 9, 0, 3, 0, 0, 'x'};
  CHECK(rpg_read_startup(open, sizeof open, &s, &used) == RPG_INVALID);
}

static void test_msg(void) {
  rpg_msg_t m;
  size_t used = 0;

  const uint8_t q[] = "Q\0\0\0\x0dSELECT 1\0X";
  CHECK(rpg_read_msg(q, 4, &m, &used) == RPG_MORE);
  CHECK(rpg_read_msg(q, 13, &m, &used) == RPG_MORE);
  CHECK(rpg_read_msg(q, sizeof q - 1, &m, &used) == RPG_OK);
  CHECK(m.type == 'Q' && m.len == 9 && used == 14);
  CHECK(strcmp(rpg_msg_cstr(&m), "SELECT 1") == 0);

  const uint8_t x[] = {'X', 0, 0, 0, 4};
  CHECK(rpg_read_msg(x, sizeof x, &m, &used) == RPG_OK);
  CHECK(m.type == 'X' && m.len == 0 && used == 5);
  CHECK(rpg_msg_cstr(&m) == NULL);

  const uint8_t inner[] = {'Q', 0, 0, 0, 7, 'a', 0, 0};
  CHECK(rpg_read_msg(inner, sizeof inner, &m, &used) == RPG_OK);
  CHECK(rpg_msg_cstr(&m) == NULL);

  const uint8_t shortlen[] = {'Q', 0, 0, 0, 3};
  CHECK(rpg_read_msg(shortlen, sizeof shortlen, &m, &used) == RPG_INVALID);
  const uint8_t longlen[] = {'Q', 0x10, 0, 0, 5};
  CHECK(rpg_read_msg(longlen, sizeof longlen, &m, &used) == RPG_INVALID);
}

#define MSG(bytes) ((rpg_msg_t){0, (const uint8_t *)(bytes), sizeof(bytes) - 1})

static void test_extended(void) {
  rpg_parse_t p;
  rpg_msg_t m = MSG("s1\0SELECT $1\0\0\2\0\0\0\x17\0\0\0\0");
  CHECK(rpg_read_parse(&m, &p));
  CHECK(strcmp(p.name, "s1") == 0 && strcmp(p.sql, "SELECT $1") == 0);
  CHECK(p.nparams == 2 && rpg_parse_oid(&p, 0) == 23 && rpg_parse_oid(&p, 1) == 0 &&
        rpg_parse_oid(&p, 2) == 0);
  m = MSG("\0;\0\0\0");
  CHECK(rpg_read_parse(&m, &p) && p.name[0] == '\0' && p.nparams == 0);
  m = MSG("\0;\0\0\1\0\0"); /* one type promised, half of it there */
  CHECK(!rpg_read_parse(&m, &p));
  m = MSG("\0;\0\0\0x"); /* bytes after the end */
  CHECK(!rpg_read_parse(&m, &p));
  m = MSG("abc"); /* no terminator */
  CHECK(!rpg_read_parse(&m, &p));

  rpg_bind_t b;
  const uint8_t *data;
  size_t len;
  /* portal "p", statement "s"; formats text, binary, text; three parameters:
   * "ab", four bytes, NULL; results: all binary */
  m = MSG("p\0s\0\0\3\0\0\0\1\0\0\0\3\0\0\0\2ab\0\0\0\4\0\0\0\7"
          "\xff\xff\xff\xff\0\1\0\1");
  CHECK(rpg_read_bind(&m, &b));
  CHECK(strcmp(b.portal, "p") == 0 && strcmp(b.stmt, "s") == 0 && b.nparams == 3);
  CHECK(rpg_bind_param(&b, 0, &data, &len) == 0 && len == 2 && memcmp(data, "ab", 2) == 0);
  CHECK(rpg_bind_param(&b, 1, &data, &len) == 1 && len == 4 && data[3] == 7);
  CHECK(rpg_bind_param(&b, 2, &data, &len) == 0 && data == NULL);
  /* in any order, though found fastest one after another */
  CHECK(rpg_bind_param(&b, 1, &data, &len) == 1 && len == 4 && data[3] == 7);
  CHECK(rpg_bind_param(&b, 0, &data, &len) == 0 && len == 2 && memcmp(data, "ab", 2) == 0);
  CHECK(rpg_bind_param(&b, 2, &data, &len) == 0 && data == NULL);
  CHECK(rpg_bind_param(&b, 2, &data, &len) == 0 && data == NULL);
  CHECK(rpg_bind_result_format(&b, 0) == 1 && rpg_bind_result_format(&b, 9) == 1);
  /* no formats: all text */
  m = MSG("\0\0\0\0\0\1\0\0\0\1x\0\0");
  CHECK(rpg_read_bind(&m, &b) && rpg_bind_param(&b, 0, &data, &len) == 0 && len == 1);
  CHECK(rpg_bind_result_format(&b, 0) == 0);
  /* a format for each of two results */
  m = MSG("\0\0\0\0\0\0\0\2\0\1\0\0");
  CHECK(rpg_read_bind(&m, &b) && rpg_bind_result_format(&b, 0) == 1 &&
        rpg_bind_result_format(&b, 1) == 0 && rpg_bind_result_format(&b, 2) == 0);
  /* a parameter longer than the message */
  m = MSG("\0\0\0\0\0\1\0\0\0\x09x\0\0");
  CHECK(!rpg_read_bind(&m, &b));
  /* two formats for one parameter */
  m = MSG("\0\0\0\2\0\0\0\0\0\1\0\0\0\1x\0\0");
  CHECK(!rpg_read_bind(&m, &b));

  rpg_target_t t;
  m = MSG("Sname\0");
  CHECK(rpg_read_target(&m, &t) && t.kind == 'S' && strcmp(t.name, "name") == 0);
  m = MSG("P\0");
  CHECK(rpg_read_target(&m, &t) && t.kind == 'P' && t.name[0] == '\0');
  m = MSG("X\0");
  CHECK(!rpg_read_target(&m, &t));
  m = MSG("");
  CHECK(!rpg_read_target(&m, &t));

  rpg_execute_t e;
  m = MSG("p\0\0\0\0\x0a");
  CHECK(rpg_read_execute(&m, &e) && strcmp(e.portal, "p") == 0 && e.max_rows == 10);
  m = MSG("\0\xff\xff\xff\xff");
  CHECK(!rpg_read_execute(&m, &e));
  m = MSG("\0\0\0");
  CHECK(!rpg_read_execute(&m, &e));

  rpg_buf_t out = {0};
  rpg_put_parse_complete(&out);
  /* More parameters than a signed 16-bit count holds. */
  uint32_t *many = calloc(40000, sizeof *many);
  rpg_buf_t wide = {0};
  rpg_put_param_desc(&wide, many, 40000);
  CHECK(wide.len == 1 + 4 + 2 + 40000 * 4 && wide.data[5] == 0x9C && wide.data[6] == 0x40);
  rpg_buf_free(&wide);
  free(many);
  rpg_put_param_desc(&out, (uint32_t[]){23, 25}, 2);
  rpg_put_no_data(&out);
  CHECK(out.len == 5 + 15 + 5 &&
        memcmp(out.data, "1\0\0\0\4t\0\0\0\x0e\0\2\0\0\0\x17\0\0\0\x19n\0\0\0\4",
               25) == 0);
  rpg_buf_free(&out);
}

int main(void) {
  test_extended();
  test_backend();
  test_startup();
  test_msg();
  printf("wire: ok\n");
  return 0;
}
