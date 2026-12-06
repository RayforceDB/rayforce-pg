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

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

uint32_t rpg_type_oid(int8_t ray_type) {
  switch (ray_type) {
  case RAY_BOOL:
    return RPG_OID_BOOL;
  case RAY_U8:
  case RAY_I16:
    return RPG_OID_INT2;
  case RAY_I32:
    return RPG_OID_INT4;
  case RAY_I64:
    return RPG_OID_INT8;
  case RAY_F32:
    return RPG_OID_FLOAT4;
  case RAY_F64:
    return RPG_OID_FLOAT8;
  case RAY_DATE:
    return RPG_OID_DATE;
  case RAY_TIME:
    return RPG_OID_TIME;
  case RAY_TIMESTAMP:
    return RPG_OID_TIMESTAMP;
  case RAY_TIMESPAN:
    return RPG_OID_INTERVAL;
  case RAY_GUID:
    return RPG_OID_UUID;
  case RAY_SYM:
  case RAY_STR:
    return RPG_OID_TEXT;
  default:
    return 0;
  }
}

int16_t rpg_type_len(uint32_t oid) {
  switch (oid) {
  case RPG_OID_BOOL:
    return 1;
  case RPG_OID_INT2:
    return 2;
  case RPG_OID_INT4:
  case RPG_OID_FLOAT4:
  case RPG_OID_DATE:
    return 4;
  case RPG_OID_INT8:
  case RPG_OID_FLOAT8:
  case RPG_OID_TIME:
  case RPG_OID_TIMESTAMP:
    return 8;
  case RPG_OID_INTERVAL:
  case RPG_OID_UUID:
    return 16;
  default:
    return -1;
  }
}

static int64_t floor_div(int64_t a, int64_t b) {
  return a / b - (a % b < 0);
}

/* A day count from 2000-01-01 as a proleptic Gregorian date; a year before
 * 1 is written as PostgreSQL writes it, with BC. */
static int fmt_date(char *out, size_t cap, int64_t days) {
  int64_t z = days + 730425; /* days from 0000-03-01 */
  int64_t era = floor_div(z, 146097);
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  int d = (int)(doy - (153 * mp + 2) / 5 + 1);
  int m = (int)(mp < 10 ? mp + 3 : mp - 9);
  int64_t y = yoe + era * 400 + (m <= 2);
  if (y > 0)
    return snprintf(out, cap, "%04" PRId64 "-%02d-%02d", y, m, d);
  return snprintf(out, cap, "%04" PRId64 "-%02d-%02d BC", 1 - y, m, d);
}

/* ".ffffff" without trailing zeros, nothing for a whole second. */
static int fmt_fraction(char *out, size_t cap, int64_t frac, int digits) {
  if (frac == 0)
    return 0;
  int n = snprintf(out, cap, ".%0*" PRId64, digits, frac);
  while (out[n - 1] == '0')
    out[--n] = '\0';
  return n;
}

static int fmt_time_us(char *out, size_t cap, int64_t us, int frac_digits) {
  int64_t s = us / 1000000;
  int n = snprintf(out, cap, "%02" PRId64 ":%02d:%02d", s / 3600,
                   (int)(s / 60 % 60), (int)(s % 60));
  int64_t frac = us % 1000000;
  if (frac_digits == 3)
    frac /= 1000;
  return n + fmt_fraction(out + n, cap - (size_t)n, frac, frac_digits);
}

/* The shortest text that reads back as the same value. */
static int fmt_float(char *out, size_t cap, double v, bool single) {
  if (isnan(v))
    return snprintf(out, cap, "NaN");
  if (isinf(v))
    return snprintf(out, cap, v < 0 ? "-Infinity" : "Infinity");
  int max = single ? 9 : 17;
  int n = 0;
  for (int prec = single ? 6 : 15; prec <= max; prec++) {
    n = snprintf(out, cap, "%.*g", prec, v);
    if (single ? strtof(out, NULL) == (float)v : strtod(out, NULL) == v)
      break;
  }
  return n;
}

void rpg_put_text(rpg_buf_t *b, ray_t *col, int64_t i) {
  if (ray_vec_is_null(col, i)) {
    rpg_value_null(b);
    return;
  }

  char s[64];
  const char *p = s;
  size_t n = 0;

  switch (col->type) {
  case RAY_BOOL:
    s[0] = ray_vec_get_i64(col, i) ? 't' : 'f';
    n = 1;
    break;
  case RAY_U8:
  case RAY_I16:
  case RAY_I32:
  case RAY_I64:
    n = (size_t)snprintf(s, sizeof s, "%" PRId64, ray_vec_get_i64(col, i));
    break;
  case RAY_F32:
  case RAY_F64:
    n = (size_t)fmt_float(s, sizeof s, ray_vec_get_f64(col, i),
                          col->type == RAY_F32);
    break;
  case RAY_DATE:
    n = (size_t)fmt_date(s, sizeof s, ray_vec_get_i64(col, i));
    break;
  case RAY_TIME:
    n = (size_t)fmt_time_us(s, sizeof s, ray_vec_get_i64(col, i) * 1000, 3);
    break;
  case RAY_TIMESTAMP: {
    int64_t us = floor_div(ray_vec_get_i64(col, i), 1000);
    int64_t days = floor_div(us, INT64_C(86400000000));
    n = (size_t)fmt_date(s, sizeof s, days);
    s[n++] = ' ';
    n += (size_t)fmt_time_us(s + n, sizeof s - n,
                             us - days * INT64_C(86400000000), 6);
    break;
  }
  case RAY_TIMESPAN: {
    int64_t us = ray_vec_get_i64(col, i) / 1000;
    if (us < 0)
      s[n++] = '-';
    n += (size_t)fmt_time_us(s + n, sizeof s - n, us < 0 ? -us : us, 6);
    break;
  }
  case RAY_GUID: {
    const uint8_t *g = ray_vec_get(col, i);
    for (int k = 0; k < 16; k++) {
      if (k == 4 || k == 6 || k == 8 || k == 10)
        s[n++] = '-';
      n += (size_t)snprintf(s + n, sizeof s - n, "%02x", g[k]);
    }
    break;
  }
  case RAY_SYM: {
    ray_t *str = ray_sym_domain_str(ray_sym_vec_domain(col),
                                    ray_vec_get_sym_id(col, i));
    p = ray_str_ptr(str);
    n = ray_str_len(str);
    break;
  }
  case RAY_STR:
    p = ray_str_vec_get(col, i, &n);
    break;
  }

  size_t at = rpg_value_begin(b);
  rpg_put_bytes(b, p, n);
  rpg_value_end(b, at);
}
