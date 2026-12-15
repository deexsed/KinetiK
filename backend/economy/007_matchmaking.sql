BEGIN;

-- Queue leases are part of the existing single-use ticket. Session rotation
-- and cancellation revoke both in one operation.
ALTER TABLE economy.tickets
    ADD COLUMN arena text CHECK (arena ~ '^[a-z][a-z0-9-]{0,47}$'),
    ADD COLUMN revision text CHECK (revision ~ '^[0-9a-f]{64}$'),
    ADD COLUMN protocol integer CHECK (protocol > 0),
    ADD COLUMN queued_at timestamptz,
    ADD COLUMN heartbeat timestamptz,
    ADD CHECK (num_nonnulls(arena,revision,protocol,queued_at,heartbeat) IN (0,5));
CREATE INDEX ticket_order ON economy.tickets(arena,revision,protocol,queued_at,ticket_id)
    WHERE arena IS NOT NULL;

CREATE TABLE economy.instances (
    match_id uuid PRIMARY KEY,
    endpoint text NOT NULL CHECK (length(endpoint) BETWEEN 3 AND 80),
    arena text NOT NULL,
    revision text NOT NULL,
    protocol integer NOT NULL,
    lineup jsonb NOT NULL CHECK (octet_length(lineup::text)<=65536),
    started_at timestamptz NOT NULL DEFAULT now(),
    ready boolean NOT NULL DEFAULT false,
    expires_at timestamptz NOT NULL DEFAULT now()+interval '1 minute',
    UNIQUE(endpoint)
);
CREATE TABLE economy.assignments (
    account_id uuid PRIMARY KEY,
    match_id uuid NOT NULL REFERENCES economy.instances ON DELETE CASCADE,
    ticket_id uuid UNIQUE NOT NULL,
    FOREIGN KEY(match_id,account_id) REFERENCES economy.match_seats(match_id,account_id)
);

CREATE FUNCTION economy.poll(p_account uuid,p_ticket uuid)
RETURNS jsonb LANGUAGE plpgsql SET search_path=pg_catalog AS $$
DECLARE
    assignment jsonb;
BEGIN
    UPDATE economy.tickets SET heartbeat=clock_timestamp() WHERE account_id=p_account AND ticket_id=p_ticket
        AND arena IS NOT NULL AND expires_at>clock_timestamp();
    IF FOUND THEN RETURN '{"state":"queued"}'; END IF;
    SELECT CASE WHEN i.ready THEN jsonb_build_object('state','ready','endpoint',i.endpoint,
        'matchId',i.match_id,'map',i.arena,'revision',i.revision,'protocol',i.protocol,
        'seat',s.seat,'lineup',i.lineup) ELSE '{"state":"starting"}'::jsonb END
    INTO assignment FROM economy.assignments a JOIN economy.instances i USING(match_id)
        JOIN economy.match_seats s ON s.match_id=a.match_id AND s.account_id=a.account_id
    WHERE a.account_id=p_account AND a.ticket_id=p_ticket AND i.expires_at>clock_timestamp();
    RETURN coalesce(assignment,'{"state":"expired"}'::jsonb);
END $$;

-- Store bounded, opt-in aggregate samples. No chat, addresses, local paths,
-- arbitrary strings, credentials or crash dumps are accepted.
CREATE TABLE economy.client_reports (
    account_id uuid NOT NULL REFERENCES economy.accounts,
    match_id uuid NOT NULL,
    received_at timestamptz NOT NULL DEFAULT now(),
    kind text NOT NULL CHECK (kind IN ('frames','crash','disconnect')),
    frames integer NOT NULL CHECK (frames BETWEEN 0 AND 10000000),
    p95_us integer NOT NULL CHECK (p95_us BETWEEN 0 AND 60000000),
    code bigint NOT NULL CHECK (code BETWEEN 0 AND 4294967295),
    PRIMARY KEY(account_id,match_id,kind),
    FOREIGN KEY(match_id,account_id) REFERENCES economy.match_seats(match_id,account_id)
);
CREATE INDEX report_retention ON economy.client_reports(received_at);
COMMIT;
