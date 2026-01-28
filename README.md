# pg_ledger

Temporal/versioned PostgreSQL table access method (storage engine) implementing undo-log MVCC with no vacuum, no bloat, full version history, point-in-time queries, and per-table retention policies.

**Status:** Phase 2 complete — INSERT, SELECT, UPDATE, DELETE with undo log and crash recovery. All tests passing.

## Quick Start

```bash
# Start the dev database (builds extension on first boot)
docker compose up -d db

# Run regression tests
docker compose exec db bash /src/scripts/run-tests.sh

# Connect directly
psql -h localhost -p 25432 -U postgres
```

## Development Workflow

Source is mounted into the container at `/src`. Edit files locally, then re-run tests — no container rebuild needed.

```bash
# Edit code locally, then:
docker compose exec db bash /src/scripts/run-tests.sh

# Reset database (fresh volume)
docker compose down -v && docker compose up -d db

# Rebuild container image (only needed if Dockerfile.dev changes)
docker compose build db
```

## Using the Extension

```sql
CREATE EXTENSION pg_ledger;

-- Create a table using the ledger access method
CREATE TABLE events (
    id integer,
    kind text,
    payload text
) USING ledger;

-- Standard SQL works
INSERT INTO events VALUES (1, 'click', '{"x":10}');
SELECT * FROM events;

-- Future: retention policies and temporal queries
-- CREATE TABLE t (...) USING ledger WITH (retain_history = '90 days');
-- SET ledger.query_timestamp = '2025-01-01';
-- SELECT * FROM t;  -- sees data as of that timestamp
```

## Project Structure

```
pg_ledger/
├── Makefile                  # PGXS build system
├── pg_ledger.control         # Extension metadata
├── docker-compose.yaml       # Dev environment
├── Dockerfile.dev            # Dev image (mounts source)
├── Dockerfile                # Production image (copies source)
├── scripts/
│   ├── docker-entrypoint-dev.sh  # Builds extension on container start
│   └── run-tests.sh              # Build + install + pg_regress
├── sql/
│   └── pg_ledger--0.1.sql   # CREATE ACCESS METHOD ledger
├── src/
│   ├── ledger.h              # Shared header
│   ├── ledger_storage.h      # On-disk format definitions
│   ├── ledger_persist.h      # Persistence primitives (fsync-based)
│   ├── ledger_persist.c      # Data directory helper
│   ├── ledger_handler.c      # TableAmRoutine + handler entry point
│   ├── ledger_scan.c         # Scan callbacks
│   ├── ledger_tuple.c        # Insert/update/delete/lock callbacks
│   ├── ledger_ddl.c          # DDL, vacuum, index build, TOAST
│   ├── ledger_region.c       # Region management, page allocation
│   └── ledger_undo.c         # Undo log, crash recovery
├── test/
│   ├── sql/                  # pg_regress test inputs
│   └── expected/             # pg_regress expected outputs
├── PLAN.md                   # Full architecture design
└── BACKLOG.md                # Phased work items
```

## Key Design Decisions

- **Undo-log MVCC** — in-place updates with backward undo deltas (no full-row copy, no bloat)
- **No vacuum** — old versions reclaimed via epoch-based GC inline during commit
- **`retain_history`** — per-table retention policy (`'90 days'`, `'forever'`, `'off'`)
- **Temporal queries** — `SET ledger.query_timestamp = '...'; SELECT ...` to query historical state
- **Standard SSD** — works on regular block storage (no NVM hardware required)
- **Null-free sparse storage** — null columns occupy zero bytes (future phase)
- **Dictionary encoding** — repeated values deduplicated via 4-byte references (future phase)
- **Clustered B-tree** — primary key ordered storage (future phase)

See [PLAN.md](PLAN.md) for the full architecture and [BACKLOG.md](BACKLOG.md) for implementation phases.
