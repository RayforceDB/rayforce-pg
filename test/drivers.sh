#!/bin/sh
# Real drivers: each test/drivers/* program -> rayforce-pg -> rayforce.
#   test/drivers.sh RAYFORCE RAYFORCE_PG
# A driver that is not installed is skipped, unless DRIVERS names it:
# DRIVERS="psycopg sqlalchemy django jdbc node-pg prisma npgsql pgx" fails when one is missing. JDBC_JAR is the
# pgjdbc jar.
set -eu

rayforce=$1
rayforce_pg=$2
dir=$(dirname "$0")
ray_port=$((20000 + $$ % 20000))
pg_port=$((ray_port + 1))

"$rayforce" --port "127.0.0.1:$ray_port" "$dir/e2e.rfl" </dev/null >/dev/null 2>&1 &
ray_pid=$!
"$rayforce_pg" -l "$pg_port" "$ray_port" &
pg_pid=$!
trap 'kill $ray_pid $pg_pid 2>/dev/null; wait 2>/dev/null' EXIT
sleep 1

export PGHOST=127.0.0.1 PGPORT=$pg_port PGUSER=test PGDATABASE=test
python=${PYTHON:-python3}

if "$python" -c "import psycopg" 2>/dev/null; then
  "$python" "$dir/drivers/psycopg_test.py"
  echo "drivers: psycopg ok"
else
  case " ${DRIVERS:-} " in *" psycopg "*) echo "drivers: psycopg is not installed" >&2; exit 1 ;; esac
  echo "drivers: psycopg skipped"
fi

if "$python" -c "import sqlalchemy, psycopg" 2>/dev/null; then
  "$python" "$dir/drivers/sqlalchemy_test.py"
  echo "drivers: sqlalchemy ok"
else
  case " ${DRIVERS:-} " in *" sqlalchemy "*) echo "drivers: sqlalchemy is not installed" >&2; exit 1 ;; esac
  echo "drivers: sqlalchemy skipped"
fi

if "$python" -c "import django, psycopg" 2>/dev/null; then
  "$python" "$dir/drivers/django_test.py"
  echo "drivers: django ok"
else
  case " ${DRIVERS:-} " in *" django "*) echo "drivers: django is not installed" >&2; exit 1 ;; esac
  echo "drivers: django skipped"
fi

if [ -f "${JDBC_JAR:-}" ] && command -v java >/dev/null 2>&1; then
  java -cp "$JDBC_JAR" "$dir/drivers/JdbcTest.java"
  echo "drivers: jdbc ok"
else
  case " ${DRIVERS:-} " in *" jdbc "*) echo "drivers: java or the pgjdbc jar is missing" >&2; exit 1 ;; esac
  echo "drivers: jdbc skipped"
fi

if command -v node >/dev/null 2>&1 && command -v npm >/dev/null 2>&1; then
  (cd "$dir/drivers/node" && npm ci --silent --no-audit --no-fund && PGSSLMODE=disable node index.js)
  echo "drivers: node-pg ok"
else
  case " ${DRIVERS:-} " in *" node-pg "*) echo "drivers: node is not installed" >&2; exit 1 ;; esac
  echo "drivers: node-pg skipped"
fi

if command -v node >/dev/null 2>&1 && command -v npm >/dev/null 2>&1; then
  (cd "$dir/drivers/prisma" && npm ci --silent --no-audit --no-fund &&
   npx prisma generate >/dev/null &&
   DATABASE_URL="postgresql://$PGUSER@$PGHOST:$PGPORT/$PGDATABASE?sslmode=disable" node index.js)
  echo "drivers: prisma ok"
else
  case " ${DRIVERS:-} " in *" prisma "*) echo "drivers: node is not installed" >&2; exit 1 ;; esac
  echo "drivers: prisma skipped"
fi

if command -v dotnet >/dev/null 2>&1; then
  dotnet run --project "$dir/drivers/npgsql" -v q --nologo
  echo "drivers: npgsql ok"
else
  case " ${DRIVERS:-} " in *" npgsql "*) echo "drivers: dotnet is not installed" >&2; exit 1 ;; esac
  echo "drivers: npgsql skipped"
fi

if command -v go >/dev/null 2>&1; then
  (cd "$dir/drivers/pgx" && PGSSLMODE=disable go run . 2>/dev/null)
  echo "drivers: pgx ok"
else
  case " ${DRIVERS:-} " in *" pgx "*) echo "drivers: go is not installed" >&2; exit 1 ;; esac
  echo "drivers: pgx skipped"
fi
