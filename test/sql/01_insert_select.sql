-- Basic INSERT/SELECT via the ledger access method
-- Phase 2: UPDATE and DELETE now work
CREATE EXTENSION pg_ledger;

CREATE TABLE t (
    id integer,
    name text NOT NULL,
    value integer
) USING ledger;

-- INSERT
INSERT INTO t (id, name, value) VALUES (1, 'alice', 1);
INSERT INTO t (id, name, value) VALUES (2, 'bob', 2);
INSERT INTO t (id, name, value) VALUES (3, 'charlie', 3);

-- SELECT all
SELECT name, value FROM t ORDER BY id;

-- SELECT with filter
SELECT name FROM t WHERE value > 1 ORDER BY name;

-- COUNT
SELECT count(*) FROM t;

-- UPDATE should succeed
UPDATE t SET value = 10 WHERE name = 'alice';

-- DELETE should succeed
DELETE FROM t WHERE name = 'bob';

-- Cleanup
DROP TABLE t;
DROP EXTENSION pg_ledger;
