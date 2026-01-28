/*-------------------------------------------------------------------------
 *
 * ledger_ddl.c
 *    DDL and relation management callbacks.
 *
 * These implement the tableam DDL callbacks using the same low-level
 * PostgreSQL APIs that heapam_handler.c uses, since heap's handler
 * functions are static and not callable from extensions.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "ledger.h"
#include "ledger_persist.h"

#include "access/heapam.h"
#include "access/heaptoast.h"
#include "catalog/pg_am_d.h"
#include "access/multixact.h"
#include "access/rewriteheap.h"
#include "access/xact.h"
#include "catalog/index.h"
#include "catalog/storage.h"
#include "catalog/storage_xlog.h"
#include "commands/progress.h"
#include "executor/executor.h"
#include "miscadmin.h"
#include "pgstat.h"
#include "storage/bufmgr.h"
#include "storage/smgr.h"
#include "utils/rel.h"
#include "utils/snapmgr.h"

void
ledger_relation_set_new_filelocator(Relation rel,
									const RelFileLocator *newrlocator,
									char persistence,
									TransactionId *freezeXid,
									MultiXactId *minmulti)
{
	SMgrRelation srel;
	LedgerRegion *region;

	*freezeXid = RecentXmin;
	*minmulti = GetOldestMultiXactId();

	/* Still create PG storage for catalog consistency */
	srel = RelationCreateStorage(*newrlocator, persistence, true);

	if (persistence == RELPERSISTENCE_UNLOGGED)
	{
		Assert(rel->rd_rel->relkind == RELKIND_RELATION ||
			   rel->rd_rel->relkind == RELKIND_TOASTVALUE);
		smgrcreate(srel, INIT_FORKNUM, false);
		log_smgrcreate(newrlocator, INIT_FORKNUM);
	}

	smgrclose(srel);

	/* Create the ledger region file */
	region = ledger_region_create(newrlocator->dbOid, newrlocator->relNumber);
	ledger_region_close(region);
}

void
ledger_relation_nontransactional_truncate(Relation rel)
{
	RelationTruncate(rel, 0);

	/* Also truncate the ledger region */
	ledger_region_truncate(rel->rd_locator.dbOid, rel->rd_locator.relNumber);
}

void
ledger_relation_copy_data(Relation rel, const RelFileLocator *newrlocator)
{
	SMgrRelation dstrel;

	FlushRelationBuffers(rel);

	dstrel = RelationCreateStorage(*newrlocator, rel->rd_rel->relpersistence, true);

	RelationCopyStorage(RelationGetSmgr(rel), dstrel, MAIN_FORKNUM,
						rel->rd_rel->relpersistence);

	for (ForkNumber forkNum = MAIN_FORKNUM + 1;
		 forkNum <= MAX_FORKNUM; forkNum++)
	{
		if (smgrexists(RelationGetSmgr(rel), forkNum))
		{
			smgrcreate(dstrel, forkNum, false);

			if (RelationIsPermanent(rel) ||
				(rel->rd_rel->relpersistence == RELPERSISTENCE_UNLOGGED &&
				 forkNum == INIT_FORKNUM))
				log_smgrcreate(newrlocator, forkNum);
			RelationCopyStorage(RelationGetSmgr(rel), dstrel, forkNum,
								rel->rd_rel->relpersistence);
		}
	}

	RelationDropStorage(rel);
	smgrclose(dstrel);
}

void
ledger_relation_copy_for_cluster(Relation OldTable, Relation NewTable,
								 Relation OldIndex, bool use_sort,
								 TransactionId OldestXmin,
								 TransactionId *xid_cutoff,
								 MultiXactId *multi_cutoff,
								 double *num_tuples,
								 double *tups_vacuumed,
								 double *tups_recently_dead)
{
	ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("CLUSTER is not yet supported for ledger tables")));
}

void
ledger_relation_vacuum(Relation rel, struct VacuumParams *params,
					   BufferAccessStrategy bstrategy)
{
	/* No-op vacuum — ledger has no dead tuples yet */
}

/*
 * ledger_index_build_range_scan
 *
 * Scan using the table scan API and feed tuples to the index build callback.
 * Simplified version of heapam_handler.c's implementation.
 */
