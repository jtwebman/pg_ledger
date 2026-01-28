/*-------------------------------------------------------------------------
 *
 * ledger_region.c
 *    Ledger region management — file create/open/close/drop, page allocation,
 *    tuple insert/fetch/update/delete, and per-backend region cache.
 *
 * One mmap'd file per relation at <LEDGER_DATA_DIR>/<dboid>/<relfilenum>.
 * Pages are 8KB (BLCKSZ). Page 0 is the superblock; data pages start at 1.
 * Tuples are stored as HeapTuple (standard PG format) with a LedgerItemHeader.
 * UPDATE/DELETE write undo records before mutating data pages.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "ledger_storage.h"
#include "ledger_persist.h"

#include "access/xact.h"
#include "miscadmin.h"
#include "storage/lwlock.h"
#include "utils/hsearch.h"
#include "utils/memutils.h"

#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

/* Initial file size: superblock + 16 data pages */
#define LEDGER_INITIAL_PAGES	17

/* Page geometry helpers */
#define LEDGER_PAGE_PTR(region, pageno) \
	((char *)(region)->map_base + (Size)(pageno) * LEDGER_PAGE_SIZE)
#define LEDGER_PAGE_HEADER(region, pageno) \
	((LedgerPageHeader *)LEDGER_PAGE_PTR(region, pageno))
#define LEDGER_PAGE_FREESPACE(hdr) \
	((int)(hdr)->pd_upper - (int)(hdr)->pd_lower)
#define LEDGER_LINE_PTRS(hdr) \
	((LedgerLinePointer *)((char *)(hdr) + sizeof(LedgerPageHeader)))

/* ------------------------------------------------------------------
 * File path helpers
 * ------------------------------------------------------------------ */

static char *
ledger_filepath(Oid dboid, RelFileNumber relfilenum)
{
	const char *datadir = ledger_get_data_dir();
	char	   *path = palloc(MAXPGPATH);

	snprintf(path, MAXPGPATH, "%s/%u/%u", datadir, dboid, relfilenum);
	return path;
}

static void
ledger_ensure_dir(Oid dboid)
{
	const char *datadir = ledger_get_data_dir();
	char		dirpath[MAXPGPATH];

	/* Top-level dir */
	if (mkdir(datadir, 0700) != 0 && errno != EEXIST)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not create ledger data directory \"%s\": %m", datadir)));

	/* Per-database dir */
	snprintf(dirpath, sizeof(dirpath), "%s/%u", datadir, dboid);
	if (mkdir(dirpath, 0700) != 0 && errno != EEXIST)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not create ledger database directory \"%s\": %m", dirpath)));
}

/* ------------------------------------------------------------------
 * mmap helpers
 * ------------------------------------------------------------------ */

static void
ledger_mmap_region(LedgerRegion *region, size_t size)
{
	void	   *addr;

	addr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, region->fd, 0);
	if (addr == MAP_FAILED)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not mmap ledger file \"%s\": %m", region->filepath)));

	region->map_base = addr;
	region->map_size = size;
	region->superblock = (LedgerSuperblock *) addr;
}

static void
ledger_grow_region(LedgerRegion *region, uint32 new_total_pages)
{
	size_t		new_size = (size_t) new_total_pages * LEDGER_PAGE_SIZE;
	void	   *new_addr;

	if (ftruncate(region->fd, new_size) != 0)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not grow ledger file \"%s\": %m", region->filepath)));

	/* Re-map */
	new_addr = mremap(region->map_base, region->map_size, new_size, MREMAP_MAYMOVE);
	if (new_addr == MAP_FAILED)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not mremap ledger file \"%s\": %m", region->filepath)));

	region->map_base = new_addr;
	region->map_size = new_size;
	region->superblock = (LedgerSuperblock *) new_addr;
	region->superblock->total_pages = new_total_pages;
	ledger_persist(region->superblock, sizeof(LedgerSuperblock));
}

/* Initialize a data page */
static void
ledger_init_page(LedgerRegion *region, uint32 pageno)
{
	LedgerPageHeader *hdr = LEDGER_PAGE_HEADER(region, pageno);

	memset(hdr, 0, LEDGER_PAGE_SIZE);
	hdr->pd_lower = sizeof(LedgerPageHeader);
	hdr->pd_upper = LEDGER_PAGE_SIZE;
	hdr->pd_ntuples = 0;
	hdr->pd_flags = 0;
	hdr->pd_page_id = pageno;
	ledger_persist(hdr, LEDGER_PAGE_SIZE);
}

