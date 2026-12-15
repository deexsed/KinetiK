BEGIN;
-- Only the operator can consume tickets. The public API never accepts a seat,
-- account ID, payout, or result from a player.
CREATE TABLE economy.tickets (
    account_id uuid PRIMARY KEY REFERENCES economy.accounts,
    ticket_id uuid UNIQUE NOT NULL DEFAULT gen_random_uuid(),
    secret bytea NOT NULL CHECK(octet_length(secret)=32),
    expires_at timestamptz NOT NULL DEFAULT (now()+interval '5 minutes')
);
CREATE TABLE economy.match_seats (
    match_id uuid NOT NULL,
    seat integer NOT NULL CHECK (seat>0),
    account_id uuid NOT NULL REFERENCES economy.accounts,
    PRIMARY KEY(match_id,seat),
    UNIQUE(match_id,account_id)
);

CREATE FUNCTION economy.profile(p_account uuid) RETURNS jsonb
LANGUAGE sql STABLE SET search_path=pg_catalog AS $$
    SELECT jsonb_build_object(
        'nickname',a.nickname,'progress',economy.progress(a.id),
        'wallet',(SELECT jsonb_object_agg(c.id,coalesce(w.balance,0))
                  FROM economy.currency c LEFT JOIN economy.wallet w
                  ON w.currency_id=c.id AND w.account_id=a.id WHERE c.active),
        'ledger',coalesce((SELECT jsonb_agg(to_jsonb(l)) FROM (
            SELECT transaction_id,currency_id,amount,balance_after,reason,source_id,posted_at,correlation_id
            FROM economy.ledger WHERE account_id=a.id
            ORDER BY posted_at DESC,transaction_id LIMIT 30) l),'[]'::jsonb),
        'shop',economy.shop(a.id))
    FROM economy.accounts a WHERE a.id=p_account
$$;

COMMENT ON TABLE kinetik_results.match_results IS
    'Canonical results. Only operator-assigned seats receive account rewards.';
COMMIT;
