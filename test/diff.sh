#!/bin/sh
# Differential: every statement of test/diff/queries.sql answers the same
# from PostgreSQL and from rayforce-pg, and every one of test/diff/divergent.sql
# differently, as test/diff/divergent.out has it.
#   test/diff.sh RAYFORCE RAYFORCE_PG
# Needs initdb, postgres and psql; PG_BIN names their directory when they
# are not on PATH.
set -eu

rayforce=$1
rayforce_pg=$2
dir=$(dirname "$0")/diff
[ -n "${PG_BIN:-}" ] && PATH=$PG_BIN:$PATH

tmp=$(mktemp -d)
port=$((20000 + $$ % 20000))
ray_port=$((port + 1))
rpg_port=$((port + 2))

initdb -D "$tmp/pg" -U test -A trust >/dev/null
postgres -D "$tmp/pg" -p "$port" -c listen_addresses=127.0.0.1 \
  -c unix_socket_directories= >"$tmp/pg.log" 2>&1 &
pg_pid=$!
"$rayforce" --port "127.0.0.1:$ray_port" </dev/null >/dev/null 2>&1 &
ray_pid=$!
"$rayforce_pg" -l "$rpg_port" "$ray_port" &
rpg_pid=$!
trap 'kill $pg_pid $ray_pid $rpg_pid 2>/dev/null; wait 2>/dev/null; rm -rf "$tmp"' EXIT

pg="host=127.0.0.1 port=$port user=test dbname=postgres"
rpg="host=127.0.0.1 port=$rpg_port user=test dbname=postgres"
i=0
until psql "$pg" -X -qAtc "SELECT 1" >/dev/null 2>&1; do
  i=$((i + 1))
  [ $i -lt 50 ] || { echo "diff: postgres did not start" >&2; cat "$tmp/pg.log" >&2; exit 1; }
  sleep 0.2
done
i=0
until psql "$rpg" -X -qAtc ";" >/dev/null 2>&1; do
  i=$((i + 1))
  [ $i -lt 50 ] || { echo "diff: rayforce-pg did not start" >&2; exit 1; }
  sleep 0.2
done
# Twenty thousand rows, a thousand to a statement.
awk 'BEGIN {
  print "CREATE TABLE big (id bigint, grp bigint, sym text, v float8, d date);"
  for (i = 1; i <= 20000; i++) {
    printf("%s(%d, %d, '"'"'S%d'"'"', %d.%02d, '"'"'2021-%02d-%02d'"'"')%s\n",
      (i % 1000 == 1 ? "INSERT INTO big VALUES " : ""), i, i % 97, i % 13, int(i / 4), i % 4 * 25,
      i % 12 + 1, i % 28 + 1, (i % 1000 == 0 ? ";" : ","))
  }
}' >"$tmp/big.sql"
for to in "$pg" "$rpg"; do
  psql "$to" -X -q -v ON_ERROR_STOP=1 -f "$dir/data.sql" -f "$tmp/big.sql"
done

n=0
failed=0
while IFS= read -r sql; do
  case $sql in '' | '#'*) continue ;; esac
  n=$((n + 1))
  psql "$pg" -X -At -P null=NULL -c "$sql" >"$tmp/want" 2>&1 || true
  psql "$rpg" -X -At -P null=NULL -c "$sql" >"$tmp/got" 2>&1 || true
  if ! cmp -s "$tmp/want" "$tmp/got"; then
    failed=$((failed + 1))
    echo "diff: $sql"
    diff "$tmp/want" "$tmp/got" | sed 's/^/  /' || true
  fi
done <"$dir/queries.sql"

[ $failed -eq 0 ] || { echo "diff: $failed of $n differ" >&2; exit 1; }

# Where rayforce-pg is known to answer otherwise: what it answers is kept,
# and an answer PostgreSQL has come to share belongs with the rest.
m=0
: >"$tmp/divergent"
while IFS= read -r sql; do
  case $sql in '' | '#'*) continue ;; esac
  m=$((m + 1))
  psql "$pg" -X -At -P null=NULL -c "$sql" >"$tmp/want" 2>&1 || true
  psql "$rpg" -X -At -P null=NULL -c "$sql" >"$tmp/got" 2>&1 || true
  if cmp -s "$tmp/want" "$tmp/got"; then
    failed=$((failed + 1))
    echo "diff: no longer differs: $sql"
  fi
  { echo "-- $sql"; cat "$tmp/got"; } >>"$tmp/divergent"
done <"$dir/divergent.sql"
diff -u "$dir/divergent.out" "$tmp/divergent" || failed=$((failed + 1))

[ $failed -eq 0 ] || { echo "diff: the known differences are not as kept" >&2; exit 1; }
echo "diff: ok ($n statements the same, $m known to differ)"
