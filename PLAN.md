# pg_ledger — Temporal/Versioned PostgreSQL Storage Engine — Full Design Plan

## Overview

Build a new PostgreSQL table access method (storage engine) in C that implements undo-log MVCC with no vacuum, no bloat, full version history, point-in-time queries, and per-table retention policies. Works on regular SSDs — no NVM hardware required.

**Project name:** `pg_ledger`
**Language:** C (pure — no Rust FFI overhead)
**Target:** PostgreSQL 18+ (latest tableam API + Custom WAL Resource Manager)
**Storage:** Standard block storage (SSD/NVMe) via mmap + fsync

---

## Core Value Proposition

- **No vacuum, no bloat** — undo-log MVCC with epoch-based GC reclaims old versions inline
- **Full version history** — per-table `retain_history` policy preserves all row versions
- **Temporal queries** — `SET ledger.query_timestamp = '...'; SELECT ...` queries historical state
- **Per-table retention** — `CREATE TABLE t (...) USING ledger WITH (retain_history = '90 days');`

---

## Expected Performance Gains vs PostgreSQL Heap

| Workload | Expected Improvement | Why |
|----------|---------------------|-----|
| UPDATE-heavy (social feeds, counters) | **3-10x throughput** | No full-row copy, no bloat, no vacuum pauses. Delta writes only changed columns. |
| Mixed OLTP (TPC-C) | **1.5-3x throughput** | Less write amplification, no vacuum stealing I/O. Clustered B-tree = better cache locality. |
| Storage under updates | **2-5x smaller** | No dead tuple bloat. Undo log is circular, eagerly reclaimed. |
| Tail latency (p99) | **5-20x better** | No vacuum freezing. No bloat-induced scan degradation. |
| Point lookups (by PK) | **1.5-2x** | Clustered B-tree = single lookup vs. heap + index indirection. |
| Sequential scan | **~1x (parity)** | B-tree leaf scan comparable to heap. Slight overhead from tree structure. |
| Sparse wide tables (many nulls) | **3-10x smaller** | Null columns = zero bytes stored. Heap stores header + bitmap regardless. |
| Repetitive value columns | **5-50x smaller per column** | Dictionary encoding: 4-byte ref vs. full value. Status/enum/FK columns. |

**Biggest operational win:** Vacuum is completely eliminated. No autovacuum lag, no table bloat, no transaction ID wraparound.

---

## Architecture

### Core Design Decisions

#### 1. Undo-Log MVCC (not full-row copy)
- **Current version** stored in-place (future: in clustered B-tree, primary key ordered)
- **Old versions** stored as backward deltas in an undo log
- Reading a historical snapshot: start from current version, apply deltas backward
- Write amplification: only changed bytes + small delta header vs. entire row copy

#### 2. Epoch-Based Garbage Collection (configurable per table)
- Each transaction gets an epoch number (monotonically increasing)
- Track the oldest active snapshot epoch globally
- **Two modes, controlled per-table via `retain_history` reloption:**
  - **`retain_history = 'off'` (default):** Undo deltas older than the oldest active snapshot are reclaimed. GC runs inline during vacuum.
  - **`retain_history = '<interval>'` (e.g. '90 days'):** Undo deltas are retained for the specified interval, then reclaimed.
  - **`retain_history = 'forever'`:** Undo deltas are **never reclaimed**. The undo log becomes a permanent, append-only audit trail. Enables temporal queries.
- Usage: `CREATE TABLE t (...) USING ledger WITH (retain_history = '90 days');`

#### 3. In-Place Updates with Undo Log
- UPDATE modifies the tuple in-place
- Before modifying, write a delta record to the undo log (old column values)
- On abort: apply undo deltas to restore original values
- On commit: undo deltas become version history for MVCC readers

#### 4. Null-Free Sparse Column Storage (future)
- **Null columns are not stored at all** — zero bytes
- Each tuple stores a **column presence mask** (variable-length bitset)
- Column data packed contiguously: only present columns occupy space

#### 5. Value Deduplication / Dictionary Encoding (future)
- **Repeated values across rows share a single stored copy** via a per-column value dictionary
- Tuple stores a 4-byte dictionary reference instead of the literal value

#### 6. Persistence
- Memory-map data files with MAP_SHARED
- fsync at region close and commit boundaries
- Works on any POSIX filesystem (tmpfs for fast dev I/O, ext4/xfs for production)

---

## Storage Layout

