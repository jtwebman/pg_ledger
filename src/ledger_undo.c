/*-------------------------------------------------------------------------
 *
 * ledger_undo.c
 *    Undo log for ledger access method — create/open/close/drop/truncate,
 *    append records, and crash recovery.
 *
 * Each relation has a separate .undo file alongside its data file.
 * The undo log stores old tuple data before UPDATE/DELETE mutations,
 * enabling crash recovery by rolling back uncommitted transactions.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "ledger_storage.h"
#include "ledger_persist.h"

#include "access/transam.h"
#include "access/xact.h"
#include "miscadmin.h"
#include "utils/memutils.h"

#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

/* Initial undo file size: 64KB */
#define LEDGER_UNDO_INITIAL_SIZE	((size_t)64 * 1024)

/* Page geometry helpers (duplicated from ledger_region.c for recovery) */
#define LEDGER_PAGE_PTR(region, pageno) \
	((char *)(region)->map_base + (Size)(pageno) * LEDGER_PAGE_SIZE)
#define LEDGER_PAGE_HEADER(region, pageno) \
	((LedgerPageHeader *)LEDGER_PAGE_PTR(region, pageno))
#define LEDGER_LINE_PTRS(hdr) \
	((LedgerLinePointer *)((char *)(hdr) + sizeof(LedgerPageHeader)))

static char *
ledger_undo_filepath(Oid dboid, RelFileNumber relfilenum)
{
	const char *datadir = ledger_get_data_dir();
	char	   *path = palloc(MAXPGPATH);

	snprintf(path, MAXPGPATH, "%s/%u/%u.undo", datadir, dboid, relfilenum);
	return path;
}

void
ledger_undo_create(LedgerRegion *region, Oid dboid, RelFileNumber relfilenum)
{
	char	   *path;
	int			fd;
	void	   *addr;
	LedgerUndoSuperblock *sb;

	path = ledger_undo_filepath(dboid, relfilenum);

	fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not create ledger undo file \"%s\": %m", path)));

	if (ftruncate(fd, LEDGER_UNDO_INITIAL_SIZE) != 0)
	{
		close(fd);
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not set size of ledger undo file \"%s\": %m", path)));
	}

	addr = mmap(NULL, LEDGER_UNDO_INITIAL_SIZE, PROT_READ | PROT_WRITE,
				MAP_SHARED, fd, 0);
	if (addr == MAP_FAILED)
	{
		close(fd);
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not mmap ledger undo file \"%s\": %m", path)));
	}

	sb = (LedgerUndoSuperblock *) addr;
	memset(sb, 0, sizeof(LedgerUndoSuperblock));
	sb->magic = LEDGER_UNDO_MAGIC;
	sb->version = LEDGER_VERSION;
	sb->total_size = LEDGER_UNDO_INITIAL_SIZE;
	sb->head = sizeof(LedgerUndoSuperblock);
	sb->tail = sizeof(LedgerUndoSuperblock);
	ledger_persist(sb, sizeof(LedgerUndoSuperblock));

	region->undo_filepath = MemoryContextStrdup(TopMemoryContext, path);
	pfree(path);
	region->undo_fd = fd;
	region->undo_map_base = addr;
	region->undo_map_size = LEDGER_UNDO_INITIAL_SIZE;
	region->undo_sb = sb;
}

void
ledger_undo_open(LedgerRegion *region, Oid dboid, RelFileNumber relfilenum)
{
	char	   *path;
	int			fd;
	struct stat st;
	void	   *addr;

	path = ledger_undo_filepath(dboid, relfilenum);

	fd = open(path, O_RDWR, 0600);
	if (fd < 0)
	{
		/* No undo file — create one */
		pfree(path);
		ledger_undo_create(region, dboid, relfilenum);
		return;
	}

	if (fstat(fd, &st) != 0)
	{
		close(fd);
		pfree(path);
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not stat ledger undo file \"%s\": %m", path)));
	}

	addr = mmap(NULL, st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (addr == MAP_FAILED)
	{
		close(fd);
		pfree(path);
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not mmap ledger undo file \"%s\": %m", path)));
	}

	region->undo_filepath = MemoryContextStrdup(TopMemoryContext, path);
	pfree(path);
	region->undo_fd = fd;
	region->undo_map_base = addr;
	region->undo_map_size = st.st_size;
	region->undo_sb = (LedgerUndoSuperblock *) addr;
}

void
ledger_undo_close(LedgerRegion *region)
{
	if (region->undo_map_base != NULL && region->undo_map_base != MAP_FAILED)
	{
		ledger_sync(region->undo_fd);
		munmap(region->undo_map_base, region->undo_map_size);
	}

	if (region->undo_fd >= 0)
		close(region->undo_fd);

	if (region->undo_filepath)
		pfree(region->undo_filepath);

	region->undo_map_base = NULL;
	region->undo_fd = -1;
	region->undo_filepath = NULL;
	region->undo_sb = NULL;
}

void
ledger_undo_drop(Oid dboid, RelFileNumber relfilenum)
{
	char	   *path = ledger_undo_filepath(dboid, relfilenum);

	unlink(path);
	pfree(path);
}

void
ledger_undo_truncate(LedgerRegion *region)
{
	LedgerUndoSuperblock *sb = region->undo_sb;

	if (sb == NULL)
		return;

	sb->head = sizeof(LedgerUndoSuperblock);
	sb->tail = sizeof(LedgerUndoSuperblock);
	ledger_persist(sb, sizeof(LedgerUndoSuperblock));
}

