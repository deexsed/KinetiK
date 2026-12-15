-- Pass the same psql variables as backend/economy/grants.sql.
BEGIN;
SET LOCAL plpgsql.check_asserts = on;
SET LOCAL ROLE :"api";
DO $$
BEGIN
    ASSERT has_table_privilege('economy.client_reports','INSERT');
    ASSERT NOT has_table_privilege('economy.client_reports','SELECT,UPDATE,DELETE');
    ASSERT NOT has_table_privilege('economy.instances','INSERT,UPDATE,DELETE');
    ASSERT NOT has_table_privilege('economy.assignments','INSERT,UPDATE,DELETE');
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
    ASSERT has_table_privilege('economy.instances','INSERT');
    ASSERT has_table_privilege('economy.assignments','INSERT');
    ASSERT has_table_privilege('economy.client_reports','DELETE');
    ASSERT NOT has_table_privilege('economy.client_reports','INSERT,UPDATE');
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
    ASSERT NOT has_table_privilege('economy.client_reports','SELECT,INSERT,UPDATE,DELETE');
    ASSERT NOT has_table_privilege('economy.assignments','SELECT,INSERT,UPDATE,DELETE');
    ASSERT NOT has_table_privilege('economy.instances','SELECT,INSERT,UPDATE,DELETE');
    ASSERT NOT has_table_privilege('economy.credentials','SELECT');
    ASSERT NOT has_table_privilege('economy.tickets','SELECT');
    ASSERT NOT has_table_privilege('economy.match_seats','INSERT');
    ASSERT NOT has_table_privilege('kinetik_results.match_results','UPDATE');
    ASSERT NOT has_table_privilege('economy.ledger','UPDATE');
END $$;
ROLLBACK;
