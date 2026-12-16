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
    'show --property=ActiveState --value kinetik-slot@depot') echo active ;;
    'show --property=ActiveState --value kinetik-slot@new') echo inactive ;;
    'show --property=ActiveState --value kinetik-slot@terrasses')
        [ "$fault" != query ] || exit 1
        if [ "$fault" = failed ]; then echo failed; else echo activating; fi ;;
    'stop kinetik-slot@depot kinetik-slot@terrasses') [ "$fault" != stop ] ;;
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
    fault=$1
    shift
    PATH="$root/bin" fault="$fault" /bin/sh "$drain_script" "$root" "$@"
}
drain none new
test "$(wc -l < "$calls")" -eq 1
drain none depot new terrasses
cmp - "$calls" <<'EXPECTED'
show --property=ActiveState --value kinetik-slot@depot
show --property=ActiveState --value kinetik-slot@new
show --property=ActiveState --value kinetik-slot@terrasses
stop kinetik-slot@depot kinetik-slot@terrasses
show --property=Result --value kinetik-slot@depot
show --property=ExecMainStatus --value kinetik-slot@depot
show --property=Result --value kinetik-slot@terrasses
show --property=ExecMainStatus --value kinetik-slot@terrasses
EXPECTED
reject drain none depot missing
test "$(wc -l < "$calls")" -eq 1
reject drain none 'depot*'
test ! -s "$calls"
for fault in query failed; do
    reject drain "$fault" depot new terrasses
    if grep -q '^stop ' "$calls"; then exit 1; fi
done
for fault in stop result status; do reject drain "$fault" depot new terrasses; done
echo "Concurrent slot drain order and failure checks passed"