/*
 * Grow the undo file if needed to fit additional bytes at the tail.
 */
static void
ledger_undo_grow(LedgerRegion *region, uint32 needed_size)
{
	size_t		new_size;
	void	   *new_addr;

	if (needed_size <= region->undo_sb->total_size)
		return;

	new_size = region->undo_sb->total_size;
	while (new_size < needed_size)
		new_size *= 2;

	if (ftruncate(region->undo_fd, new_size) != 0)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not grow ledger undo file: %m")));

	new_addr = mremap(region->undo_map_base, region->undo_map_size,
					  new_size, MREMAP_MAYMOVE);
	if (new_addr == MAP_FAILED)
		ereport(ERROR,
				(errcode_for_file_access(),
				 errmsg("could not mremap ledger undo file: %m")));

	region->undo_map_base = new_addr;
	region->undo_map_size = new_size;
	region->undo_sb = (LedgerUndoSuperblock *) new_addr;
	region->undo_sb->total_size = new_size;
	ledger_persist(region->undo_sb, sizeof(LedgerUndoSuperblock));
}

/*
 * Append an undo record + old tuple data to the undo log.
 * Returns the byte offset of the written record.
 */
uint32
ledger_undo_append(LedgerRegion *region, LedgerUndoRecord *rec,
				   const char *old_tuple_data)
{
	LedgerUndoSuperblock *sb = region->undo_sb;
	uint32		offset;
	uint32		total_len;
	char	   *dst;

	total_len = sizeof(LedgerUndoRecord) + rec->old_tuple_len;
	rec->rec_len = total_len;

	/* Ensure space */
	ledger_undo_grow(region, sb->tail + total_len);

	offset = sb->tail;
	dst = (char *) region->undo_map_base + offset;

	/* Write record header */
	memcpy(dst, rec, sizeof(LedgerUndoRecord));

	/* Write old tuple data */
	if (rec->old_tuple_len > 0 && old_tuple_data != NULL)
		memcpy(dst + sizeof(LedgerUndoRecord), old_tuple_data, rec->old_tuple_len);

	/* Persist the undo record before updating tail */
	ledger_persist(dst, total_len);

	/* Update tail */
	sb->tail = offset + total_len;
	ledger_persist(&sb->tail, sizeof(uint32));

	return offset;
}

/*
 * Crash recovery: scan undo log and rollback uncommitted transactions.
 * Called from ledger_region_open after data + undo files are mapped.
 */
void
ledger_undo_recover(LedgerRegion *region)
{
	LedgerUndoSuperblock *sb = region->undo_sb;
	uint32		pos;

	if (sb == NULL || sb->head >= sb->tail)
		return;

	pos = sb->head;
	while (pos < sb->tail)
	{
		LedgerUndoRecord *rec;
		LedgerPageHeader *hdr;
		LedgerLinePointer *lps;
		LedgerLinePointer *lp;
		LedgerItemHeader *item;

		rec = (LedgerUndoRecord *) ((char *) region->undo_map_base + pos);

		if (rec->rec_len == 0 || rec->rec_len > sb->tail - pos)
			break;

		if (!TransactionIdDidCommit(rec->xid))
		{
			/* Rollback: restore old tuple at (blk, off) */
			if (rec->blk >= 1 &&
				rec->blk <= region->superblock->last_used_page &&
				rec->off >= 1)
			{
				hdr = LEDGER_PAGE_HEADER(region, rec->blk);
				lps = LEDGER_LINE_PTRS(hdr);

				if (rec->off <= hdr->pd_ntuples)
				{
					lp = &lps[rec->off - 1];
					item = (LedgerItemHeader *) ((char *) hdr + lp->lp_off);

					/* Restore old tuple data */
					if (rec->old_tuple_len > 0)
					{
						char	   *old_data = (char *) rec + sizeof(LedgerUndoRecord);

						memcpy((char *) item + sizeof(LedgerItemHeader),
							   old_data, rec->old_tuple_len);
						lp->lp_len = rec->old_tuple_len;
					}

					/* Restore flags and clear undo pointer */
					item->ni_flags = rec->old_flags;
					item->ni_undo_offset = rec->old_undo_offset;
					item->ni_len = sizeof(LedgerItemHeader) + rec->old_tuple_len;
					ledger_persist(hdr, LEDGER_PAGE_SIZE);
				}
			}

			/* For UPDATE: mark the new tuple DEAD if it exists */
			if (rec->rec_type == LEDGER_UNDO_UPDATE &&
				rec->new_blk >= 1 &&
				rec->new_blk <= region->superblock->last_used_page &&
				rec->new_off >= 1)
			{
				hdr = LEDGER_PAGE_HEADER(region, rec->new_blk);
				lps = LEDGER_LINE_PTRS(hdr);

				if (rec->new_off <= hdr->pd_ntuples)
				{
					lp = &lps[rec->new_off - 1];
					item = (LedgerItemHeader *) ((char *) hdr + lp->lp_off);
					item->ni_flags = LEDGER_ITEM_DEAD;
					item->ni_undo_offset = 0;
					ledger_persist(item, sizeof(LedgerItemHeader));
				}
			}
		}

		pos += rec->rec_len;
	}

	/* Reset undo log */
	sb->head = sizeof(LedgerUndoSuperblock);
	sb->tail = sizeof(LedgerUndoSuperblock);
	ledger_persist(sb, sizeof(LedgerUndoSuperblock));

	region->recovery_done = true;
}
