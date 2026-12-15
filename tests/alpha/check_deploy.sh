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
