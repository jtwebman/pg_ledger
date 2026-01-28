-- UPDATE and DELETE tests for ledger tables
CREATE EXTENSION IF NOT EXISTS pg_ledger;

-- Setup
CREATE TABLE ud_t (id integer PRIMARY KEY, name text, value integer) USING ledger;
INSERT INTO ud_t VALUES (1, 'alice', 10), (2, 'bob', 20), (3, 'charlie', 30);

-- Basic UPDATE single row
UPDATE ud_t SET value = 100 WHERE id = 1;
SELECT * FROM ud_t ORDER BY id;

-- UPDATE all rows
UPDATE ud_t SET value = value + 1;
SELECT * FROM ud_t ORDER BY id;

-- UPDATE to larger value (triggers delete+reinsert with different size)
UPDATE ud_t SET name = 'a]very-long-name-for-alice' WHERE id = 1;
SELECT * FROM ud_t ORDER BY id;

-- DELETE single row
DELETE FROM ud_t WHERE id = 2;
SELECT * FROM ud_t ORDER BY id;

-- DELETE + COUNT verification
SELECT count(*) FROM ud_t;

-- DELETE all remaining rows
DELETE FROM ud_t;
SELECT count(*) FROM ud_t;

-- INSERT after DELETE (reuse table)
INSERT INTO ud_t VALUES (10, 'new', 999);
SELECT * FROM ud_t ORDER BY id;

DROP TABLE ud_t;

-- Multiple updates to same row
CREATE TABLE ud_multi (id integer, val integer) USING ledger;
INSERT INTO ud_multi VALUES (1, 0);
UPDATE ud_multi SET val = 1 WHERE id = 1;
UPDATE ud_multi SET val = 2 WHERE id = 1;
UPDATE ud_multi SET val = 3 WHERE id = 1;
SELECT * FROM ud_multi;
DROP TABLE ud_multi;

-- UPDATE/DELETE with indexes (PRIMARY KEY)
CREATE TABLE ud_idx (id integer PRIMARY KEY, val text) USING ledger;
INSERT INTO ud_idx VALUES (1, 'alpha'), (2, 'beta'), (3, 'gamma');
UPDATE ud_idx SET val = 'ALPHA' WHERE id = 1;
SET enable_seqscan = off;
SELECT val FROM ud_idx WHERE id = 1;
RESET enable_seqscan;
DELETE FROM ud_idx WHERE id = 2;
SELECT * FROM ud_idx ORDER BY id;
DROP TABLE ud_idx;

-- UPDATE with various types
CREATE TABLE ud_types (
    id integer PRIMARY KEY,
    b boolean,
    f float8,
    d date,
    n numeric(10,2)
) USING ledger;
INSERT INTO ud_types VALUES (1, true, 3.14, '2025-01-01', 99.99);
UPDATE ud_types SET b = false, f = 2.71, d = '2000-12-31', n = 0.01 WHERE id = 1;
SELECT * FROM ud_types;
DROP TABLE ud_types;

-- Cleanup
DROP EXTENSION pg_ledger;
