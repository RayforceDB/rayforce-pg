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
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
  /* A value with fewer digits than its type can keep always reads back at
   * the first precision; a subnormal has fewer digits of its own. */
  bool subnormal = v != 0 && fabs(v) < (single ? FLT_MIN : DBL_MIN);
  for (int prec = subnormal ? 1 : single ? 6 : 15; prec <= max; prec++) {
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

int8_t rpg_oid_type(uint32_t oid) {
  switch (oid) {
  case RPG_OID_BOOL:
    return RAY_BOOL;
  case RPG_OID_INT2:
    return RAY_I16;
  case RPG_OID_INT4:
    return RAY_I32;
  case RPG_OID_INT8:
    return RAY_I64;
  case RPG_OID_FLOAT4:
    return RAY_F32;
  case RPG_OID_FLOAT8:
    return RAY_F64;
  case RPG_OID_TEXT:
  case RPG_OID_VARCHAR:
  case RPG_OID_BPCHAR:
    return RAY_STR;
  case RPG_OID_DATE:
    return RAY_DATE;
  case RPG_OID_TIME:
    return RAY_TIME;
  case RPG_OID_TIMESTAMP:
    return RAY_TIMESTAMP;
  case RPG_OID_INTERVAL:
    return RAY_TIMESPAN;
  case RPG_OID_UUID:
    return RAY_GUID;
  default:
    return 0;
  }
}

static bool is_int_oid(uint32_t oid) {
  return oid == RPG_OID_INT2 || oid == RPG_OID_INT4 || oid == RPG_OID_INT8;
}

static bool is_float_oid(uint32_t oid) {
  return oid == RPG_OID_FLOAT4 || oid == RPG_OID_FLOAT8;
}

bool rpg_put_value(rpg_buf_t *b, ray_t *col, int64_t i, uint32_t oid,
                   int16_t format) {
  uint32_t own = rpg_type_oid(col->type);
  bool widen = is_int_oid(own) && is_float_oid(oid);
  if (own == 0 || (oid != own && oid != RPG_OID_TEXT && !widen &&
                   !(is_int_oid(own) && is_int_oid(oid)) &&
                   !(is_float_oid(own) && is_float_oid(oid))))
    return false;
  if (ray_vec_is_null(col, i)) {
    rpg_value_null(b);
    return true;
  }
  if (format == 0 || oid == RPG_OID_TEXT) {
    if (!widen) {
      rpg_put_text(b, col, i);
      return true;
    }
    char s[32];
    int n = fmt_float(s, sizeof s, (double)ray_vec_get_i64(col, i),
                      oid == RPG_OID_FLOAT4);
    size_t at = rpg_value_begin(b);
    rpg_put_bytes(b, s, (size_t)n);
    rpg_value_end(b, at);
    return true;
  }

  int64_t v = is_float_oid(own) ? 0 : col->type == RAY_GUID ? 0
                                                            : ray_vec_get_i64(col, i);
  double f = is_float_oid(own) ? ray_vec_get_f64(col, i) : (double)v;
  if ((oid == RPG_OID_INT2 && v != (int16_t)v) ||
      (oid == RPG_OID_INT4 && v != (int32_t)v))
    return false;
  size_t at = rpg_value_begin(b);
  switch (oid) {
  case RPG_OID_BOOL:
    rpg_put_u8(b, v != 0);
    break;
  case RPG_OID_INT2:
    rpg_put_i16(b, (int16_t)v);
    break;
  case RPG_OID_INT4:
  case RPG_OID_DATE: /* days from 2000-01-01, as rayforce counts them */
    rpg_put_i32(b, (int32_t)v);
    break;
  case RPG_OID_INT8:
    rpg_put_i64(b, v);
    break;
  case RPG_OID_FLOAT4: {
    float g = (float)f;
    uint32_t bits;
    memcpy(&bits, &g, sizeof bits);
    rpg_put_i32(b, (int32_t)bits);
    break;
  }
  case RPG_OID_FLOAT8: {
    uint64_t bits;
    memcpy(&bits, &f, sizeof bits);
    rpg_put_i64(b, (int64_t)bits);
    break;
  }
  case RPG_OID_TIME: /* microseconds */
    rpg_put_i64(b, v * 1000);
    break;
  case RPG_OID_TIMESTAMP: /* microseconds from 2000-01-01 */
    rpg_put_i64(b, floor_div(v, 1000));
    break;
  case RPG_OID_INTERVAL: /* microseconds, days, months */
    rpg_put_i64(b, v / 1000);
    rpg_put_i32(b, 0);
    rpg_put_i32(b, 0);
    break;
  case RPG_OID_UUID:
    rpg_put_bytes(b, ray_vec_get(col, i), 16);
    break;
  }
  rpg_value_end(b, at);
  return true;
}

static int64_t load_be(const uint8_t *p, size_t n) {
  uint64_t v = (p[0] & 0x80) ? ~UINT64_C(0) : 0;
  for (size_t i = 0; i < n; i++)
    v = v << 8 | p[i];
  return (int64_t)v;
}

bool rpg_binary_text(uint32_t oid, const uint8_t *data, size_t len,
                     rpg_buf_t *out) {
  static const struct {
    uint32_t oid;
    size_t len;
  } sizes[] = {
      {RPG_OID_BOOL, 1},   {RPG_OID_INT2, 2},   {RPG_OID_INT4, 4},
      {RPG_OID_INT8, 8},   {RPG_OID_FLOAT4, 4}, {RPG_OID_FLOAT8, 8},
      {RPG_OID_DATE, 4},   {RPG_OID_TIME, 8},   {RPG_OID_TIMESTAMP, 8},
      {RPG_OID_UUID, 16},
  };
  char s[64];
  size_t n = 0;
  /* An array of one dimension, as its text: {1,2,"a b",NULL}. */
  static const uint32_t arrays[][2] = {
      {1000, RPG_OID_BOOL},  {1005, RPG_OID_INT2},   {1007, RPG_OID_INT4},
      {1016, RPG_OID_INT8},  {1021, RPG_OID_FLOAT4}, {1022, RPG_OID_FLOAT8},
      {1009, RPG_OID_TEXT},  {1015, RPG_OID_VARCHAR}, {1182, RPG_OID_DATE},
      {1183, RPG_OID_TIME},  {1115, RPG_OID_TIMESTAMP}, {2951, RPG_OID_UUID},
  };
  for (size_t k = 0; k < sizeof arrays / sizeof *arrays; k++) {
    if (arrays[k][0] != oid)
      continue;
    if (len < 12)
      return false;
    int64_t dims = load_be(data, 4), of = load_be(data + 8, 4);
    int64_t count = 0;
    if (dims < 0 || dims > 1 || (uint32_t)of != arrays[k][1] || len < 12 + (size_t)dims * 8)
      return false;
    if (dims == 1)
      count = load_be(data + 12, 4);
    size_t at = 12 + (size_t)dims * 8;
    rpg_put_bytes(out, "{", 1);
    for (int64_t i = 0; i < count; i++) {
      if (len - at < 4)
        return false;
      int64_t size = (int32_t)load_be(data + at, 4);
      at += 4;
      rpg_put_bytes(out, ",", i ? 1 : 0);
      if (size < 0) {
        rpg_put_bytes(out, "NULL", 4);
        continue;
      }
      if ((size_t)size > len - at)
        return false;
      rpg_buf_t one = {0};
      bool ok = rpg_binary_text((uint32_t)of, data + at, (size_t)size, &one) && !one.oom;
      rpg_put_bytes(out, "\"", ok ? 1 : 0);
      for (size_t c = 0; ok && c < one.len; c++) {
        if (one.data[c] == '"' || one.data[c] == '\\')
          rpg_put_bytes(out, "\\", 1);
        rpg_put_bytes(out, one.data + c, 1);
      }
      rpg_put_bytes(out, "\"", ok ? 1 : 0);
      rpg_buf_free(&one);
      if (!ok)
        return false;
      at += (size_t)size;
    }
    rpg_put_bytes(out, "}", 1);
    return at == len;
  }
  if (oid == RPG_OID_TEXT || oid == RPG_OID_VARCHAR || oid == RPG_OID_BPCHAR ||
      oid == RPG_OID_UNKNOWN) {
    if (memchr(data, 0, len) != NULL)
      return false;
    rpg_put_bytes(out, data, len);
    return true;
  }
  size_t want = 0;
  for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++)
    if (sizes[k].oid == oid)
      want = sizes[k].len;
  if (want == 0 || len != want)
    return false;

  int64_t v = oid == RPG_OID_UUID ? 0 : load_be(data, len);
  switch (oid) {
  case RPG_OID_BOOL:
    n = (size_t)snprintf(s, sizeof s, "%s", v ? "true" : "false");
    break;
  case RPG_OID_INT2:
  case RPG_OID_INT4:
  case RPG_OID_INT8:
    n = (size_t)snprintf(s, sizeof s, "%" PRId64, v);
    break;
  case RPG_OID_FLOAT4: {
    uint32_t bits = (uint32_t)v;
    float g;
    memcpy(&g, &bits, sizeof g);
    n = (size_t)fmt_float(s, sizeof s, g, true);
    break;
  }
  case RPG_OID_FLOAT8: {
    double g;
    memcpy(&g, &v, sizeof g);
    n = (size_t)fmt_float(s, sizeof s, g, false);
    break;
  }
  case RPG_OID_DATE:
    n = (size_t)fmt_date(s, sizeof s, v);
    break;
  case RPG_OID_TIME:
    if (v < 0 || v > INT64_C(86400000000))
      return false;
    n = (size_t)fmt_time_us(s, sizeof s, v, 6);
    break;
  case RPG_OID_TIMESTAMP: {
    int64_t days = floor_div(v, INT64_C(86400000000));
    n = (size_t)fmt_date(s, sizeof s, days);
    s[n++] = ' ';
    /* not v less the days: the days of the least timestamps are below int64 */
    int64_t us = v % INT64_C(86400000000);
    n += (size_t)fmt_time_us(s + n, sizeof s - n, us < 0 ? us + INT64_C(86400000000) : us, 6);
    break;
  }
  case RPG_OID_UUID:
    for (int k = 0; k < 16; k++) {
      if (k == 4 || k == 6 || k == 8 || k == 10)
        s[n++] = '-';
      n += (size_t)snprintf(s + n, sizeof s - n, "%02x", data[k]);
    }
    break;
  }
  rpg_put_bytes(out, s, n);
  return true;
}

