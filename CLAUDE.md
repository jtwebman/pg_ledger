# Claude Code Guidelines for pg_ledger

## What This Is

PostgreSQL table access method (storage engine) extension in C, targeting PG 18+. Implements the `TableAmRoutine` API. Temporal/versioned storage with undo-log MVCC — no vacuum, no bloat, full version history with point-in-time queries and per-table retention policies.

Access method name: `ledger`
Usage: `CREATE TABLE t (...) USING ledger;`

## Build & Test

```bash
# Everything runs in Docker — no local PG install needed
docker compose up -d db
docker compose exec db bash /src/scripts/run-tests.sh

# Reset DB: docker compose down -v && docker compose up -d db
```

- Source mounted at `/src` in container — edit locally, test in container
- `make PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config` to build
- `make install` to install into PG
- `make installcheck` runs pg_regress tests
- Tests are in `test/sql/`, expected output in `test/expected/`

## Architecture

- `src/ledger_handler.c` — `TableAmRoutine` struct + `ledger_handler()` entry point
- `src/ledger_scan.c` — scan begin/end/getnextslot, analyze stubs
- `src/ledger_tuple.c` — insert/update/delete/lock/fetch, converts TupleTableSlot ↔ HeapTuple
- `src/ledger_ddl.c` — DDL (create/truncate/copy), vacuum, index build, TOAST, relation size
- `src/ledger_region.c` — region management (page allocation, tuple ops, per-backend cache)
- `src/ledger_undo.c` — undo log (append, crash recovery)
- `src/ledger_persist.h` — persistence primitives (no-ops for MAP_SHARED mmap + fsync)
- `src/ledger_persist.c` — `ledger_get_data_dir()` helper
- `src/ledger_storage.h` — on-disk format definitions
- `src/ledger.h` — shared header with all callback declarations

## Before Completing Any Task

Before considering any task done, you MUST run all checks in the container and fix every issue, even if you believe your changes didn't cause them. No exceptions.

```bash
# 1. Build (must compile with zero warnings under -Wall -Werror)
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config clean all install

# 2. Format check (must pass — fix with `make format` if needed)
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config format-check

# 3. Static analysis (must pass with zero warnings/errors)
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config cppcheck
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config tidy

# 4. Tests (all must pass)
docker compose exec db bash -c "chown postgres:postgres /ledger_data && chmod 700 /ledger_data"
docker compose exec db bash /src/scripts/run-tests.sh
```

If any check fails, fix it before declaring the task complete. Run the checks again after fixing until everything is clean.

## Key Rules

- **Language:** C only, no classes — this is PostgreSQL extension code
- **PG 18 API:** Many heap handler functions are static/unexported. We reimplement them using low-level PG APIs (see `ledger_ddl.c` index build, speculative insert in handler)
- **Phase discipline:** Each phase replaces heap delegation with native code. Tests must pass before moving to next phase.
- **Test everything:** pg_regress for SQL, pg_isolation for concurrency, crash tests planned
- **Formatting:** Use `make format` (pgindent) — PostgreSQL's official formatter. Never use clang-format.
- **PLAN.md** has the full design; **BACKLOG.md** tracks work items by phase
