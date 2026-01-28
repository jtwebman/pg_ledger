/*-------------------------------------------------------------------------
 *
 * ledger_storage.h
 *    On-disk format definitions for ledger storage.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#ifndef LEDGER_STORAGE_H
#define LEDGER_STORAGE_H

#include "postgres.h"
#include "access/tableam.h"
#include "access/transam.h"
#include "storage/itemptr.h"

#define LEDGER_MAGIC       0x4C444752	/* "LDGR" */
#define LEDGER_VERSION     2
#define LEDGER_PAGE_SIZE   BLCKSZ	/* 8192 */

#define LEDGER_ITEM_LIVE      0x0001
#define LEDGER_ITEM_DEAD      0x0002
#define LEDGER_ITEM_HAS_UNDO  0x0004

/* Superblock at page 0 */
typedef struct LedgerSuperblock
{
	uint32		magic;
	uint32		version;
	uint32		page_size;
	uint32		total_pages;
	uint32		first_data_page;	/* always 1 */
	uint32		last_used_page; /* highest allocated data page */
	uint32		padding[2];
} LedgerSuperblock;				/* 32 bytes */

/* Page header — stored at start of each data page */
typedef struct LedgerPageHeader
{
	uint16		pd_lower;		/* offset to start of free space */
	uint16		pd_upper;		/* offset to end of free space */
	uint16		pd_ntuples;		/* number of live tuples */
	uint16		pd_flags;
	uint32		pd_page_id;		/* self-referential page number */
	uint32		pd_checksum;	/* reserved */
	uint32		pd_reserved[2];
} LedgerPageHeader;				/* 24 bytes */

/* Line pointer — follows page header */
typedef struct LedgerLinePointer
{
	uint16		lp_off;			/* offset from page start */
	uint16		lp_len;			/* tuple length (excluding this pointer) */
} LedgerLinePointer;			/* 4 bytes */

/* Item header prepended to each stored tuple */
typedef struct LedgerItemHeader
{
	uint16		ni_len;			/* total length including this header */
	uint16		ni_flags;
	uint32		ni_undo_offset; /* byte offset in .undo file, 0 = none */
} LedgerItemHeader;				/* 8 bytes */

/* ---- Undo log structures ---- */

#define LEDGER_UNDO_MAGIC  0x4C444755	/* "LDGU" */

/* Undo file superblock (32B at offset 0) */
typedef struct LedgerUndoSuperblock
{
	uint32		magic;
	uint32		version;
	uint32		total_size;		/* file size in bytes */
	uint32		head;			/* oldest valid record offset */
	uint32		tail;			/* next write position */
	uint32		padding[3];
} LedgerUndoSuperblock;			/* 32 bytes */

/* Undo record types */
#define LEDGER_UNDO_UPDATE  1
#define LEDGER_UNDO_DELETE  2

/* Undo record header */
typedef struct LedgerUndoRecord
{
	uint32		rec_len;		/* total record length */
	uint32		rec_type;		/* LEDGER_UNDO_UPDATE or LEDGER_UNDO_DELETE */
	TransactionId xid;
	BlockNumber blk;			/* original tuple block */
	OffsetNumber off;			/* original tuple offset */
	uint16		old_flags;
	uint32		old_undo_offset;	/* previous undo ptr (chain) */
	uint16		old_tuple_len;
	BlockNumber new_blk;		/* UPDATE only: new tuple location */
	OffsetNumber new_off;		/* UPDATE only */
	uint16		padding;
	/* followed by old tuple data bytes */
} LedgerUndoRecord;

/* Per-relation region descriptor (DRAM, cached per backend) */
typedef struct LedgerRegion
{
	char	   *filepath;
	int			fd;
	void	   *map_base;
	size_t		map_size;
	LedgerSuperblock *superblock;
	uint32		hint_page;		/* last page with free space */

	/* Undo log */
	char	   *undo_filepath;
	int			undo_fd;
	void	   *undo_map_base;
	size_t		undo_map_size;
	LedgerUndoSuperblock *undo_sb;
	bool		recovery_done;
} LedgerRegion;

/* Scan descriptor for ledger sequential scans */
typedef struct LedgerScanDescData
{
	TableScanDescData rs_base;	/* must be first */
	LedgerRegion *region;
	uint32		cur_page;
	OffsetNumber cur_offset;
	uint32		max_page;		/* snapshot of last_used_page at scan start */
	uint16		cur_page_ntuples;	/* snapshot of pd_ntuples for current page */
} LedgerScanDescData;

typedef LedgerScanDescData *LedgerScanDesc;

/* ---------- function declarations (ledger_region.c) ---------- */

extern LedgerRegion *ledger_region_create(Oid dboid, RelFileNumber relfilenum);
extern LedgerRegion *ledger_region_open(Oid dboid, RelFileNumber relfilenum);
extern void ledger_region_close(LedgerRegion *region);
extern void ledger_region_drop(Oid dboid, RelFileNumber relfilenum);
extern void ledger_region_truncate(Oid dboid, RelFileNumber relfilenum);

/* Returns the TID of the inserted tuple */
extern ItemPointerData ledger_region_insert(LedgerRegion *region, HeapTuple tuple);

/* Fetch a tuple by TID; returns palloc'd HeapTuple or NULL */
extern HeapTuple ledger_region_fetch(LedgerRegion *region, ItemPointer tid);

/* Delete a tuple by TID */
extern bool ledger_region_delete(LedgerRegion *region, ItemPointer tid);

/* Update a tuple: delete old + insert new, returns new TID */
extern ItemPointerData ledger_region_update(LedgerRegion *region,
											ItemPointer old_tid,
											HeapTuple new_tuple);

/* Get the total file size in bytes */
extern uint64 ledger_region_size(LedgerRegion *region);

/* Get number of data pages (for scan iteration) */
extern uint32 ledger_region_npages(LedgerRegion *region);

/* Region cache: get-or-open a region for a relation */
extern LedgerRegion *ledger_region_get(Relation rel);

/* ---------- function declarations (ledger_undo.c) ---------- */

extern void ledger_undo_create(LedgerRegion *region, Oid dboid,
							   RelFileNumber relfilenum);
extern void ledger_undo_open(LedgerRegion *region, Oid dboid,
							 RelFileNumber relfilenum);
extern void ledger_undo_close(LedgerRegion *region);
extern void ledger_undo_drop(Oid dboid, RelFileNumber relfilenum);
extern void ledger_undo_truncate(LedgerRegion *region);
extern uint32 ledger_undo_append(LedgerRegion *region, LedgerUndoRecord *rec,
								 const char *old_tuple_data);
extern void ledger_undo_recover(LedgerRegion *region);

#endif							/* LEDGER_STORAGE_H */
