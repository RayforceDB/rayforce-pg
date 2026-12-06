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
  }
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

  CHECK(rpg_type_oid(RAY_LIST) == 0);
  CHECK(rpg_type_len(RPG_OID_TEXT) == -1 && rpg_type_len(RPG_OID_INT8) == 8);

  ray_runtime_destroy(rt);
  printf("types: ok\n");
  return 0;
}
