/*-------------------------------------------------------------------------
 *
 * ledger_scan.c
 *    Scan callbacks — iterate ledger pages.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "ledger.h"

#include "access/htup_details.h"
#include "executor/executor.h"
#include "executor/tuptable.h"

TableScanDesc
ledger_scan_begin(Relation relation, Snapshot snapshot,
				  int nkeys, struct ScanKeyData *key,
				  ParallelTableScanDesc parallel_scan,
				  uint32 flags)
{
	LedgerScanDesc scan;

	scan = (LedgerScanDesc) palloc0(sizeof(LedgerScanDescData));
	scan->rs_base.rs_rd = relation;
	scan->rs_base.rs_snapshot = snapshot;
	scan->rs_base.rs_nkeys = nkeys;
	scan->rs_base.rs_flags = flags;
	scan->rs_base.rs_parallel = parallel_scan;

	scan->region = ledger_region_get(relation);
	scan->cur_page = 1;
	scan->cur_offset = 1;
	scan->max_page = ledger_region_npages(scan->region);
	scan->cur_page_ntuples = 0;

	return (TableScanDesc) scan;
}

void
ledger_scan_end(TableScanDesc sscan)
{
	pfree(sscan);
}

void
ledger_scan_rescan(TableScanDesc sscan, struct ScanKeyData *key,
				   bool set_params, bool allow_strat,
				   bool allow_sync, bool allow_pagemode)
{
	LedgerScanDesc scan = (LedgerScanDesc) sscan;

	scan->cur_page = 1;
	scan->cur_offset = 1;
	scan->max_page = ledger_region_npages(scan->region);
	scan->cur_page_ntuples = 0;
}

bool
ledger_scan_getnextslot(TableScanDesc sscan, ScanDirection direction,
						TupleTableSlot *slot)
{
	LedgerScanDesc scan = (LedgerScanDesc) sscan;
	LedgerRegion *region = scan->region;
	uint32		last_page;

	ExecClearTuple(slot);

	last_page = scan->max_page;
	if (last_page == 0)
		return false;

	while (scan->cur_page <= last_page)
	{
		LedgerPageHeader *hdr = (LedgerPageHeader *) ((char *) region->map_base +
													  (Size) scan->cur_page * LEDGER_PAGE_SIZE);
		LedgerLinePointer *lps = (LedgerLinePointer *) ((char *) hdr + sizeof(LedgerPageHeader));

		/*
		 * Snapshot pd_ntuples when first entering a page so that tuples
		 * inserted during this scan (e.g., UPDATE delete+reinsert) are not
		 * visited.
		 */
		if (scan->cur_page_ntuples == 0)
			scan->cur_page_ntuples = hdr->pd_ntuples;

		while (scan->cur_offset <= scan->cur_page_ntuples)
		{
			LedgerLinePointer *lp = &lps[scan->cur_offset - 1];
			LedgerItemHeader *item = (LedgerItemHeader *) ((char *) hdr + lp->lp_off);

			if (item->ni_flags & LEDGER_ITEM_LIVE)
			{
				HeapTuple	tuple;
				ItemPointerData tid;

				ItemPointerSet(&tid, (BlockNumber) scan->cur_page, scan->cur_offset);

				/* Build a palloc'd HeapTuple from stored data */
				tuple = (HeapTuple) palloc(HEAPTUPLESIZE + lp->lp_len);
				tuple->t_len = lp->lp_len;
				tuple->t_self = tid;
				tuple->t_tableOid = RelationGetRelid(scan->rs_base.rs_rd);
				tuple->t_data = (HeapTupleHeader) ((char *) tuple + HEAPTUPLESIZE);
				memcpy(tuple->t_data, (char *) item + sizeof(LedgerItemHeader), lp->lp_len);

				slot->tts_tableOid = tuple->t_tableOid;
				ExecStoreHeapTuple(tuple, slot, true);
				slot->tts_tid = tid;

				scan->cur_offset++;
				return true;
			}

			scan->cur_offset++;
		}

		scan->cur_page++;
		scan->cur_offset = 1;
		scan->cur_page_ntuples = 0;
	}

	return false;
}

bool
ledger_scan_analyze_next_block(TableScanDesc scan, ReadStream *stream)
{
	return false;
}

bool
ledger_scan_analyze_next_tuple(TableScanDesc scan, TransactionId OldestXmin,
							   double *liverows, double *deadrows,
							   TupleTableSlot *slot)
{
	return false;
}