/* ------------------------------------------------------------------
 * Region create / open / close / drop
 * ------------------------------------------------------------------ */

LedgerRegion *
ledger_region_create(Oid dboid, RelFileNumber relfilenum)
{
	LedgerRegion *region;
	LedgerSuperblock *sb;
	char	   *path;
	int			fd;
	size_t		file_size;
	uint32		i;

	ledger_ensure_dir(dboid);
	path = ledger_filepath(dboid, relfilenum);

	fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not create ledger file \"%s\": %m", path)));

	file_size = (size_t) LEDGER_INITIAL_PAGES * LEDGER_PAGE_SIZE;
	if (ftruncate(fd, file_size) != 0)
	{
		close(fd);
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not set size of ledger file \"%s\": %m", path)));
	}

	region = MemoryContextAllocZero(TopMemoryContext, sizeof(LedgerRegion));
	region->filepath = MemoryContextStrdup(TopMemoryContext, path);
	pfree(path);
	region->fd = fd;
	region->undo_fd = -1;
	region->hint_page = 1;

	ledger_mmap_region(region, file_size);

	/* Initialize superblock */
	sb = region->superblock;
	memset(sb, 0, LEDGER_PAGE_SIZE);
	sb->magic = LEDGER_MAGIC;
	sb->version = LEDGER_VERSION;
	sb->page_size = LEDGER_PAGE_SIZE;
	sb->total_pages = LEDGER_INITIAL_PAGES;
	sb->first_data_page = 1;
	sb->last_used_page = 0;
	ledger_persist(sb, sizeof(LedgerSuperblock));

	/* Initialize all data pages */
	for (i = 1; i < LEDGER_INITIAL_PAGES; i++)
		ledger_init_page(region, i);

	/* Create undo log */
	ledger_undo_create(region, dboid, relfilenum);

	return region;
}

LedgerRegion *
ledger_region_open(Oid dboid, RelFileNumber relfilenum)
{
	LedgerRegion *region;
	char	   *path;
	int			fd;
	struct stat st;

	path = ledger_filepath(dboid, relfilenum);

	fd = open(path, O_RDWR, 0600);
	if (fd < 0)
	{
		pfree(path);
		return NULL;
	}

	if (fstat(fd, &st) != 0)
	{
		close(fd);
		pfree(path);
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not stat ledger file \"%s\": %m", path)));
	}

	region = MemoryContextAllocZero(TopMemoryContext, sizeof(LedgerRegion));
	region->filepath = MemoryContextStrdup(TopMemoryContext, path);
	pfree(path);
	region->fd = fd;
	region->undo_fd = -1;
	region->hint_page = 1;

	ledger_mmap_region(region, st.st_size);

	/* Validate superblock */
	if (region->superblock->magic != LEDGER_MAGIC)
	{
		munmap(region->map_base, region->map_size);
		close(fd);
		pfree(region->filepath);
		pfree(region);
		ereport(ERROR,
				(errmsg("ledger file has invalid magic number")));
	}

	/* Open undo log and run recovery */
	ledger_undo_open(region, dboid, relfilenum);
	ledger_undo_recover(region);

	return region;
}

void
ledger_region_close(LedgerRegion *region)
{
	if (region == NULL)
		return;

	ledger_undo_close(region);

	if (region->map_base != NULL && region->map_base != MAP_FAILED)
	{
		ledger_sync(region->fd);
		munmap(region->map_base, region->map_size);
	}

	if (region->fd >= 0)
		close(region->fd);

	if (region->filepath)
		pfree(region->filepath);

	pfree(region);
}

void
ledger_region_drop(Oid dboid, RelFileNumber relfilenum)
{
	char	   *path = ledger_filepath(dboid, relfilenum);

	unlink(path);
	pfree(path);

	ledger_undo_drop(dboid, relfilenum);
}

