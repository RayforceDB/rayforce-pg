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


#include "rpg_types.h"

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

/* The vector `src` evaluates to is sent as `oid`, and its elements read as
 * the texts given, NULL for a null. */
static void expect(const char *src, uint32_t oid, int n, const char **texts) {
  ray_t *v = ray_eval_str(src);
  if (v == NULL || RAY_IS_ERR(v) || rpg_type_oid(v->type) != oid ||
      ray_len(v) != n) {
    fprintf(stderr, "types: %s: not %d values of type %u\n", src, n, oid);
    exit(1);
  }
  for (int i = 0; i < n; i++) {
    rpg_buf_t b = {0};
    rpg_put_text(&b, v, i);
    CHECK(!b.oom && b.len >= 4);
    const char *want = texts[i];
    int ok = want == NULL
                 ? b.len == 4 && memcmp(b.data, "\xff\xff\xff\xff", 4) == 0
                 : b.len == 4 + strlen(want) && b.data[3] == strlen(want) &&
                       memcmp(b.data + 4, want, strlen(want)) == 0;
    if (!ok) {
      fprintf(stderr, "types: %s [%d]: got '%.*s', want '%s'\n", src, i,
              (int)(b.len - 4), (const char *)b.data + 4,
              want ? want : "NULL");
      exit(1);
    }
    rpg_buf_free(&b);

    /* The binary form, read back, is the same text. */
    rpg_buf_t bin = {0}, back = {0};
    CHECK(rpg_put_value(&bin, v, i, oid, 1) && !bin.oom && bin.len >= 4);
    if (want == NULL) {
      CHECK(bin.len == 4 && memcmp(bin.data, "\xff\xff\xff\xff", 4) == 0);
    } else if (oid != RPG_OID_INTERVAL) {
      CHECK(rpg_binary_text(oid, bin.data + 4, bin.len - 4, &back));
      /* a time of day reads back to the microsecond, a bool as a word */
      const char *text = oid == RPG_OID_BOOL ? (*want == 't' ? "true" : "false")
                                             : want;
      if (back.len != strlen(text) || memcmp(back.data, text, back.len) != 0) {
        fprintf(stderr, "types: %s [%d]: binary reads back '%.*s', want '%s'\n",
                src, i, (int)back.len, (const char *)back.data, text);
        exit(1);
      }
    }
    rpg_buf_free(&bin);
    rpg_buf_free(&back);
  }
  ray_release(v);
}

/* Element 0 of the vector `src` evaluates to, sent as `oid` in `format`, is
 * the n bytes given; n < 0: it cannot be sent so. */
static void sends(const char *src, uint32_t oid, int16_t format,
                  const char *bytes, int n) {
  ray_t *v = ray_eval_str(src);
  CHECK(v != NULL && !RAY_IS_ERR(v));
  rpg_buf_t b = {0};
  bool ok = rpg_put_value(&b, v, 0, oid, format);
  if (ok != (n >= 0) || (ok && (b.len != 4 + (size_t)n ||
                                memcmp(b.data + 4, bytes, (size_t)n) != 0))) {
    fprintf(stderr, "types: %s as %u in format %d: wrong bytes\n", src, oid, format);
    exit(1);
  }
  rpg_buf_free(&b);
  ray_release(v);
}

#define EXPECT(src, oid, ...)                                                  \
  do {                                                                         \
    const char *t[] = {__VA_ARGS__};                                           \
    expect(src, oid, (int)(sizeof t / sizeof *t), t);                          \
  } while (0)

