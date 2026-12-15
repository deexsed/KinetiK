#!/bin/sh
# Stage trusted executables beside the previous release. The operator supplies
# immutable content, role-specific environment files and TLS credentials.
set -eu
umask 022
usage() {
    echo "Usage: deploy.sh stage ROOT VERSION SERVER BACKEND SENDER | activate ROOT VERSION SLOT..." >&2
    exit 2
}
[ "$#" -ge 3 ] || usage
root=$2
version=$3
case "$root" in /*) ;; *) usage;; esac
case "$version" in ''|.*|*[!0-9A-Za-z.-]*) usage;; esac
release="$root/releases/$version"
here=$(dirname "$(realpath "$0")")
case "$1" in
stage)
    [ "$#" -eq 6 ] || usage
    mkdir -p "$root/releases"
    mkdir "$release"
    install -m 755 "$4" "$release/kinetik-game-server"
    install -m 755 "$5" "$release/kinetik-game-backend"
    install -m 755 "$6" "$release/kinetik-result-sender"
    install -m 644 "$here"/kinetik-*.service "$here/host.py" "$release/"
    (cd "$release" && sha256sum kinetik-* host.py > manifest.sha256)
    ;;
activate)
    [ "$#" -ge 4 ] && [ "$root" = /opt/kinetik ] || usage
    shift 3
    (cd "$release" && sha256sum -c manifest.sha256)
    for slot do
        case "$slot" in ''|*[!0-9A-Za-z_-]*) usage;; esac
        test -r "/etc/kinetik/$slot.json"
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
    install -m 644 "$release"/kinetik-*.service /etc/systemd/system/
    ln -s "$release" "$root/next"
    mv -Tf "$root/next" "$root/current"
    systemctl daemon-reload
    systemctl restart kinetik-service@results kinetik-service@accounts
    for slot do systemctl start "kinetik-slot@$slot"; done
    ;;
*) usage;;
esac
