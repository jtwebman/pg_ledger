-- Smoke test: extension works with ledger storage
CREATE EXTENSION IF NOT EXISTS pg_ledger;

CREATE TABLE ledger_test (id int, val text) USING ledger;
INSERT INTO ledger_test VALUES (1, 'hello'), (2, 'world');
SELECT val FROM ledger_test ORDER BY id;

DROP TABLE ledger_test;
DROP EXTENSION pg_ledger;
