/*-------------------------------------------------------------------------
 *
 * ledger.h
 *    Shared header for the pg_ledger table access method.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#ifndef LEDGER_H
#define LEDGER_H

#include "postgres.h"
#include "access/tableam.h"
#include "access/heapam.h"
#include "access/htup_details.h"
#include "access/multixact.h"
#include "access/rewriteheap.h"
#include "access/xact.h"
#include "catalog/index.h"
#include "catalog/storage.h"
#include "commands/vacuum.h"
#include "executor/tuptable.h"
#include "storage/bufmgr.h"
#include "storage/smgr.h"
#include "utils/builtins.h"
#include "utils/rel.h"
#include "utils/snapmgr.h"

#include "ledger_storage.h"

/*
 * Ledger table access method — temporal/versioned storage with undo-log
 * MVCC, no vacuum, no bloat, full version history with point-in-time
 * queries and per-table retention policies.
 */

/* Handler entry point */
extern const TableAmRoutine *ledger_get_routine(void);

/* Scan callbacks (ledger_scan.c) */
extern TableScanDesc ledger_scan_begin(Relation relation,
									   Snapshot snapshot,
									   int nkeys, struct ScanKeyData *key,
									   ParallelTableScanDesc parallel_scan,
									   uint32 flags);
extern void ledger_scan_end(TableScanDesc scan);
extern void ledger_scan_rescan(TableScanDesc scan, struct ScanKeyData *key,
							   bool set_params, bool allow_strat,
							   bool allow_sync, bool allow_pagemode);
extern bool ledger_scan_getnextslot(TableScanDesc scan,
									ScanDirection direction,
									TupleTableSlot *slot);
extern bool ledger_scan_analyze_next_block(TableScanDesc scan,
										   ReadStream *stream);
extern bool ledger_scan_analyze_next_tuple(TableScanDesc scan,
										   TransactionId OldestXmin,
										   double *liverows, double *deadrows,
										   TupleTableSlot *slot);

/* Tuple manipulation callbacks (ledger_tuple.c) */
extern void ledger_tuple_insert(Relation relation, TupleTableSlot *slot,
								CommandId cid, int options,
								BulkInsertState bistate);
extern TM_Result ledger_tuple_delete(Relation relation, ItemPointer tid,
									 CommandId cid, Snapshot snapshot,
									 Snapshot crosscheck, bool wait,
									 TM_FailureData *tmfd, bool changingPart);
extern TM_Result ledger_tuple_update(Relation relation, ItemPointer otid,
									 TupleTableSlot *slot, CommandId cid,
									 Snapshot snapshot, Snapshot crosscheck,
									 bool wait, TM_FailureData *tmfd,
									 LockTupleMode *lockmode,
									 TU_UpdateIndexes *update_indexes);
extern TM_Result ledger_tuple_lock(Relation relation, ItemPointer tid,
								   Snapshot snapshot, TupleTableSlot *slot,
								   CommandId cid, LockTupleMode mode,
								   LockWaitPolicy wait_policy, uint8 flags,
								   TM_FailureData *tmfd);
extern bool ledger_fetch_row_version(Relation relation, ItemPointer tid,
									 Snapshot snapshot, TupleTableSlot *slot);
extern bool ledger_tuple_tid_valid(TableScanDesc scan, ItemPointer tid);
extern bool ledger_tuple_satisfies_snapshot(Relation rel, TupleTableSlot *slot,
											Snapshot snapshot);

/* DDL / relation management callbacks (ledger_ddl.c) */
extern void ledger_relation_set_new_filelocator(Relation rel,
												const RelFileLocator *newrlocator,
												char persistence,
												TransactionId *freezeXid,
												MultiXactId *minmulti);
extern void ledger_relation_nontransactional_truncate(Relation rel);
extern void ledger_relation_copy_data(Relation rel, const RelFileLocator *newrlocator);
extern void ledger_relation_copy_for_cluster(Relation OldTable, Relation NewTable,
											 Relation OldIndex, bool use_sort,
											 TransactionId OldestXmin,
											 TransactionId *xid_cutoff,
											 MultiXactId *multi_cutoff,
											 double *num_tuples,
											 double *tups_vacuumed,
											 double *tups_recently_dead);
extern void ledger_relation_vacuum(Relation rel, struct VacuumParams *params,
								   BufferAccessStrategy bstrategy);
extern double ledger_index_build_range_scan(Relation table_rel,
											Relation index_rel,
											struct IndexInfo *index_info,
											bool allow_sync,
											bool anyvisible,
											bool progress,
											BlockNumber start_blockno,
											BlockNumber numblocks,
											IndexBuildCallback callback,
											void *callback_state,
											TableScanDesc scan);
extern void ledger_index_validate_scan(Relation table_rel,
									   Relation index_rel,
									   struct IndexInfo *index_info,
									   Snapshot snapshot,
									   struct ValidateIndexState *state);
extern uint64 ledger_relation_size(Relation rel, ForkNumber forkNumber);
extern bool ledger_relation_needs_toast_table(Relation rel);
extern Oid	ledger_relation_toast_am(Relation rel);

#endif							/* LEDGER_H */
