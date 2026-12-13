-- Apply once as the migration owner. The application role needs USAGE on
-- kinetik_results and SELECT, INSERT on kinetik_results.match_results.
BEGIN;
CREATE SCHEMA kinetik_results;

CREATE TABLE kinetik_results.match_results (
    match_id uuid PRIMARY KEY,
    wire bytea NOT NULL CHECK (octet_length(wire) BETWEEN 1 AND 16384)
);

COMMENT ON TABLE kinetik_results.match_results IS
    'Immutable test-session match results. Test seats do not award account rewards.';
COMMIT;
