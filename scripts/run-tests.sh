#!/bin/bash
# Run pg_regress tests. Designed to run inside the db container
# where PostgreSQL is already running and the source is mounted at /src.
set -e

cd /src

echo "=== Building pg_ledger ==="
make clean 2>/dev/null || true
make PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config
make install PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config

echo "=== Running regression tests ==="
make installcheck PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config \
    PGUSER=postgres PGDATABASE=postgres \
    || {
    echo ""
    echo "=== REGRESSION DIFFS ==="
    cat regression.diffs 2>/dev/null || echo "(no diffs file)"
    exit 1
}

echo "=== All tests passed ==="
