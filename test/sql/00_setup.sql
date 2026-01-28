-- Basic setup: create extension and a table using ledger
CREATE EXTENSION pg_ledger;

-- Verify the access method exists
SELECT amname, amtype FROM pg_am WHERE amname = 'ledger';

-- Create a simple table using our access method (no indexes yet)
CREATE TABLE ledger_test (
    id integer,
    name text NOT NULL,
    value integer
) USING ledger;

-- Verify it uses our AM
SELECT c.relname, am.amname
FROM pg_class c JOIN pg_am am ON c.relam = am.oid
WHERE c.relname = 'ledger_test';

DROP TABLE ledger_test;
DROP EXTENSION pg_ledger;
