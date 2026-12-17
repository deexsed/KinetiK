#!/bin/sh
# Offline test with real Linux binaries. Never invokes systemctl.
set -eu
[ "$#" -eq 4 ] || { echo "Expected WORKDIR SERVER BACKEND SENDER" >&2; exit 2; }
script=$(dirname "$(realpath "$0")")/../../deployment/linux/deploy.sh
root=$(mktemp -d "$(realpath "$1")/deployment.XXXXXXXX")
trap 'rm -rf -- "$root"' EXIT
shift
stage() { sh "$script" stage "$root" alpha.1 "$@"; }
verify() { sh "$script" verify "$root" alpha.1; }
reject() {
    if "$@"; then echo "Unexpected success of $1" >&2; exit 1; fi
}

release="$root/releases/alpha.1"
reject stage "$1" "$root/missing" "$3"
test ! -e "$release"
stage "$@"
verify
reject stage "$@"
cp "$release/manifest.sha256" "$root/manifest"
head -1 "$root/manifest" > "$release/manifest.sha256"
reject verify
cp "$root/manifest" "$release/manifest.sha256"
extra="$release/kinetik-unlisted.service"
cp "$release/kinetik-slot@.service" "$extra"
reject verify
rm "$extra"
mv "$release/host.py" "$root/host.py"
ln -s "$root/host.py" "$release/host.py"
reject verify
mv -Tf "$root/host.py" "$release/host.py"
chmod 644 "$release/kinetik-result-sender"
reject verify
chmod 755 "$release/kinetik-result-sender"
verify
echo corrupted >> "$release/host.py"
reject verify
echo "Deployment retries, immutable versions and inventory checks passed"

# Only the test double is in PATH. No request can reach the host manager.
mkdir "$root/bin"
cat > "$root/bin/systemctl" <<'SH'
#!/bin/sh
set -eu
echo "$*" >> "$calls"
case "$*" in
    'list-units --plain --full --no-legend --no-pager kinetik-slot@*.service')
        if [ -f "$calls.stopped" ]; then
            [ "$fault" != recheck ] || exit 1
            if [ "$fault" = late ]; then echo 'kinetik-slot@late.service loaded activating start'; fi
        else
            [ "$fault" != inventory ] || exit 1
            [ "$fault" != empty ] || exit 0
            echo 'kinetik-slot@depot.service loaded active running KinetiK match slot depot'
            echo 'kinetik-slot@terrasses.service loaded activating start'
            if [ "$fault" = omitted ]; then echo 'kinetik-slot@depot2.service loaded failed failed'; fi
        fi ;;
    'show --property=ActiveState --value kinetik-slot@depot') echo active ;;
    'show --property=ActiveState --value kinetik-slot@new') echo inactive ;;
    'show --property=ActiveState --value kinetik-slot@terrasses')
        [ "$fault" != query ] || exit 1
        if [ "$fault" = failed ]; then echo failed; else echo activating; fi ;;
    'stop kinetik-slot@depot kinetik-slot@terrasses')
        [ "$fault" != stop ] || exit 1
        : > "$calls.stopped" ;;
    'show --property=Result --value kinetik-slot@terrasses')
        if [ "$fault" = result ]; then echo exit-code; else echo success; fi ;;
    'show --property=ExecMainStatus --value kinetik-slot@terrasses')
        if [ "$fault" = status ]; then echo 1; else echo 0; fi ;;
    'show --property=Result --value kinetik-slot@depot') echo success ;;
    'show --property=ExecMainStatus --value kinetik-slot@depot') echo 0 ;;
    *) exit 2 ;;
esac
SH
chmod 700 "$root/bin/systemctl"
calls="$root/calls"
export calls
drain_script="$(dirname "$script")/drain.sh"
for slot in depot new terrasses; do echo '{}' > "$root/$slot.json"; done
drain() {
    : > "$calls"
    rm -f "$calls.stopped"
    fault=$1
    shift
    PATH="$root/bin" fault="$fault" /bin/sh "$drain_script" "$root" "$@"
}
drain empty new
test "$(wc -l < "$calls")" -eq 2
reject_before_stop() {
    reject drain "$@"
    if grep -q '^stop ' "$calls"; then
        echo "Unexpected stop during preflight: $*" >&2
        exit 1
    fi
}
reject_before_stop none new
reject_before_stop none depot
drain none depot new terrasses
cmp - "$calls" <<'EXPECTED'
show --property=ActiveState --value kinetik-slot@depot
show --property=ActiveState --value kinetik-slot@new
show --property=ActiveState --value kinetik-slot@terrasses
list-units --plain --full --no-legend --no-pager kinetik-slot@*.service
stop kinetik-slot@depot kinetik-slot@terrasses
show --property=Result --value kinetik-slot@depot
show --property=ExecMainStatus --value kinetik-slot@depot
show --property=Result --value kinetik-slot@terrasses
show --property=ExecMainStatus --value kinetik-slot@terrasses
list-units --plain --full --no-legend --no-pager kinetik-slot@*.service
EXPECTED
reject_before_stop none depot missing
test "$(wc -l < "$calls")" -eq 1
reject_before_stop none 'depot*'
test ! -s "$calls"
for fault in query failed inventory omitted; do
    reject_before_stop "$fault" depot new terrasses
done
reject drain stop depot new terrasses
grep -qx 'stop kinetik-slot@depot kinetik-slot@terrasses' "$calls"
for fault in result status late recheck; do
    reject drain "$fault" depot new terrasses
    test -f "$calls.stopped"
done
echo "Concurrent slot drain order and failure checks passed"
