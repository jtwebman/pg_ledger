/*-------------------------------------------------------------------------
 *
 * ledger_persist.h
 *    Persistence primitives for ledger storage.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#ifndef LEDGER_PERSIST_H
#define LEDGER_PERSIST_H

#include <stddef.h>
#include <string.h>
#include <unistd.h>

/*
 * Persistence primitives for ledger storage.
 *
 * Previously used NVM clflushopt/sfence instructions. Now uses standard
 * filesystem persistence (MAP_SHARED mmap + fsync at boundaries).
 * The inline persist/fence functions are no-ops since MAP_SHARED mmap
 * handles writeback automatically; explicit fsync is done at region
 * close and commit boundaries via ledger_sync().
 */

static inline void
ledger_flush(const void *addr, size_t len)
{
	(void) addr;
	(void) len;
}

static inline void
ledger_fence(void)
{
}

static inline void
ledger_persist(const void *addr, size_t len)
{
	(void) addr;
	(void) len;
}

static inline void *
ledger_memcpy_persist(void *dst, const void *src, size_t len)
{
	return memcpy(dst, src, len);
}

/* Sync a file descriptor to stable storage */
static inline int
ledger_sync(int fd)
{
	if (fd >= 0)
		return fsync(fd);
	return 0;
}

/* Returns the ledger data directory path (from LEDGER_DATA_DIR env var) */
extern const char *ledger_get_data_dir(void);

#endif							/* LEDGER_PERSIST_H */
