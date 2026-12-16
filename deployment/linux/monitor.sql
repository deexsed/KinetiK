-- Run as the launcher. Only aggregate client data is exported.
\set ON_ERROR_STOP on
BEGIN;
SET LOCAL statement_timeout = '10s';
DELETE FROM economy.client_reports WHERE received_at < now() - interval '14 days';
DELETE FROM economy.tickets WHERE expires_at <= now();
-- Match the pool key and eligibility window in allocate() before counting seats.
SELECT arena, revision, protocol, count(*) AS waiting,
       max(extract(epoch FROM now()-queued_at))::integer AS oldest_seconds
FROM economy.tickets
WHERE heartbeat > now() - interval '15 seconds' AND expires_at > now() + interval '5 seconds'
GROUP BY arena, revision, protocol ORDER BY arena, revision, protocol;
SELECT arena, revision, protocol, count(*) FILTER (WHERE ready AND expires_at > now()) AS ready,
       count(*) FILTER (WHERE NOT ready AND expires_at > now()) AS starting,
       count(*) FILTER (WHERE expires_at <= now()) AS stale
FROM economy.instances GROUP BY arena, revision, protocol ORDER BY arena, revision, protocol;
SELECT kind, code, count(*) AS reports,
       percentile_disc(0.95) WITHIN GROUP (ORDER BY p95_us) FILTER (WHERE kind='frames') AS p95_of_p95_us
FROM economy.client_reports WHERE received_at >= now() - interval '24 hours'
GROUP BY kind, code ORDER BY reports DESC LIMIT 100;
COMMIT;
