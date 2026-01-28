-- pg_ledger: temporal/versioned table access method
--
-- Copyright (c) 2024-2026, pg_ledger contributors
-- Licensed under the PostgreSQL License
-- complain if script is sourced in psql, rather than via CREATE EXTENSION
\echo Use "CREATE EXTENSION pg_ledger" to load this extension. \quit

CREATE FUNCTION ledger_handler(internal)
RETURNS table_am_handler
AS 'MODULE_PATHNAME'
LANGUAGE C STRICT;

CREATE ACCESS METHOD ledger TYPE TABLE HANDLER ledger_handler;

COMMENT ON ACCESS METHOD ledger IS 'Temporal/versioned table access method with undo-log MVCC';