void
ledger_region_truncate(Oid dboid, RelFileNumber relfilenum)
{
	char	   *path;
	int			fd;
	size_t		file_size;
	void	   *addr;
	LedgerSuperblock *sb;
	LedgerPageHeader *hdr;
	uint32		i;

	path = ledger_filepath(dboid, relfilenum);
	fd = open(path, O_RDWR, 0600);
	if (fd < 0)
	{
		pfree(path);
		return;
	}

	file_size = (size_t) LEDGER_INITIAL_PAGES * LEDGER_PAGE_SIZE;
	if (ftruncate(fd, file_size) != 0)
	{
		close(fd);
		pfree(path);
		return;
	}

	addr = mmap(NULL, file_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (addr == MAP_FAILED)
	{
		close(fd);
		pfree(path);
		return;
	}

	sb = (LedgerSuperblock *) addr;
	sb->total_pages = LEDGER_INITIAL_PAGES;
	sb->last_used_page = 0;
	ledger_persist(sb, sizeof(LedgerSuperblock));

	for (i = 1; i < LEDGER_INITIAL_PAGES; i++)
	{
		hdr = (LedgerPageHeader *) ((char *) addr + (Size) i * LEDGER_PAGE_SIZE);
		memset(hdr, 0, LEDGER_PAGE_SIZE);
		hdr->pd_lower = sizeof(LedgerPageHeader);
		hdr->pd_upper = LEDGER_PAGE_SIZE;
		hdr->pd_page_id = i;
		ledger_persist(hdr, LEDGER_PAGE_SIZE);
	}

	ledger_sync(fd);
	munmap(addr, file_size);
	close(fd);
	pfree(path);

	/*
	 * Truncate undo log. Delete and let it be recreated on next open.
	 */
	ledger_undo_drop(dboid, relfilenum);
}

/* ------------------------------------------------------------------
 * Tuple insert
 * ------------------------------------------------------------------ */

/*
 * Find or allocate a page with enough free space, then insert the tuple.
 * Returns the TID (block number + offset number).
 */
ItemPointerData
ledger_region_insert(LedgerRegion *region, HeapTuple tuple)
{
	ItemPointerData tid;
	uint32		datalen;
	uint32		need;
	uint32		pageno;
	uint32		p;
	uint32		new_page;
	uint32		new_total;
	uint16		tuple_size;
	uint16		tuple_off;
	OffsetNumber offnum;
	LedgerPageHeader *hdr;
	LedgerLinePointer *lp;
	LedgerItemHeader *item;
	char	   *tuple_dst;

	/* Total bytes needed: line pointer + item header + tuple data */
	datalen = tuple->t_len;
	need = sizeof(LedgerLinePointer) + MAXALIGN(sizeof(LedgerItemHeader) + datalen);

	/*
	 * Find a page with enough free space. Start from hint_page. If no
	 * existing page fits, allocate a new one.
	 */
	pageno = 0;

	for (p = region->hint_page; p <= region->superblock->last_used_page; p++)
	{
		hdr = LEDGER_PAGE_HEADER(region, p);
		if (LEDGER_PAGE_FREESPACE(hdr) >= (int) need)
		{
			pageno = p;
			break;
		}
	}

	if (pageno == 0)
	{
		new_page = region->superblock->last_used_page + 1;

		if (new_page >= region->superblock->total_pages)
		{
			new_total = region->superblock->total_pages * 2;
			ledger_grow_region(region, new_total);
		}

		ledger_init_page(region, new_page);
		region->superblock->last_used_page = new_page;
		ledger_persist(&region->superblock->last_used_page, sizeof(uint32));

		pageno = new_page;
	}

	region->hint_page = pageno;
	hdr = LEDGER_PAGE_HEADER(region, pageno);

	/* Allocate space: line pointer grows from lower end, tuple from upper end */
	tuple_size = MAXALIGN(sizeof(LedgerItemHeader) + datalen);
	hdr->pd_upper -= tuple_size;
	tuple_off = hdr->pd_upper;

	/* Line pointer is at current pd_lower */
	lp = (LedgerLinePointer *) ((char *) hdr + hdr->pd_lower);
	lp->lp_off = tuple_off;
	lp->lp_len = datalen;
	hdr->pd_lower += sizeof(LedgerLinePointer);

	offnum = hdr->pd_ntuples + 1;
	hdr->pd_ntuples++;

	/* Write item header + tuple data */
	item = (LedgerItemHeader *) ((char *) hdr + tuple_off);
	item->ni_len = sizeof(LedgerItemHeader) + datalen;
	item->ni_flags = LEDGER_ITEM_LIVE;
	item->ni_undo_offset = 0;

	tuple_dst = (char *) item + sizeof(LedgerItemHeader);
	memcpy(tuple_dst, tuple->t_data, datalen);

	/* Persist the page */
	ledger_persist(hdr, LEDGER_PAGE_SIZE);

	/* Build TID */
	ItemPointerSet(&tid, (BlockNumber) pageno, offnum);

	return tid;
}

/* ------------------------------------------------------------------
 * Tuple fetch by TID
 * ------------------------------------------------------------------ */

HeapTuple
ledger_region_fetch(LedgerRegion *region, ItemPointer tid)
{
	BlockNumber blk = ItemPointerGetBlockNumber(tid);
	OffsetNumber off = ItemPointerGetOffsetNumber(tid);
	LedgerPageHeader *hdr;
	LedgerLinePointer *lps;
	LedgerLinePointer *lp;
	LedgerItemHeader *item;
	HeapTuple	tuple;

	if (blk < 1 || blk > region->superblock->last_used_page)
		return NULL;

	hdr = LEDGER_PAGE_HEADER(region, blk);

	if (off < 1 || off > hdr->pd_ntuples)
		return NULL;

	lps = LEDGER_LINE_PTRS(hdr);
	lp = &lps[off - 1];

	item = (LedgerItemHeader *) ((char *) hdr + lp->lp_off);
	if (!(item->ni_flags & LEDGER_ITEM_LIVE))
		return NULL;

	/* Build a HeapTuple from the stored data */
	tuple = (HeapTuple) palloc(HEAPTUPLESIZE + lp->lp_len);
	tuple->t_len = lp->lp_len;
	tuple->t_self = *tid;
	tuple->t_tableOid = InvalidOid;
	tuple->t_data = (HeapTupleHeader) ((char *) tuple + HEAPTUPLESIZE);
	memcpy(tuple->t_data, (char *) item + sizeof(LedgerItemHeader), lp->lp_len);

	return tuple;
}

/* ------------------------------------------------------------------
 * Tuple delete by TID
 * ------------------------------------------------------------------ */

bool
ledger_region_delete(LedgerRegion *region, ItemPointer tid)
{
	BlockNumber blk = ItemPointerGetBlockNumber(tid);
	OffsetNumber off = ItemPointerGetOffsetNumber(tid);
	LedgerPageHeader *hdr;
	LedgerLinePointer *lps;
	LedgerLinePointer *lp;
	LedgerItemHeader *item;
	LedgerUndoRecord rec;
	uint32		undo_offset;

	if (blk < 1 || blk > region->superblock->last_used_page)
		return false;

	hdr = LEDGER_PAGE_HEADER(region, blk);

	if (off < 1 || off > hdr->pd_ntuples)
		return false;

	lps = LEDGER_LINE_PTRS(hdr);
	lp = &lps[off - 1];

	item = (LedgerItemHeader *) ((char *) hdr + lp->lp_off);
	if (!(item->ni_flags & LEDGER_ITEM_LIVE))
		return false;

	/* Build undo record */
	memset(&rec, 0, sizeof(LedgerUndoRecord));
	rec.rec_type = LEDGER_UNDO_DELETE;
	rec.xid = GetCurrentTransactionId();
	rec.blk = blk;
	rec.off = off;
	rec.old_flags = item->ni_flags;
	rec.old_undo_offset = item->ni_undo_offset;
	rec.old_tuple_len = lp->lp_len;

	/* 1. Write undo record (persisted inside ledger_undo_append) */
	undo_offset = ledger_undo_append(region, &rec,
									 (char *) item + sizeof(LedgerItemHeader));

	/* 2. Update item header: set HAS_UNDO + undo offset */
	item->ni_undo_offset = undo_offset;
	item->ni_flags |= LEDGER_ITEM_HAS_UNDO;
	ledger_persist(item, sizeof(LedgerItemHeader));

	/* 3. Mark tuple DEAD */
	item->ni_flags = LEDGER_ITEM_DEAD | LEDGER_ITEM_HAS_UNDO;
	ledger_persist(item, sizeof(LedgerItemHeader));

	return true;
}

/* ------------------------------------------------------------------
 * Tuple update: delete old + insert new
 * ------------------------------------------------------------------ */

ItemPointerData
ledger_region_update(LedgerRegion *region, ItemPointer old_tid, HeapTuple new_tuple)
{
	BlockNumber blk = ItemPointerGetBlockNumber(old_tid);
	OffsetNumber off = ItemPointerGetOffsetNumber(old_tid);
	LedgerPageHeader *hdr;
	LedgerLinePointer *lps;
	LedgerLinePointer *lp;
	LedgerItemHeader *item;
	LedgerUndoRecord rec;
	uint32		undo_offset;
	ItemPointerData new_tid;
	LedgerUndoRecord *written_rec;

	hdr = LEDGER_PAGE_HEADER(region, blk);
	lps = LEDGER_LINE_PTRS(hdr);
	lp = &lps[off - 1];
	item = (LedgerItemHeader *) ((char *) hdr + lp->lp_off);

	/* Build undo record */
	memset(&rec, 0, sizeof(LedgerUndoRecord));
	rec.rec_type = LEDGER_UNDO_UPDATE;
	rec.xid = GetCurrentTransactionId();
	rec.blk = blk;
	rec.off = off;
	rec.old_flags = item->ni_flags;
	rec.old_undo_offset = item->ni_undo_offset;
	rec.old_tuple_len = lp->lp_len;

	/* 1. Write undo record (persisted inside ledger_undo_append) */
	undo_offset = ledger_undo_append(region, &rec,
									 (char *) item + sizeof(LedgerItemHeader));

	/* 2. Update old item header: set HAS_UNDO + undo offset */
	item->ni_undo_offset = undo_offset;
	item->ni_flags |= LEDGER_ITEM_HAS_UNDO;
	ledger_persist(item, sizeof(LedgerItemHeader));

	/* 3. Mark old tuple DEAD */
	item->ni_flags = LEDGER_ITEM_DEAD | LEDGER_ITEM_HAS_UNDO;
	ledger_persist(item, sizeof(LedgerItemHeader));

	/* 4. Insert new tuple */
	new_tid = ledger_region_insert(region, new_tuple);

	/* 5. Write new TID back into undo record */
	written_rec = (LedgerUndoRecord *) ((char *) region->undo_map_base + undo_offset);
	written_rec->new_blk = ItemPointerGetBlockNumber(&new_tid);
	written_rec->new_off = ItemPointerGetOffsetNumber(&new_tid);
	ledger_persist(written_rec, sizeof(LedgerUndoRecord));

	return new_tid;
}

/* ------------------------------------------------------------------
 * Region size / page count
 * ------------------------------------------------------------------ */

uint64
ledger_region_size(LedgerRegion *region)
{
	return region->map_size;
}

uint32
ledger_region_npages(LedgerRegion *region)
{
	return region->superblock->last_used_page;
}

/* ------------------------------------------------------------------
 * Per-backend region cache
 * ------------------------------------------------------------------ */

typedef struct LedgerRegionCacheEntry
{
	RelFileLocator locator;		/* hash key */
	LedgerRegion *region;
} LedgerRegionCacheEntry;

static HTAB *region_cache = NULL;

static void
ledger_init_cache(void)
{
	HASHCTL		ctl;

	memset(&ctl, 0, sizeof(ctl));
	ctl.keysize = sizeof(RelFileLocator);
	ctl.entrysize = sizeof(LedgerRegionCacheEntry);
	ctl.hcxt = TopMemoryContext;

	region_cache = hash_create("Ledger Region Cache", 32, &ctl,
							   HASH_ELEM | HASH_BLOBS | HASH_CONTEXT);
}

LedgerRegion *
ledger_region_get(Relation rel)
{
	LedgerRegionCacheEntry *entry;
	bool		found;
	RelFileLocator locator = rel->rd_locator;

	if (region_cache == NULL)
		ledger_init_cache();

	entry = (LedgerRegionCacheEntry *) hash_search(region_cache, &locator,
												   HASH_ENTER, &found);

	if (found && entry->region != NULL)
		return entry->region;

	/* Try to open existing region */
	entry->region = ledger_region_open(locator.dbOid, locator.relNumber);

	if (entry->region == NULL)
	{
		/* Create new region */
		entry->region = ledger_region_create(locator.dbOid, locator.relNumber);
	}

	return entry->region;
}
