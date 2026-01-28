#!/bin/bash
# Debug crash: run multi-value INSERT + ORDER BY with gdb attached
set -e

# Insert multi-value and sleep before ORDER BY
su - postgres -c 'psql -c "INSERT INTO ledger_preexist VALUES (6, '"'"'six'"'"'), (7, '"'"'seven'"'"');" -c "SELECT pg_backend_pid() as mypid;" -c "SELECT pg_sleep(15);" -c "SELECT val FROM ledger_preexist ORDER BY id;"' &
PSQL_PID=$!

sleep 3

# Find the sleeping backend pid
BEPID=$(su - postgres -c "psql -qt -c \"SELECT pid FROM pg_stat_activity WHERE query LIKE '%pg_sleep(15)%' AND pid <> pg_backend_pid();\"" | tr -d ' \n')
echo "Backend PID: [$BEPID]"

if [ -n "$BEPID" ]; then
    echo "Attaching gdb..."
    gdb -batch \
        -ex 'handle SIGSEGV stop print' \
        -ex 'handle SIGABRT stop print' \
        -ex 'continue' \
        -ex 'bt' \
        -ex 'info locals' \
        -p "$BEPID" 2>&1 | head -100
fi

wait $PSQL_PID 2>/dev/null
echo "Done"
