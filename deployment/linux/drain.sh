#!/bin/sh
# Called by deploy.sh with a config directory and slot names. Queue all stop jobs before
# waiting for any one match to finish and its result queue to drain.
set -eu
[ "$#" -ge 2 ] || exit 2
config=$1
shift

# The loop iterates over the original list. Replace each name with its unit
# and omit inactive slots, including those not yet started on first install.
for slot do
    shift
    case "$slot" in ''|*[!0-9A-Za-z_-]*) echo "Invalid slot name" >&2; exit 2 ;; esac
    test -s "$config/$slot.json"
    unit="kinetik-slot@$slot"
    state=$(systemctl show --property=ActiveState --value "$unit")
    case "$state" in
        inactive) ;;
        active|activating|deactivating|reloading) set -- "$@" "$unit" ;;
        *) echo "Cannot drain $unit in state $state" >&2; exit 1 ;;
    esac
done
[ "$#" -gt 0 ] || exit 0
systemctl stop "$@"
for unit do
    test "$(systemctl show --property=Result --value "$unit")" = success
    test "$(systemctl show --property=ExecMainStatus --value "$unit")" = 0
done
