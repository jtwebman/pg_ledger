/*-------------------------------------------------------------------------
 *
 * ledger_handler.c
 *    Table access method handler for pg_ledger.
 *
 * Temporal/versioned storage with undo-log MVCC.
 * TTSOpsHeapTuple slots, no buffer pinning.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "ledger.h"

#include "access/heapam.h"
#include "access/htup_details.h"
#include "access/multixact.h"
#include "access/rewriteheap.h"
#include "executor/executor.h"
#include "miscadmin.h"
#include "utils/builtins.h"

PG_MODULE_MAGIC;

/* ----------------------------------------------------------------
 * Slot callbacks — Virtual slots (no buffer pinning)
 * ---------------------------------------------------------------- */

static const TupleTableSlotOps *
ledger_slot_callbacks(Relation relation)
{
	return &TTSOpsHeapTuple;
}

/* ----------------------------------------------------------------
 * Index fetch
 * ---------------------------------------------------------------- */

typedef struct LedgerIndexFetchData
{
	IndexFetchTableData base;
	LedgerRegion *region;
} LedgerIndexFetchData;

static IndexFetchTableData *
ledger_index_fetch_begin(Relation rel)
{
	LedgerIndexFetchData *scan = palloc0(sizeof(LedgerIndexFetchData));

	scan->base.rel = rel;
	scan->region = ledger_region_get(rel);

	return &scan->base;
}

static void
ledger_index_fetch_reset(IndexFetchTableData *scan)
{
	/* Nothing to reset — no buffers pinned */
}

static void
ledger_index_fetch_end(IndexFetchTableData *scan)
{
	pfree(scan);
}

static bool
ledger_index_fetch_tuple(struct IndexFetchTableData *scan,
						 ItemPointer tid,
						 Snapshot snapshot,
						 TupleTableSlot *slot,
						 bool *call_again, bool *all_dead)
{
	LedgerIndexFetchData *lscan = (LedgerIndexFetchData *) scan;
	HeapTuple	tuple;

	*call_again = false;
	if (all_dead)
		*all_dead = false;

	tuple = ledger_region_fetch(lscan->region, tid);
	if (tuple == NULL)
		return false;

	slot->tts_tableOid = RelationGetRelid(scan->rel);
	ExecStoreHeapTuple(tuple, slot, true);
	slot->tts_tid = *tid;

	return true;
}

/* ----------------------------------------------------------------
 * Speculative insert — not yet supported.
 * ON CONFLICT requires MVCC visibility (Phase 3) to work correctly.
 * ---------------------------------------------------------------- */

static void
ledger_tuple_insert_speculative_impl(Relation relation, TupleTableSlot *slot,
									 CommandId cid, int options,
									 BulkInsertState bistate, uint32 specToken)
{
	ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("ON CONFLICT is not yet supported for ledger tables")));
}

static void
ledger_tuple_complete_speculative_impl(Relation relation, TupleTableSlot *slot,
									   uint32 specToken, bool succeeded)
{
	ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("ON CONFLICT is not yet supported for ledger tables")));
}

/* ----------------------------------------------------------------
 * Multi-insert
 * ---------------------------------------------------------------- */

static void
ledger_multi_insert(Relation relation, TupleTableSlot **slots, int ntuples,
					CommandId cid, int options, BulkInsertState bistate)
{
	int			i;

	for (i = 0; i < ntuples; i++)
		ledger_tuple_insert(relation, slots[i], cid, options, bistate);
}

static void
ledger_get_latest_tid(TableScanDesc scan, ItemPointer tid)
{
	/* No HOT chains, TID is already the latest */
}

static TransactionId
ledger_index_delete_tuples(Relation rel, TM_IndexDeleteOp *delstate)
{
	/* No dead tuples to report */
	return InvalidTransactionId;
}

/* ----------------------------------------------------------------
 * Relation size estimation
 * ---------------------------------------------------------------- */

#define LEDGER_OVERHEAD_BYTES_PER_TUPLE \
	(sizeof(LedgerItemHeader) + sizeof(LedgerLinePointer) + MAXALIGN(SizeofHeapTupleHeader))
#define LEDGER_USABLE_BYTES_PER_PAGE \
	(LEDGER_PAGE_SIZE - sizeof(LedgerPageHeader))

static void
ledger_relation_estimate_size(Relation rel, int32 *attr_widths,
							  BlockNumber *pages, double *tuples,
							  double *allvisfrac)
{
	LedgerRegion *region;
	uint32		npages;
	BlockNumber nblocks;

	region = ledger_region_get(rel);
	npages = ledger_region_npages(region);

	nblocks = (npages > 0) ? npages : 1;
	*pages = nblocks;
	*tuples = -1;				/* let PG use pg_class.reltuples */
	*allvisfrac = 1.0;
}

/* ----------------------------------------------------------------
 * Finish bulk insert — no-op
 * ---------------------------------------------------------------- */