int main(void) {
  ray_runtime_t *rt = ray_runtime_create(0, NULL);
  CHECK(rt != NULL);

  EXPECT("[true false]", RPG_OID_BOOL, "t", "f");
  EXPECT("(as 'U8 [0 255])", RPG_OID_INT2, "0", "255");
  EXPECT("(as 'I16 [-7 0N])", RPG_OID_INT2, "-7", NULL);
  EXPECT("[1i -2147483647i 0Ni]", RPG_OID_INT4, "1", "-2147483647", NULL);
  EXPECT("[9223372036854775807 0Nl]", RPG_OID_INT8, "9223372036854775807",
         NULL);
  EXPECT("(as 'F32 [1.5 0.1])", RPG_OID_FLOAT4, "1.5", "0.1");
  EXPECT("[5e-324 2.5e-310 1.7976931348623157e308]", RPG_OID_FLOAT8, "5e-324", "2.5e-310",
         "1.7976931348623157e+308");
  EXPECT("[0.1 1e300 -2.5 0Nf]", RPG_OID_FLOAT8, "0.1", "1e+300", "-2.5",
         NULL);
  EXPECT("[2000.01.01 2026.07.10 1999.12.31 1900.03.01 0Nd]", RPG_OID_DATE,
         "2000-01-01", "2026-07-10", "1999-12-31", "1900-03-01", NULL);
  EXPECT("[09:30:00.123 00:00:00.000 23:59:59.500 0Nt]", RPG_OID_TIME,
         "09:30:00.123", "00:00:00", "23:59:59.5", NULL);
  EXPECT("[2026.07.10D09:30:00.123456789 2000.01.01D00:00:00.000000000 "
         "1999.12.31D23:59:59.999999999 0Np]",
         RPG_OID_TIMESTAMP, "2026-07-10 09:30:00.123456", "2000-01-01 00:00:00",
         "1999-12-31 23:59:59.999999", NULL);
  EXPECT("(as 'TIMESPAN [1000000000 -1500000000 360000000000000 999 0Nl])",
         RPG_OID_INTERVAL, "00:00:01", "-00:00:01.5", "100:00:00", "00:00:00",
         NULL);
  EXPECT("(as 'SYM [\"x\" \"\"])", RPG_OID_TEXT, "x", NULL);
  EXPECT("[\"hello\" \"\" \"a longer string than fits inline\"]", RPG_OID_TEXT,
         "hello", NULL, "a longer string than fits inline");
  EXPECT("(as 'GUID [\"e49a3eb4-5a61-488a-a195-b430d0cce14c\"])", RPG_OID_UUID,
         "e49a3eb4-5a61-488a-a195-b430d0cce14c");

  sends("[1 2]", RPG_OID_INT8, 1, "\0\0\0\0\0\0\0\1", 8);
  sends("[-2]", RPG_OID_INT4, 1, "\xff\xff\xff\xfe", 4);
  sends("[70000]", RPG_OID_INT2, 1, NULL, -1);
  sends("[3]", RPG_OID_FLOAT8, 1, "\x40\x08\0\0\0\0\0\0", 8);
  sends("[3]", RPG_OID_FLOAT8, 0, "3", 1);
  sends("[3i]", RPG_OID_INT8, 0, "3", 1);
  sends("[1.5]", RPG_OID_FLOAT4, 1, "\x3f\xc0\0\0", 4);
  sends("[1.5]", RPG_OID_INT8, 1, NULL, -1);
  sends("[7]", RPG_OID_TEXT, 1, "7", 1);
  sends("[2000.01.02]", RPG_OID_DATE, 1, "\0\0\0\1", 4);
  sends("[2000.01.02]", RPG_OID_TEXT, 1, "2000-01-02", 10);
  sends("[2000.01.02]", RPG_OID_INT4, 1, NULL, -1);
  sends("[true]", RPG_OID_BOOL, 1, "\1", 1);
  sends("[2000.01.01D00:00:00.000001999]", RPG_OID_TIMESTAMP, 1,
        "\0\0\0\0\0\0\0\1", 8);
  sends("[00:00:00.001]", RPG_OID_TIME, 1, "\0\0\0\0\0\0\x03\xe8", 8);
  sends("(as 'TIMESPAN [1000000])", RPG_OID_INTERVAL, 1,
        "\0\0\0\0\0\0\x03\xe8\0\0\0\0\0\0\0\0", 16);
  sends("[\"abc\"]", RPG_OID_TEXT, 1, "abc", 3);

  rpg_buf_t t = {0};
  CHECK(!rpg_binary_text(RPG_OID_INT4, (const uint8_t *)"\0\0", 2, &t));
  CHECK(!rpg_binary_text(RPG_OID_INTERVAL, (const uint8_t *)"", 0, &t));
  CHECK(!rpg_binary_text(RPG_OID_TEXT, (const uint8_t *)"a\0b", 3, &t));
  CHECK(rpg_binary_text(RPG_OID_VARCHAR, (const uint8_t *)"ab", 2, &t) &&
        t.len == 2 && memcmp(t.data, "ab", 2) == 0);
  rpg_buf_free(&t);
  /* The least and the greatest of a type, as a client may send them: read
   * without overflow, whatever the text. */
  static const uint32_t all[] = {RPG_OID_INT2, RPG_OID_INT4,  RPG_OID_INT8, RPG_OID_FLOAT4,
                                 RPG_OID_FLOAT8, RPG_OID_DATE, RPG_OID_TIME, RPG_OID_TIMESTAMP};
  for (size_t k = 0; k < sizeof all / sizeof *all; k++)
    for (int fill = 0; fill < 2; fill++) {
      uint8_t edge[8];
      memset(edge, fill ? 0xFF : 0x00, sizeof edge);
      edge[0] = fill ? 0x7F : 0x80;
      size_t width = all[k] == RPG_OID_INT2 ? 2
                     : all[k] == RPG_OID_INT4 || all[k] == RPG_OID_FLOAT4 || all[k] == RPG_OID_DATE
                           ? 4
                           : 8;
      rpg_binary_text(all[k], edge, width, &t);
    }
  rpg_buf_free(&t);
  CHECK(rpg_oid_type(RPG_OID_INT4) == RAY_I32 && rpg_oid_type(RPG_OID_VARCHAR) == RAY_STR &&
        rpg_oid_type(RPG_OID_UNKNOWN) == 0);

  CHECK(strcmp(rpg_error_sqlstate("type"), "42804") == 0);
  CHECK(strcmp(rpg_error_sqlstate("restricted"), "42501") == 0);
  CHECK(strcmp(rpg_error_sqlstate("cancel"), "57014") == 0);
  CHECK(strcmp(rpg_error_sqlstate("no such code"), "XX000") == 0);
  ray_t *err = ray_eval_str("(+ 1 \"a\")");
  CHECK(RAY_IS_ERR(err) && strcmp(rpg_error_sqlstate(ray_err_code(err)), "42804") == 0);
  ray_error_free(err);
  err = ray_eval_str("(nope 1)");
  CHECK(RAY_IS_ERR(err) && strcmp(rpg_error_sqlstate(ray_err_code(err)), "42704") == 0);
  ray_error_free(err);

  CHECK(rpg_type_oid(RAY_LIST) == 0);
  CHECK(rpg_type_len(RPG_OID_TEXT) == -1 && rpg_type_len(RPG_OID_INT8) == 8);

  ray_runtime_destroy(rt);
  printf("types: ok\n");
  return 0;
}
