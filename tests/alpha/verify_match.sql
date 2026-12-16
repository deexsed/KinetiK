-- Run against the disposable test database after fill.py --depot-load,
-- lobby.ps1 -Measure -Diagnostics and completion of the slot drain.
\set ON_ERROR_STOP on
BEGIN READ ONLY;
SET LOCAL plpgsql.check_asserts = on;
SELECT set_config('kinetik.checked_match', :'match_id'::uuid::text, true);
DO $$
DECLARE
    id uuid := current_setting('kinetik.checked_match')::uuid;
    sample economy.client_reports%ROWTYPE;
    reward economy.match_rewards%ROWTYPE;
BEGIN
    ASSERT NOT EXISTS (SELECT FROM economy.instances WHERE match_id=id), 'Slot still running';
    ASSERT NOT EXISTS (SELECT FROM economy.assignments WHERE match_id=id), 'Leaked assignment';
    ASSERT (SELECT count(*) FROM kinetik_results.match_results WHERE match_id=id) = 1, 'Missing receipt';
    ASSERT (SELECT count(*) FROM economy.match_seats WHERE match_id=id) = 16, 'Incomplete roster';
    ASSERT (SELECT count(*) FROM economy.match_seats JOIN economy.match_rewards USING(match_id,account_id)
            WHERE match_id=id) = 16, 'Incomplete rewards';
    SELECT * INTO STRICT sample FROM economy.client_reports WHERE match_id=id;
    ASSERT sample.kind='frames' AND sample.frames>0 AND sample.p95_us>0, 'No timing samples';
    ASSERT (SELECT seat FROM economy.match_seats WHERE match_id=id AND account_id=sample.account_id)=16,
        'Unexpected telemetry owner';
    SELECT * INTO STRICT reward FROM economy.match_rewards WHERE match_id=id AND account_id=sample.account_id;
    ASSERT reward.reason='played' AND reward.xp>0 AND reward.credits>0, 'Missing active player award';
    RAISE NOTICE 'frames=% p95_us=% damage=% xp=% credits=%', sample.frames,sample.p95_us,
        reward.damage,reward.xp,reward.credits;
END $$;
ROLLBACK;