const char *rpg_error_sqlstate(const char *ray_code) {
  static const struct {
    const char *code;
    const char *sqlstate;
  } map[] = {
      {"oom", "53200"},        /* out_of_memory */
      {"memory", "53200"},
      {"reserve", "53200"},
      {"limit", "54000"},      /* program_limit_exceeded */
      {"type", "42804"},       /* datatype_mismatch */
      {"schema", "42804"},
      {"domain", "22023"},     /* invalid_parameter_value */
      {"value", "22023"},
      {"length", "22023"},
      {"rank", "22023"},
      {"range", "22003"},      /* numeric_value_out_of_range */
      {"index", "22003"},
      {"arity", "42883"},      /* undefined_function */
      {"name", "42704"},       /* undefined_object */
      {"parse", "42601"},      /* syntax_error */
      {"nyi", "0A000"},        /* feature_not_supported */
      {"cancel", "57014"},     /* query_canceled */
      {"access", "42501"},     /* insufficient_privilege */
      {"restricted", "42501"},
      {"io", "58030"},         /* io_error */
      {"corrupt", "XX001"},    /* data_corrupted */
  };
  for (size_t i = 0; i < sizeof map / sizeof *map; i++)
    if (strcmp(ray_code, map[i].code) == 0)
      return map[i].sqlstate;
  return "XX000";
}
