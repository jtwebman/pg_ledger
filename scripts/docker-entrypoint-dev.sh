#!/bin/bash
set -e

echo "=== Building pg_ledger ==="
cd /src
make clean 2>/dev/null || true
make PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config
make install PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config
echo "=== Build complete ==="

# Hand off to the official postgres entrypoint
exec docker-entrypoint.sh "$@"
