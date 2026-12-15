-- Apply as owner using psql variables api, operator and receiver.
BEGIN;
GRANT USAGE ON SCHEMA economy TO :"api", :"operator", :"receiver";
GRANT USAGE ON SCHEMA kinetik_results TO :"receiver";
GRANT SELECT, INSERT ON kinetik_results.match_results TO :"receiver";

-- Only the trusted match launcher consumes tickets and assigns seats.
GRANT SELECT, DELETE ON economy.tickets TO :"operator";
GRANT SELECT, INSERT ON economy.match_seats TO :"operator";
GRANT SELECT ON economy.match_seats TO :"receiver";
GRANT SELECT ON economy.owned, economy.items, economy.loadouts TO :"api", :"operator";

GRANT SELECT ON economy.accounts, economy.rank_definitions, economy.rank_rules, economy.progression,
    economy.match_rewards, economy.promotions, economy.ledger, economy.currency TO :"api", :"receiver";
GRANT INSERT ON economy.ledger TO :"api", :"receiver";
GRANT SELECT, INSERT, UPDATE ON economy.wallet TO :"api", :"receiver";
-- PostgreSQL requires a column UPDATE privilege for SELECT FOR UPDATE/SHARE.
GRANT UPDATE(created_at) ON economy.accounts TO :"api", :"receiver";
GRANT UPDATE(id) ON economy.currency TO :"api", :"receiver";
GRANT INSERT ON economy.match_rewards, economy.promotions TO :"receiver";
GRANT INSERT, UPDATE ON economy.progression TO :"receiver";

GRANT INSERT ON economy.accounts, economy.loadouts TO :"api";
GRANT UPDATE, DELETE ON economy.loadouts TO :"api";
GRANT SELECT ON economy.offers, economy.offer_items, economy.accomplishments, economy.events TO :"api";
GRANT SELECT, INSERT ON economy.credentials, economy.store_operations, economy.inventory_events TO :"api";
GRANT SELECT, INSERT, UPDATE ON economy.inventory TO :"api";
GRANT SELECT, INSERT, UPDATE, DELETE ON economy.sessions, economy.tickets TO :"api";
GRANT SELECT ON economy.instances, economy.assignments, economy.match_seats TO :"api";
GRANT INSERT ON economy.client_reports TO :"api";
GRANT SELECT, INSERT, UPDATE, DELETE ON economy.instances TO :"operator";
GRANT SELECT, INSERT ON economy.assignments TO :"operator";
GRANT UPDATE(heartbeat) ON economy.tickets TO :"operator";
GRANT SELECT, DELETE ON economy.client_reports TO :"operator";
COMMIT;
