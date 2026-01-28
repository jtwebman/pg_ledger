/*-------------------------------------------------------------------------
 *
 * ledger_persist.c
 *    Persistence helpers for ledger storage.
 *
 * Copyright (c) 2024-2026, pg_ledger contributors
 * Licensed under the PostgreSQL License
 *
 *-------------------------------------------------------------------------
 */
#include "postgres.h"
#include "ledger_persist.h"

#include <stdlib.h>

const char *
ledger_get_data_dir(void)
{
	const char *dir = getenv("LEDGER_DATA_DIR");

	if (dir == NULL || dir[0] == '\0')
		dir = "/ledger_data";

	return dir;
}