static void
ledger_finish_bulk_insert(Relation relation, int options)
{
}

/* ----------------------------------------------------------------
 * Bitmap scan — not yet implemented
 * ---------------------------------------------------------------- */

static bool
ledger_scan_bitmap_next_tuple(TableScanDesc scan,
							  TupleTableSlot *slot,
							  bool *recheck,
							  uint64 *lossy_pages,
							  uint64 *exact_pages)
{
	return false;
}

/* ----------------------------------------------------------------
 * Sample scan — not yet implemented
 * ---------------------------------------------------------------- */

static bool
ledger_scan_sample_next_block(TableScanDesc scan,
							  struct SampleScanState *scanstate)
{
	return false;
}

static bool
ledger_scan_sample_next_tuple(TableScanDesc scan,
							  struct SampleScanState *scanstate,
							  TupleTableSlot *slot)
{
	return false;
}

/* ----------------------------------------------------------------
 * Analyze callbacks
 * ---------------------------------------------------------------- */

static bool
ledger_scan_analyze_next_block_cb(TableScanDesc scan, ReadStream *stream)
{
	return ledger_scan_analyze_next_block(scan, stream);
}

static bool
ledger_scan_analyze_next_tuple_cb(TableScanDesc scan,
								  TransactionId OldestXmin,
								  double *liverows, double *deadrows,
								  TupleTableSlot *slot)
{
	return ledger_scan_analyze_next_tuple(scan, OldestXmin, liverows, deadrows, slot);
}

/* ----------------------------------------------------------------
 * The TableAmRoutine
 * ---------------------------------------------------------------- */

static const TableAmRoutine ledger_methods = {
	.type = T_TableAmRoutine,

	.slot_callbacks = ledger_slot_callbacks,

	.scan_begin = ledger_scan_begin,
	.scan_end = ledger_scan_end,
	.scan_rescan = ledger_scan_rescan,
	.scan_getnextslot = ledger_scan_getnextslot,

	/* Parallel scan — use block-level helpers */
	.parallelscan_estimate = table_block_parallelscan_estimate,
	.parallelscan_initialize = table_block_parallelscan_initialize,
	.parallelscan_reinitialize = table_block_parallelscan_reinitialize,

	/* Index fetch */
	.index_fetch_begin = ledger_index_fetch_begin,
	.index_fetch_reset = ledger_index_fetch_reset,
	.index_fetch_end = ledger_index_fetch_end,
	.index_fetch_tuple = ledger_index_fetch_tuple,

	/* Tuple manipulation */
	.tuple_insert = ledger_tuple_insert,
	.tuple_insert_speculative = ledger_tuple_insert_speculative_impl,
	.tuple_complete_speculative = ledger_tuple_complete_speculative_impl,
	.multi_insert = ledger_multi_insert,
	.tuple_delete = ledger_tuple_delete,
	.tuple_update = ledger_tuple_update,
	.tuple_lock = ledger_tuple_lock,
	.finish_bulk_insert = ledger_finish_bulk_insert,

	/* Fetch / visibility */
	.tuple_fetch_row_version = ledger_fetch_row_version,
	.tuple_get_latest_tid = ledger_get_latest_tid,
	.tuple_tid_valid = ledger_tuple_tid_valid,
	.tuple_satisfies_snapshot = ledger_tuple_satisfies_snapshot,
	.index_delete_tuples = ledger_index_delete_tuples,

	/* DDL / relation management */
	.relation_set_new_filelocator = ledger_relation_set_new_filelocator,
	.relation_nontransactional_truncate = ledger_relation_nontransactional_truncate,
	.relation_copy_data = ledger_relation_copy_data,
	.relation_copy_for_cluster = ledger_relation_copy_for_cluster,
	.relation_vacuum = ledger_relation_vacuum,
	.scan_analyze_next_block = ledger_scan_analyze_next_block_cb,
	.scan_analyze_next_tuple = ledger_scan_analyze_next_tuple_cb,
	.index_build_range_scan = ledger_index_build_range_scan,
	.index_validate_scan = ledger_index_validate_scan,

	/* Relation size and TOAST */
	.relation_size = ledger_relation_size,
	.relation_needs_toast_table = ledger_relation_needs_toast_table,
	.relation_toast_am = ledger_relation_toast_am,
	.relation_estimate_size = ledger_relation_estimate_size,

	/* Bitmap / sample scans */
	.scan_bitmap_next_tuple = ledger_scan_bitmap_next_tuple,
	.scan_sample_next_block = ledger_scan_sample_next_block,
	.scan_sample_next_tuple = ledger_scan_sample_next_tuple,
};

const TableAmRoutine *
ledger_get_routine(void)
{
	return &ledger_methods;
}

PG_FUNCTION_INFO_V1(ledger_handler);

Datum
ledger_handler(PG_FUNCTION_ARGS)
{
	PG_RETURN_POINTER(&ledger_methods);
}