double
ledger_index_build_range_scan(Relation table_rel,
							  Relation index_rel,
							  struct IndexInfo *index_info,
							  bool allow_sync,
							  bool anyvisible,
							  bool progress,
							  BlockNumber start_blockno,
							  BlockNumber numblocks,
							  IndexBuildCallback callback,
							  void *callback_state,
							  TableScanDesc scan)
{
	Datum		values[INDEX_MAX_KEYS];
	bool		isnull[INDEX_MAX_KEYS];
	double		reltuples = 0;
	Snapshot	snapshot;
	bool		owned_scan = false;
	EState	   *estate;
	ExprContext *econtext;
	TupleTableSlot *slot;

	/*
	 * Set up execution state for predicate/expression evaluation.
	 */
	estate = CreateExecutorState();
	econtext = GetPerTupleExprContext(estate);
	slot = table_slot_create(table_rel, NULL);
	econtext->ecxt_scantuple = slot;

	/*
	 * If caller didn't provide a scan, open one ourselves.
	 */
	if (scan == NULL)
	{
		/*
		 * No MVCC yet — all tuples are visible. Use SnapshotAny so the scan
		 * returns everything.
		 */
		snapshot = SnapshotAny;

		scan = table_beginscan_strat(table_rel, snapshot,
									 0, NULL, true, allow_sync);
		owned_scan = true;
	}

	/*
	 * Scan all tuples and pass them to the index build callback.
	 */
	while (table_scan_getnextslot(scan, ForwardScanDirection, slot))
	{
		CHECK_FOR_INTERRUPTS();

		/*
		 * In a partial index, skip tuples that don't satisfy the predicate.
		 */
		if (index_info->ii_Predicate != NIL)
		{
			if (!ExecQual(index_info->ii_PredicateState, econtext))
			{
				reltuples += 1;
				continue;
			}
		}

		FormIndexDatum(index_info, slot, estate, values, isnull);

		callback(index_rel, &slot->tts_tid, values, isnull, true,
				 callback_state);

		reltuples += 1;
	}

	if (owned_scan)
		table_endscan(scan);

	ExecDropSingleTupleTableSlot(slot);
	FreeExecutorState(estate);

	return reltuples;
}

void
ledger_index_validate_scan(Relation table_rel,
						   Relation index_rel,
						   struct IndexInfo *index_info,
						   Snapshot snapshot,
						   struct ValidateIndexState *state)
{
	ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("concurrent index build is not yet supported for ledger tables")));
}

uint64
ledger_relation_size(Relation rel, ForkNumber forkNumber)
{
	LedgerRegion *region;

	if (forkNumber != MAIN_FORKNUM)
		return table_block_relation_size(rel, forkNumber);

	region = ledger_region_get(rel);
	return ledger_region_size(region);
}

bool
ledger_relation_needs_toast_table(Relation rel)
{
	int32		data_length = 0;
	bool		maxlength_unknown = false;
	bool		has_toastable_attrs = false;
	TupleDesc	tupdesc = rel->rd_att;
	int32		tuple_length;
	int			i;

	for (i = 0; i < tupdesc->natts; i++)
	{
		Form_pg_attribute att = TupleDescAttr(tupdesc, i);

		if (att->attisdropped)
			continue;
		if (att->attgenerated == ATTRIBUTE_GENERATED_VIRTUAL)
			continue;
		data_length = att_align_nominal(data_length, att->attalign);
		if (att->attlen > 0)
		{
			data_length += att->attlen;
		}
		else
		{
			int32		maxlen = type_maximum_size(att->atttypid,
												   att->atttypmod);

			if (maxlen < 0)
				maxlength_unknown = true;
			else
				data_length += maxlen;
			if (att->attstorage != TYPSTORAGE_PLAIN)
				has_toastable_attrs = true;
		}
	}
	if (!has_toastable_attrs)
		return false;
	if (maxlength_unknown)
		return true;
	tuple_length = MAXALIGN(SizeofHeapTupleHeader +
							BITMAPLEN(tupdesc->natts)) +
		MAXALIGN(data_length);
	return (tuple_length > TOAST_TUPLE_THRESHOLD);
}

Oid
ledger_relation_toast_am(Relation rel)
{
	return HEAP_TABLE_AM_OID;
}
