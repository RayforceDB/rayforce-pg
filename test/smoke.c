/* Both dependencies link and answer. */

#include <rayforce.h>
#include <pg_query.h>

#include <stdio.h>

int main(void) {
  PgQueryParseResult parsed = pg_query_parse("SELECT 1");
  if (parsed.error) {
    fprintf(stderr, "pg_query: %s\n", parsed.error->message);
    return 1;
  }
  pg_query_free_parse_result(parsed);

  ray_runtime_t *rt = ray_runtime_create(0, NULL);
  if (!rt) {
    fprintf(stderr, "rayforce: no runtime\n");
    return 1;
  }
  ray_t *v = ray_eval_str("(+ 1 2)");
  int ok = v && !RAY_IS_ERR(v) && v->type == -RAY_I64 && v->i64 == 3;
  if (v && !RAY_IS_ERR(v))
    ray_release(v);
  ray_runtime_destroy(rt);
  if (!ok) {
    fprintf(stderr, "rayforce: (+ 1 2) is not 3\n");
    return 1;
  }

  printf("rayforce %s, postgres parser %s\n", ray_version_string(), PG_VERSION);
  return 0;
}
