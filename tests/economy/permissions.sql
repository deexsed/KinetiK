-- Pass the same psql variables as backend/economy/grants.sql.
BEGIN;
SET LOCAL plpgsql.check_asserts = on;
SET LOCAL ROLE :"api";
DO $$
BEGIN
    ASSERT NOT has_table_privilege('economy.match_seats','INSERT');
    ASSERT NOT has_table_privilege('economy.progression','UPDATE');
    ASSERT NOT has_table_privilege('economy.ledger','DELETE');
    ASSERT NOT has_table_privilege('economy.offers','UPDATE');
    ASSERT NOT has_schema_privilege('kinetik_results','USAGE');
END $$;
RESET ROLE;
SET LOCAL ROLE :"operator";
DO $$
BEGIN
    ASSERT NOT has_table_privilege('economy.credentials','SELECT');
    ASSERT NOT has_table_privilege('economy.sessions','SELECT');
    ASSERT NOT has_table_privilege('economy.wallet','UPDATE');
    ASSERT NOT has_table_privilege('economy.inventory','INSERT');
    ASSERT NOT has_schema_privilege('kinetik_results','USAGE');
END $$;
RESET ROLE;
SET LOCAL ROLE :"receiver";
DO $$
BEGIN
    ASSERT NOT has_table_privilege('economy.credentials','SELECT');
    ASSERT NOT has_table_privilege('economy.tickets','SELECT');
    ASSERT NOT has_table_privilege('economy.match_seats','INSERT');
    ASSERT NOT has_table_privilege('kinetik_results.match_results','UPDATE');
    ASSERT NOT has_table_privilege('economy.ledger','UPDATE');
END $$;
ROLLBACK;
