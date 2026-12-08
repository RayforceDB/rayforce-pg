#!/bin/sh
# End to end: psql -> rayforce-pg -> rayforce.
#   test/e2e.sh RAYFORCE RAYFORCE_PG
set -eu
export LC_MESSAGES=C # psql words its answers by the locale

rayforce=$1
rayforce_pg=$2
dir=$(dirname "$0")
ray_port=$((20000 + $$ % 20000))
pg_port=$((ray_port + 1))
out=$(mktemp)
tls=$(mktemp -d)
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=localhost \
  -keyout "$tls/key.pem" -out "$tls/cert.pem" 2>/dev/null

"$rayforce" --port "127.0.0.1:$ray_port" -u secret "$dir/e2e.rfl" </dev/null >/dev/null 2>&1 &
ray_pid=$!
"$rayforce_pg" -l "$pg_port" -c "$tls/cert.pem" -k "$tls/key.pem" "$ray_port" &
pg_pid=$!
trap 'kill $ray_pid $pg_pid 2>/dev/null; wait 2>/dev/null; rm -rf "$out" "$tls"' EXIT
sleep 1

conn="host=127.0.0.1 port=$pg_port user=test dbname=test sslmode=disable"

PGPASSWORD=secret psql "$conn" -X -At -P null=NULL <"$dir/e2e.sql" >"$out" 2>&1 || true
diff -u "$dir/e2e.out" "$out"

# What each version of psql asks of the catalog for \d and its kin, whichever
# version is installed here; and what other clients ask to begin with.
for f in "$dir"/psql/*.sql "$dir"/clients/*.sql; do
  grep -v '^#' "$f" | while IFS= read -r sql; do
    PGPASSWORD=secret psql "$conn" -X -At -c "$sql" >"$out" 2>&1 || {
      echo "e2e: $(basename "$f"): $sql" >&2
      cat "$out" >&2
      exit 1
    }
  done
done

if PGPASSWORD=wrong psql "$conn" -X -Atc "SELECT * FROM trades" >"$out" 2>&1; then
  echo "e2e: a wrong password was accepted" >&2
  exit 1
fi
grep -q "password authentication failed" "$out"

# A statement that fails ends its Query message: the one behind it is not run.
PGPASSWORD=secret psql "$conn" -X -At \
  -c "SELECT * FROM odd; CREATE TABLE after_error (a int)" >"$out" 2>&1 || true
grep -q "no PostgreSQL type" "$out"
if PGPASSWORD=secret psql "$conn" -X -Atc "SELECT * FROM after_error" >"$out" 2>&1; then
  echo "e2e: a statement ran after one that failed" >&2
  exit 1
fi

python3 "$dir/protocol_test.py" "$pg_port" secret
python3 "$dir/protocol_fuzz.py" "$pg_port" secret

# Over TLS, with the certificate checked: more than a megabyte each way.
pad=$(printf '%04000d' 7)
{
  echo "CREATE TABLE big (a int8, b text);"
  i=0
  while [ $i -lt 300 ]; do
    echo "INSERT INTO big VALUES ($i, '$pad');"
    i=$((i + 1))
  done
  echo "SELECT count(*), sum(octet_length(b)) FROM big;"
  echo "SELECT b FROM big;"
  echo "DROP TABLE big;"
} | PGPASSWORD=secret psql "host=127.0.0.1 port=$pg_port user=test dbname=test \
  sslmode=verify-ca sslrootcert=$tls/cert.pem" -X -At -q >"$out" 2>&1
test "$(head -1 "$out")" = "300|1200000"
test "$(wc -c <"$out" | tr -d ' ')" = 1200312

echo "e2e: ok ($(psql --version))"
