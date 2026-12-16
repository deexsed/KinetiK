#!/usr/bin/env bash
# Requires a disposable, empty database with schema 007 and service grants.
set -euo pipefail
: "${PGDATABASE:?Set a disposable database}" "${PGUSER:?Set the schema owner}"
operator=${1:?Expected the launcher role}
monitor=$(dirname "$(realpath "$0")")/../../deployment/linux/monitor.sql
sql=(psql -XqAtw -v ON_ERROR_STOP=1)
"${sql[@]}" <<'SQL'
BEGIN;
DO $$ BEGIN
    IF EXISTS (SELECT FROM economy.accounts) OR EXISTS (SELECT FROM economy.instances) THEN
        RAISE EXCEPTION 'Use an empty test database';
    END IF;
END $$;
INSERT INTO economy.accounts(nickname) SELECT 'Игрок'||i FROM generate_series(1,6) i;
INSERT INTO economy.tickets(account_id,secret,arena,revision,protocol,queued_at,heartbeat,expires_at)
SELECT id, decode(repeat('00',32),'hex'), 'depot', repeat(CASE WHEN i=2 THEN 'b' ELSE 'a' END,64),
       CASE WHEN i=3 THEN 9 ELSE 8 END, now()-interval '1 minute',
       CASE WHEN i=4 THEN now()-interval '30 seconds' ELSE now() END,
       now()+CASE i WHEN 5 THEN interval '4 seconds' WHEN 6 THEN interval '-1 minute'
                  ELSE interval '2 minutes' END
FROM (SELECT id,row_number() OVER (ORDER BY nickname) i FROM economy.accounts) players;
INSERT INTO economy.instances(match_id,endpoint,arena,revision,protocol,lineup,ready,expires_at)
SELECT gen_random_uuid(),'127.0.0.1:'||(29000+i),'depot',repeat(CASE WHEN i=2 THEN 'b' ELSE 'a' END,64),
       8,'{}',i<>2,now()+CASE WHEN i=3 THEN interval '-1 minute' ELSE interval '1 minute' END
FROM generate_series(1,3) i;
INSERT INTO economy.match_seats SELECT gen_random_uuid(),1,id FROM economy.accounts;
INSERT INTO economy.client_reports(account_id,match_id,received_at,kind,frames,p95_us,code)
SELECT account_id,match_id,now()-CASE nickname WHEN 'Игрок1' THEN interval '15 days'
       WHEN 'Игрок2' THEN interval '2 days' ELSE interval '1 hour' END,'frames',600,12000,0
FROM economy.match_seats JOIN economy.accounts ON id=account_id;
COMMIT;
SQL

report=$(PGUSER="$operator" "${sql[@]}" -f "$monitor")
printf '%s\n' "$report"
a=$(printf 'a%.0s' {1..64})
b=$(printf 'b%.0s' {1..64})
mapfile -t rows <<<"$report"
[[ ${#rows[@]} == 6 ]]
[[ ${rows[0]} == "depot|$a|8|1|"* && ${rows[1]} == "depot|$a|9|1|"* && ${rows[2]} == "depot|$b|8|1|"* ]]
[[ ${rows[3]} == "depot|$a|8|1|0|1" && ${rows[4]} == "depot|$b|8|0|1|0" ]]
[[ ${rows[5]} == 'frames|0|4|12000' ]]
[[ $("${sql[@]}" -c 'SELECT (SELECT count(*) FROM economy.tickets),count(*) FROM economy.client_reports') == '5|5' ]]
