/*-------------------------------------------------------------------------
 *
 * ledger_tuple.c
 *    Tuple manipulation callbacks — INSERT, UPDATE, DELETE.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "ledger.h"

#include "access/htup_details.h"
#include "executor/executor.h"

void
ledger_tuple_insert(Relation relation, TupleTableSlot *slot,
					CommandId cid, int options,
					BulkInsertState bistate)
{
	LedgerRegion *region;
	bool		shouldFree;
	HeapTuple	tuple;
	ItemPointerData tid;

	region = ledger_region_get(relation);

	tuple = ExecFetchSlotHeapTuple(slot, true, &shouldFree);

	slot->tts_tableOid = RelationGetRelid(relation);
	tuple->t_tableOid = slot->tts_tableOid;

	tid = ledger_region_insert(region, tuple);

	ItemPointerCopy(&tid, &slot->tts_tid);
}

TM_Result
ledger_tuple_delete(Relation relation, ItemPointer tid,
					CommandId cid, Snapshot snapshot,
					Snapshot crosscheck, bool wait,
					TM_FailureData *tmfd, bool changingPart)
{
	LedgerRegion *region;

	region = ledger_region_get(relation);

	if (!ledger_region_delete(region, tid))
		return TM_Invisible;

	return TM_Ok;
}

TM_Result
ledger_tuple_update(Relation relation, ItemPointer otid,
					TupleTableSlot *slot, CommandId cid,
					Snapshot snapshot, Snapshot crosscheck,
					bool wait, TM_FailureData *tmfd,
					LockTupleMode *lockmode,
					TU_UpdateIndexes *update_indexes)
{
	LedgerRegion *region;
	bool		shouldFree;
	HeapTuple	tuple;
	ItemPointerData new_tid;

	region = ledger_region_get(relation);

	tuple = ExecFetchSlotHeapTuple(slot, true, &shouldFree);

	slot->tts_tableOid = RelationGetRelid(relation);
	tuple->t_tableOid = slot->tts_tableOid;

	new_tid = ledger_region_update(region, otid, tuple);

	ItemPointerCopy(&new_tid, &slot->tts_tid);

	/* Always reindex all indexes (delete+reinsert strategy) */
	*update_indexes = TU_All;

	return TM_Ok;
}

TM_Result
ledger_tuple_lock(Relation relation, ItemPointer tid,
				  Snapshot snapshot, TupleTableSlot *slot,
				  CommandId cid, LockTupleMode mode,
				  LockWaitPolicy wait_policy, uint8 flags,
				  TM_FailureData *tmfd)
{
	ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("tuple locking is not yet supported for ledger tables")));
	return TM_Ok;				/* unreachable */
}

bool
ledger_fetch_row_version(Relation relation, ItemPointer tid,
						 Snapshot snapshot, TupleTableSlot *slot)
{
	LedgerRegion *region;
	HeapTuple	tuple;

	region = ledger_region_get(relation);
	tuple = ledger_region_fetch(region, tid);

	if (tuple == NULL)
		return false;

	slot->tts_tableOid = RelationGetRelid(relation);
	ExecStoreHeapTuple(tuple, slot, true);
	slot->tts_tid = *tid;

	return true;
}

bool
ledger_tuple_tid_valid(TableScanDesc scan, ItemPointer tid)
{
	LedgerScanDesc lscan = (LedgerScanDesc) scan;

	if (!ItemPointerIsValid(tid))
		return false;

	return ItemPointerGetBlockNumber(tid) <= ledger_region_npages(lscan->region);
}

bool
ledger_tuple_satisfies_snapshot(Relation rel, TupleTableSlot *slot,
								Snapshot snapshot)
{
	/* Phase 2: no MVCC — all live tuples are visible */
	return true;
}
