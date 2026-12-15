#!/usr/bin/env bash
# Operate on the explicit, dedicated KinetiK database as its non-admin owner.
set -euo pipefail
umask 077

fail() { printf '%s\n' "$*" >&2; exit 1; }
usage() { fail "Usage: database.sh backup DIR | migrate DIR API OPERATOR RECEIVER | restore DIR"; }
(( $# >= 2 )) || usage
mode=$1
directory=$2
: "${PGDATABASE:?Set PGDATABASE explicitly}" "${PGUSER:?Set PGUSER explicitly}"
[[ $PGDATABASE =~ ^[a-z_][a-z0-9_]{0,62}$ && $PGDATABASE != postgres && $PGDATABASE != template[01] ]] ||
    fail "Expected a dedicated database"
[[ $directory = /* && $directory != / ]] || fail "Use an absolute backup path"
export PGCONNECT_TIMEOUT=10 PGCLIENTENCODING=UTF8
sql=(psql -X -w -qAt -v ON_ERROR_STOP=1 -d "$PGDATABASE")
owner=$("${sql[@]}" -c "SELECT datdba = r.oid AND NOT (rolsuper OR rolcreatedb OR rolcreaterole OR rolreplication OR rolbypassrls)
    FROM pg_catalog.pg_database, pg_catalog.pg_roles r
    WHERE datname=current_database() AND rolname=current_user")
[[ $owner == t ]] || fail "Use the non-admin database owner"

backup() (
    mkdir -m 700 -- "$directory"
    cd -- "$directory"
    pg_dump -w -Fc --lock-wait-timeout=10s -d "$PGDATABASE" -f database.dump
    pg_restore --list database.dump >/dev/null
    sha256sum database.dump > SHA256SUMS.part
    mv SHA256SUMS.part SHA256SUMS
    printf 'Backup ready in %s\n' "$directory"
)

# Keep standalone SQL scripts transactional. Embed only their bodies into
# the combined schema + permissions transaction and reject wrapper drift.
body() {
    awk '
        {sub(/\r$/, "")}
        /^BEGIN;$/ {if (state != 0) exit 1; state=1; next}
        /^COMMIT;$/ {if (state != 1) exit 1; state=2; next}
        state == 1 {print; next}
        !/^(--.*|[[:space:]]*)$/ {exit 1}
        END {if (state != 2) exit 1}
    ' "$1"
}

case $mode in
    backup)
        (( $# == 2 )) || usage
        backup
        ;;
    migrate)
        (( $# == 5 )) || usage
        for role in "$3" "$4" "$5"; do
            [[ $role =~ ^[a-z_][a-z0-9_]{0,62}$ ]] || fail "Invalid role name"
        done
        roles=$("${sql[@]}" -v api="$3" -v operator="$4" -v receiver="$5" <<'SQL'
SELECT count(*) FROM pg_catalog.pg_roles r
 WHERE rolname IN (:'api', :'operator', :'receiver') AND rolcanlogin
   AND NOT (rolsuper OR rolcreatedb OR rolcreaterole OR rolreplication OR rolbypassrls)
   AND rolname <> current_user
   AND NOT EXISTS (SELECT FROM pg_catalog.pg_auth_members WHERE member=r.oid);
SQL
        )
        [[ $roles == 3 ]] || fail "Expected three distinct, unprivileged service roles"
        from006=$("${sql[@]}" -c "SELECT to_regclass('economy.match_seats') IS NOT NULL
            AND to_regclass('economy.tickets') IS NOT NULL AND to_regclass('economy.instances') IS NULL")
        [[ $from006 == t ]] || fail "Expected schema 006"
        migrations=${KINETIK_MIGRATIONS:-"$(dirname -- "$0")/../../backend/economy"}
        schema=$(body "$migrations/007_matchmaking.sql")
        grants=$(body "$migrations/grants.sql")
        backup
        "${sql[@]}" -v api="$3" -v operator="$4" -v receiver="$5" <<SQL
BEGIN;
SET LOCAL lock_timeout='10s';
SET LOCAL statement_timeout='2min';
SET LOCAL search_path=pg_catalog;
$schema
$grants
COMMIT;
SQL
        printf 'Schema 007 and service grants committed\n'
        ;;
    restore)
        (( $# == 2 )) || usage
        [[ ! -L $directory ]] || fail "Linked backup directory"
        cd -- "$directory"
        for file in database.dump SHA256SUMS; do
            [[ -f $file && ! -L $file ]] || fail "Missing or linked backup file"
        done
        [[ $(sha256sum database.dump) == "$(<SHA256SUMS)" ]] || fail "Backup digest mismatch"
        empty=$("${sql[@]}" -c "SELECT NOT EXISTS (
            SELECT FROM pg_catalog.pg_namespace WHERE nspname NOT LIKE 'pg\_%'
              AND nspname NOT IN ('public','information_schema'))
            AND NOT EXISTS (SELECT FROM pg_catalog.pg_depend
              WHERE refclassid='pg_catalog.pg_namespace'::regclass AND refobjid='public'::regnamespace)")
        [[ $empty == t ]] || fail "Restore requires a new empty database"
        pg_restore -w --single-transaction --no-owner -d "$PGDATABASE" database.dump
        printf 'Restored %s\n' "$PGDATABASE"
        ;;
    *) usage ;;
esac
