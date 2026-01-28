-- Comprehensive INSERT and SELECT tests
CREATE EXTENSION IF NOT EXISTS pg_ledger;

-- Basic types
CREATE TABLE ledger_t1 (
    id integer,
    name text,
    val bigint
) USING ledger;

INSERT INTO ledger_t1 VALUES (1, 'alice', 100);
INSERT INTO ledger_t1 VALUES (2, 'bob', 200);
INSERT INTO ledger_t1 VALUES (3, 'charlie', 300);

SELECT * FROM ledger_t1 ORDER BY id;
SELECT count(*) FROM ledger_t1;

-- NULLs
CREATE TABLE ledger_t2 (
    id integer,
    name text,
    val integer
) USING ledger;

INSERT INTO ledger_t2 VALUES (1, NULL, 10);
INSERT INTO ledger_t2 VALUES (2, 'test', NULL);
INSERT INTO ledger_t2 VALUES (3, NULL, NULL);

SELECT * FROM ledger_t2 ORDER BY id;
SELECT count(*) FROM ledger_t2 WHERE name IS NULL;

-- Multiple rows with filter
SELECT name FROM ledger_t1 WHERE val > 150 ORDER BY name;

-- Empty table scan
CREATE TABLE ledger_empty (id integer) USING ledger;
SELECT count(*) FROM ledger_empty;

-- Many rows (100 rows fits in single page)
CREATE TABLE ledger_many (id integer, payload text) USING ledger;
INSERT INTO ledger_many SELECT g, 'row-' || g::text FROM generate_series(1, 100) g;
SELECT count(*) FROM ledger_many;
SELECT id, payload FROM ledger_many WHERE id IN (1, 50, 100) ORDER BY id;

-- Multi-value INSERT (regression: previously caused SIGSEGV)
CREATE TABLE ledger_multi (id int, val text) USING ledger;
INSERT INTO ledger_multi VALUES (1, 'a'), (2, 'b'), (3, 'c');
SELECT * FROM ledger_multi ORDER BY id;

-- Multi-value INSERT + ORDER BY in same statement sequence
INSERT INTO ledger_multi VALUES (4, 'd'), (5, 'e');
SELECT val FROM ledger_multi ORDER BY id;

-- Index creation and index scan
CREATE TABLE ledger_idx (id int, val text) USING ledger;
INSERT INTO ledger_idx VALUES (1, 'alpha'), (2, 'beta'), (3, 'gamma');
CREATE INDEX ON ledger_idx (id);
SET enable_seqscan = off;
SELECT val FROM ledger_idx WHERE id = 2;
RESET enable_seqscan;

-- Repeated SELECT (re-scan)
SELECT count(*) FROM ledger_t1;
SELECT count(*) FROM ledger_t1;

-- TRUNCATE
CREATE TABLE ledger_trunc (id int) USING ledger;
INSERT INTO ledger_trunc VALUES (1), (2), (3);
SELECT count(*) FROM ledger_trunc;
TRUNCATE ledger_trunc;
SELECT count(*) FROM ledger_trunc;

-- Additional data types: boolean, float, date
CREATE TABLE ledger_types (
    b boolean,
    f float8,
    d date,
    n numeric(10,2)
) USING ledger;
INSERT INTO ledger_types VALUES (true, 3.14, '2025-01-01', 99.99);
INSERT INTO ledger_types VALUES (false, -1.5, '2000-12-31', 0.01);
SELECT * FROM ledger_types ORDER BY f;

-- Multi-page storage (300 rows with 40-byte payload spans multiple pages)
CREATE TABLE ledger_multipage (id integer, payload text) USING ledger;
INSERT INTO ledger_multipage SELECT g, repeat('x', 40) FROM generate_series(1, 300) g;
SELECT count(*) FROM ledger_multipage;
SELECT id, payload FROM ledger_multipage WHERE id IN (1, 150, 300) ORDER BY id;

-- Rescan (nested loop forces rescan of inner relation)
CREATE TABLE ledger_outer (id int) USING ledger;
INSERT INTO ledger_outer VALUES (1), (2);
CREATE TABLE ledger_inner (id int, val text) USING ledger;
INSERT INTO ledger_inner VALUES (1, 'x'), (2, 'y'), (3, 'z');
SET enable_hashjoin = off;
SET enable_mergejoin = off;
SELECT o.id, i.val FROM ledger_outer o, ledger_inner i WHERE o.id = i.id ORDER BY o.id;
RESET enable_hashjoin;
RESET enable_mergejoin;

-- VACUUM and ANALYZE (no-ops but should not crash)
VACUUM ledger_t1;
ANALYZE ledger_t1;

-- TOAST: wide text column that exceeds TOAST threshold
CREATE TABLE ledger_wide (id int, big text) USING ledger;
INSERT INTO ledger_wide VALUES (1, repeat('a', 3000));
SELECT id, length(big) FROM ledger_wide;

-- Partial index
CREATE TABLE ledger_partial (id int, active boolean) USING ledger;
INSERT INTO ledger_partial VALUES (1, true), (2, false), (3, true), (4, false);
CREATE INDEX ON ledger_partial (id) WHERE active;
SET enable_seqscan = off;
SELECT id FROM ledger_partial WHERE active AND id > 1;
RESET enable_seqscan;

-- Error path: SELECT FOR UPDATE (tuple lock)
SELECT * FROM ledger_t1 WHERE id = 1 FOR UPDATE;

-- Error path: CLUSTER
CLUSTER ledger_idx USING ledger_idx_id_idx;

-- NOTE: ON CONFLICT (speculative insert) requires MVCC visibility — deferred to Phase 3.

-- Cleanup
DROP TABLE ledger_t1;
DROP TABLE ledger_t2;
DROP TABLE ledger_empty;
DROP TABLE ledger_many;
DROP TABLE ledger_multi;
DROP TABLE ledger_idx;
DROP TABLE ledger_trunc;
DROP TABLE ledger_types;
DROP TABLE ledger_multipage;
DROP TABLE ledger_outer;
DROP TABLE ledger_inner;
DROP TABLE ledger_wide;
DROP TABLE ledger_partial;
DROP EXTENSION pg_ledger;
