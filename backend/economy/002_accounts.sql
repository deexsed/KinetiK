BEGIN;
CREATE SCHEMA economy;

CREATE TABLE economy.accounts (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    nickname text NOT NULL UNIQUE CHECK (octet_length(nickname) BETWEEN 1 AND 64),
    created_at timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE economy.currency (
    id text PRIMARY KEY CHECK (id ~ '^[a-z][a-z0-9_.-]{0,31}$'),
    active boolean NOT NULL
);
INSERT INTO economy.currency VALUES ('credits',true),('cores',false),('tokens',false);

CREATE TABLE economy.wallet (
    account_id uuid NOT NULL REFERENCES economy.accounts,
    currency_id text NOT NULL REFERENCES economy.currency,
    balance bigint NOT NULL DEFAULT 0 CHECK (balance >= 0),
    PRIMARY KEY(account_id,currency_id)
);

CREATE TABLE economy.ledger (
    transaction_id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    account_id uuid NOT NULL,
    currency_id text NOT NULL,
    amount bigint NOT NULL CHECK (amount <> 0),
    balance_after bigint NOT NULL CHECK (balance_after >= 0),
    reason text NOT NULL CHECK (octet_length(reason) BETWEEN 1 AND 80),
    source_id text NOT NULL CHECK (octet_length(source_id) BETWEEN 1 AND 160),
    posted_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    idempotency_key text NOT NULL CHECK (octet_length(idempotency_key) BETWEEN 1 AND 200),
    correlation_id uuid NOT NULL,
    FOREIGN KEY(account_id,currency_id) REFERENCES economy.wallet,
    UNIQUE(account_id,idempotency_key)
);
CREATE INDEX ledger_history ON economy.ledger(account_id,posted_at DESC,transaction_id);

-- All economy writers lock the account first. A retry returns the balance at
-- the original posting, even if the currency has since been deactivated.
CREATE FUNCTION economy.post(p_account uuid,p_currency text,p_amount bigint,p_reason text,
                             p_source text,p_key text,p_correlation uuid)
RETURNS bigint LANGUAGE plpgsql SET search_path = pg_catalog AS $$
DECLARE
    prior economy.ledger%ROWTYPE;
    remaining bigint;
BEGIN
    PERFORM 1 FROM economy.accounts WHERE id=p_account FOR UPDATE;
    IF NOT FOUND THEN RAISE EXCEPTION 'Unknown account'; END IF;
    SELECT * INTO prior FROM economy.ledger WHERE account_id=p_account AND idempotency_key=p_key;
    IF FOUND THEN
        IF (prior.currency_id,prior.amount,prior.reason,prior.source_id,prior.correlation_id)
            IS DISTINCT FROM (p_currency,p_amount,p_reason,p_source,p_correlation) THEN
            RAISE EXCEPTION 'Posting conflict' USING ERRCODE='22023';
        END IF;
        RETURN prior.balance_after;
    END IF;
    PERFORM 1 FROM economy.currency WHERE id=p_currency AND active FOR SHARE;
    IF NOT FOUND THEN RAISE EXCEPTION 'Inactive currency' USING ERRCODE='22023'; END IF;
    INSERT INTO economy.wallet(account_id,currency_id) VALUES(p_account,p_currency)
        ON CONFLICT DO NOTHING;
    UPDATE economy.wallet SET balance=balance+p_amount
        WHERE account_id=p_account AND currency_id=p_currency AND balance+p_amount>=0
        RETURNING balance INTO remaining;
    IF NOT FOUND THEN RAISE EXCEPTION 'Insufficient balance'; END IF;
    INSERT INTO economy.ledger(account_id,currency_id,amount,balance_after,reason,source_id,idempotency_key,correlation_id)
        VALUES(p_account,p_currency,p_amount,remaining,p_reason,p_source,p_key,p_correlation);
    RETURN remaining;
END $$;
COMMIT;
