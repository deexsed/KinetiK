#!/bin/sh
# Stage trusted executables beside the previous release. The operator supplies
# immutable content, role-specific environment files and TLS credentials.
set -eu
umask 022
usage() {
    echo "Usage: deploy.sh stage ROOT VERSION SERVER BACKEND SENDER | verify ROOT VERSION | activate ROOT VERSION SLOT..." >&2
    exit 2
}
[ "$#" -ge 3 ] || usage
root=$2
version=$3
case "$root" in /*) ;; *) usage;; esac
case "$version" in ''|.*|*[!0-9A-Za-z.-]*) usage;; esac
release="$root/releases/$version"
here=$(dirname "$(realpath "$0")")
service=kinetik-service@.service
slot_service=kinetik-slot@.service

inventory() (
    test ! -L "$1"
    cd "$1"
    set -- kinetik-game-backend kinetik-game-server kinetik-result-sender
    for file do test -x "$file"; done
    set -- "$@" "$service" "$slot_service" host.py
    # Do not let a truncated manifest select which files are checked.
    for file do
        test -f "$file" && test ! -L "$file" && test -s "$file" || exit 1
    done
    entries=$(find . -mindepth 1 -maxdepth 1 -printf .)
    test "${#entries}" -eq "$(($# + 1))"
    sha256sum "$@"
)

verify() {
    test -f "$1/manifest.sha256" && test ! -L "$1/manifest.sha256" || exit 1
    expected=$(inventory "$1")
    printf '%s\n' "$expected" | cmp - "$1/manifest.sha256"
}

case "$1" in
stage)
    [ "$#" -eq 6 ] || usage
    mkdir -p "$root/releases"
    test ! -e "$release" && test ! -L "$release" || exit 1
    staging=$(mktemp -d "$root/releases/.stage.XXXXXXXX")
    trap 'rm -rf -- "$staging"' EXIT
    install -m 755 -- "$4" "$staging/kinetik-game-server"
    install -m 755 -- "$5" "$staging/kinetik-game-backend"
    install -m 755 -- "$6" "$staging/kinetik-result-sender"
    install -m 644 "$here/$service" "$here/$slot_service" "$here/host.py" "$staging/"
    inventory "$staging" > "$staging/manifest.sha256"
    verify "$staging"
    chmod 755 "$staging"
    mv -nT "$staging" "$release"
    test ! -d "$staging"
    trap - EXIT
    ;;
verify)
    [ "$#" -eq 3 ] || usage
    verify "$release"
    ;;
activate)
    [ "$#" -ge 4 ] && [ "$root" = /opt/kinetik ] || usage
    shift 3
    exec 9>"$root/.activate.lock"
    flock -n 9
    verify "$release"
    systemctl show --property=Version --value >/dev/null
    for env in accounts results slot; do test -s "/etc/kinetik/$env.env"; done
    for slot do
        case "$slot" in ''|*[!0-9A-Za-z_-]*) usage;; esac
        test -s "/etc/kinetik/$slot.json"
        if systemctl is-failed --quiet "kinetik-slot@$slot"; then
            echo "Recover failed slot $slot before activation" >&2
            exit 1
        fi
    done
    # SIGTERM reaches only the supervisor. No new matches until the old
    # server exits and the sender confirms the persistent queue is empty.
    for slot do
        unit="kinetik-slot@$slot"
        if systemctl is-active --quiet "$unit"; then
            systemctl stop "$unit"
            test "$(systemctl show --property=Result --value "$unit")" = success
            test "$(systemctl show --property=ExecMainStatus --value "$unit")" = 0
        fi
    done
    install -m 644 "$release/$service" "$release/$slot_service" /etc/systemd/system/
    switch=$(mktemp -d "$root/.switch.XXXXXXXX")
    trap 'rm -f "$switch/next"; rmdir "$switch"' EXIT
    ln -sT "$release" "$switch/next"
    mv -Tf "$switch/next" "$root/current"
    rmdir "$switch"
    trap - EXIT
    systemctl daemon-reload
    systemctl restart kinetik-service@results kinetik-service@accounts
    for slot do systemctl start "kinetik-slot@$slot"; done
    ;;
*) usage;;
esac
