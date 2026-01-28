# pg_ledger — Backlog

Work items organized by phase. Each phase must pass its tests before starting the next.

---

## Phase 0: Project Scaffolding (COMPLETE)

- [x] PGXS build system (Makefile, .control, SQL install script)
- [x] Skeleton `TableAmRoutine` delegating to heap
- [x] pg_regress test scaffolding
- [x] PostgreSQL 18 server dev headers
- [x] Docker dev environment
- [x] README.md, CLAUDE.md, BACKLOG.md documentation

---

## Phase 1: Basic Storage (no MVCC) — COMPLETE

- [x] Ledger region file format (superblock + 8KB data pages + line pointers)
- [x] Region allocator (mmap, page-level allocation, auto-grow)
- [x] INSERT: write tuple to page, flush
- [x] SELECT: sequential scan over pages
- [x] Index fetch, multi-insert, TRUNCATE, TOAST, partial indexes
- [x] Comprehensive pg_regress tests

---

## Phase 2: UPDATE/DELETE + Undo Log — COMPLETE

- [x] Per-relation undo log (.undo file)
- [x] UPDATE: write undo record, delete old + insert new
- [x] DELETE: write undo record, mark tuple DEAD
- [x] Crash recovery via undo log + CLOG rollback
- [x] pg_regress tests for full CRUD

---

## Phase 2.5: De-NVM + Rename to pg_ledger — COMPLETE

- [x] Rename all identifiers: `nvmam` → `ledger`, `NVM_` → `LEDGER_`
- [x] Rename all files (src, sql, control, tests)
- [x] Replace NVM persistence primitives (clflushopt/sfence) with no-ops + fsync
- [x] Magic bytes: `NVMA` → `LDGR`, `NVUN` → `LDGU`
- [x] Update Docker, Makefile, scripts, docs
- [x] All 5 tests pass, build/format/cppcheck/tidy clean

---

## Phase 3: MVCC Visibility via Undo Chain

- [ ] Expand `LedgerItemHeader` with `xmin`, `xmax` (TransactionId)
- [ ] INSERT sets `xmin = GetCurrentTransactionId()`, `xmax = InvalidTransactionId`
- [ ] DELETE/UPDATE sets `xmax` on old tuple
- [ ] `ledger_tuple_satisfies_snapshot`: real MVCC using `XidInMVCCSnapshot()`
- [ ] Basic `tuple_lock` for SELECT FOR UPDATE
- [ ] Undo recovery handles uncommitted xmin/xmax
- [ ] pg_regress `05_mvcc.sql`
- [ ] pg_isolation: concurrent update, snapshot visibility

---

## Phase 4: Temporal Queries + Retention Policies

### 4a: Retention policy reloption
- [ ] Register `retain_history` string reloption in `_PG_init()`
- [ ] Valid values: `'off'` (default), `'forever'`, any interval
- [ ] Helper: `ledger_get_retention(Relation)` returns retention info

### 4b: Temporal query via GUC
- [ ] Register `ledger.query_timestamp` GUC
- [ ] Scan walks undo chain backward to find version alive at target timestamp
- [ ] Add `commit_ts` to `LedgerUndoRecord`
- [ ] Error if timestamp older than retained history

### Tests
- [ ] `test/sql/06_retain_history.sql`
- [ ] `test/sql/07_temporal_query.sql`

---

## Phase 5: History Garbage Collection

- [ ] `ledger_relation_vacuum` walks undo log based on retention policy
- [ ] `retain_history = 'off'`: reclaim records older than oldest active snapshot
- [ ] `retain_history = interval`: reclaim records older than `now() - interval` AND oldest snapshot
- [ ] `retain_history = 'forever'`: no-op
- [ ] Advance undo log head pointer past reclaimed records
- [ ] `test/sql/08_gc.sql`, `test/sql/09_gc_retention.sql`

---

## Phase 6: Custom WAL Resource Manager

- [ ] Register custom WAL resource manager (PG 15+)
- [ ] Row-level WAL records
- [ ] Custom REDO implementation
- [ ] Streaming replication support

---

## Phase 7: B-Tree Clustered Storage

- [ ] Replace flat pages with B-tree organized by primary key
- [ ] In-place updates within B-tree leaf nodes
- [ ] Page splits/merges

---

## Phase 8: Null-Free Sparse Storage + Dictionary Encoding

- [ ] Column presence mask per tuple
- [ ] Packed column storage (zero bytes for nulls)
- [ ] Per-column value dictionary

---

## Phase 9: Advanced Optimizations

- [ ] Write-behind logging
- [ ] Custom buffer manager (bypass PG shared buffers)
- [ ] Cache-line-aware tuple layout
- [ ] Parallel sequential scan

---

## Phase 10: Compliance + Cloud-Native

- [ ] Cryptographic hash chain over undo records (SHA-256, tamper-evident audit trail)
- [ ] Compute/storage separation: undo log archival to object storage (S3/R2)
- [ ] Scale-to-zero support: fast wake from mmap snapshot, no background work needed
- [ ] Edge proxy integration (Cloudflare Hyperdrive / PgBouncer)
- [ ] SOC 2 compliance documentation for audit trail features

---

## Infrastructure / Ongoing

### Complete
- [x] Docker dev environment
- [x] pgindent formatting
- [x] clang-tidy, cppcheck, Clang Static Analyzer
- [x] AddressSanitizer + UBSan build targets
- [x] CLAUDE.md mandatory pre-completion checklist

### Remaining
- [ ] CI pipeline (GitHub Actions)
- [ ] Crash consistency test harness
- [ ] Performance benchmarks (pgbench)