```
Ledger Region File:
+-------------------------------------+
| Superblock (page 0)                 |  -- magic (LDGR), version, metadata
+-------------------------------------+
| Data Pages (1+)                     |  -- 8KB pages, line pointers + tuples
|   +- LedgerPageHeader (24B)         |
|   +- LedgerLinePointer[] (4B each)  |
|   +- LedgerItemHeader + tuple data  |
+-------------------------------------+

Undo Log File (.undo):
+-------------------------------------+
| Superblock (32B)                    |  -- magic (LDGU), head, tail
+-------------------------------------+
| Undo Records (variable)            |  -- old tuple data before mutations
+-------------------------------------+
```

---

## Implementation Phases

### Phase 0: Project Scaffolding — COMPLETE
### Phase 1: Basic Storage (INSERT/SELECT) — COMPLETE
### Phase 2: UPDATE/DELETE + Undo Log — COMPLETE
### Phase 2.5: De-NVM + Rename to pg_ledger — COMPLETE

### Phase 3: MVCC Visibility via Undo Chain
- Expand `LedgerItemHeader` with `xmin`, `xmax` transaction IDs
- Real `tuple_satisfies_snapshot` using `XidInMVCCSnapshot()`
- Basic `tuple_lock` for SELECT FOR UPDATE
- pg_isolation tests for concurrent transactions

### Phase 4: Temporal Queries + Retention Policies
- `retain_history` string reloption (`'off'`, `'forever'`, `'90 days'`)
- `ledger.query_timestamp` GUC for temporal queries
- Undo chain walk to reconstruct historical versions

### Phase 5: History Garbage Collection
- `ledger_relation_vacuum` walks undo log based on retention policy
- Advance undo log head pointer past reclaimed records

### Phase 6: Custom WAL Resource Manager
### Phase 7: B-Tree Clustered Storage
### Phase 8: Null-Free Sparse Storage + Dictionary Encoding
### Phase 9: Advanced Optimizations

---

## Testing Infrastructure

- **pg_regress SQL tests** — comprehensive CRUD, types, indexes, TOAST, edge cases
- **pg_isolation concurrency tests** — snapshot visibility, concurrent updates (Phase 3+)
- **Crash consistency tests** — kill-and-recover (planned)
- **Performance benchmarks** — pgbench comparison (planned)

---

## Future Vision: Serverless / Cloud-Native Deployment

### Why pg_ledger fits serverless (scale-to-zero)

- **No vacuum = no background work** — a scaled-to-zero instance has nothing to catch up on when it wakes. Traditional PostgreSQL (and even Neon) still needs vacuum, which fights scale-to-zero.
- **Undo log is append-only** — trivial to separate compute from storage. The undo log streams to object storage (S3/R2); data pages are the only mutable state.
- **Temporal queries are free** — `retain_history = 'forever'` is a premium feature that costs only storage.

### Possible architecture

1. **Compute:** Ephemeral containers (Fly.io Machines, etc.) — scale-to-zero VMs with local NVMe, ~300ms wake time.
2. **Storage:** Undo log → object storage (S3/R2/Tigris), append-only, cheap. Data pages → local NVMe with async replication to object storage.
3. **Edge proxy:** Cloudflare Workers / Hyperdrive for connection routing, auth, caching. pg_ledger runs on dedicated compute behind the proxy.
4. **Connection pooling:** PgBouncer or Supavisor in front.

### Compliance angle

The immutable undo log with `retain_history = 'forever'` is a natural audit trail. Adding cryptographic hash chaining (SHA-256 over undo records) produces a tamper-evident history — a strong SOC 2 / compliance selling point.

### Competitive positioning

| Feature | pg_ledger | Neon | OrioleDB | AlloyDB |
|---------|-----------|------|----------|---------|
| No vacuum | Yes | No (still heap) | Yes | No |
| Temporal queries | Built-in | No | No | No |
| Scale-to-zero friendly | Yes (no background work) | Partial (vacuum needed) | N/A | No |
| Compute/storage separation | Append-only undo log | Pageserver + S3 | N/A | Colossus |
| Open source | Yes | Partial | Yes | No |
| Requires PG core patches | No (pure extension) | Yes (custom fork) | Yes | Yes (fork) |

### Monetization paths

1. **Open-core:** OSS engine + hosted service with SOC 2 compliance, branching, scale-to-zero as paid features.
2. **Managed service:** Hosted PostgreSQL with pg_ledger as default storage engine on NVMe instances.
3. **Enterprise license:** On-prem with SLA, support, and compliance certifications.

---

## Risks and Mitigations

| Risk | Impact | Mitigation |
|------|--------|------------|
| TableAM API insufficient | High | Study OrioleDB's approach; plan for PG fork if needed |
| Crash consistency bugs | Critical | Kill-and-recover testing from Phase 3 onward |
| Scope creep | High | Strict phase gating; each phase must pass tests before next |
