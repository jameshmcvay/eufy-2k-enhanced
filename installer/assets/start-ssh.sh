#!/bin/sh
# Runs in the background; failure must not prevent stock services starting.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
state=/userdata/eufy-diagnostic
awk '$2 == "/userdata" && $4 ~ /(^|,)rw(,|$)/ { ok=1 } END { exit !ok }' /proc/mounts
[ ! -L "$state" ]
mkdir -p "$state"
chown 0:0 "$state"
chmod 700 "$state"
[ ! -e "$state/disabled" ] || exit 0
umask 077
[ ! -L "$state/authorized_keys" ]
cp /system/diagnostic/authorized_keys "$state/authorized_keys"
chown 0:0 "$state/authorized_keys"
chmod 600 "$state/authorized_keys"
[ ! -L "$state/ssh_host_ed25519_key" ]
if [ ! -f "$state/ssh_host_ed25519_key" ]; then
    /system/diagnostic/dropbearkey -t ed25519 -f "$state/ssh_host_ed25519_key"
    sync
fi
chown 0:0 "$state/ssh_host_ed25519_key"
chmod 600 "$state/ssh_host_ed25519_key"

# Provisioning after factory reset can take longer than three minutes.
# This background service waits for Wi-Fi without delaying vendor startup.
# Never bind to all interfaces or a public address just to obtain access.
echo 'Diagnostic SSH: waiting for a private wlan0 address.' >&2
listener=
listener_start=
bound=
process_start() {
    # Linux stat's comm field can contain spaces; remove it before counting.
    awk '{sub(/^.*\) /, ""); print $20}' "/proc/$1/stat" 2>/dev/null || :
}
listener_alive() {
    [ -n "$listener" ] && [ -n "$listener_start" ] &&
        [ "$(process_start "$listener")" = "$listener_start" ] &&
        kill -0 "$listener" 2>/dev/null
}
stop_listener() {
    if listener_alive; then
        kill "$listener" 2>/dev/null || :
        # Dropbear normally exits immediately. Bound shutdown so recovery
        # cannot hang forever on a wedged listener; never signal a reused PID.
        attempts=0
        while listener_alive && [ "$attempts" -lt 5 ]; do
            sleep 1
            attempts=$((attempts+1))
        done
        if listener_alive; then kill -KILL "$listener" 2>/dev/null || :; fi
    fi
    if [ -n "$listener" ]; then wait "$listener" 2>/dev/null || :; fi
    listener=; listener_start=; bound=
}
trap stop_listener EXIT
trap 'exit 0' INT TERM HUP
while :; do
    [ ! -e "$state/disabled" ] || exit 0
    address=$(ip -4 addr show dev wlan0 2>/dev/null | awk '
        $1 == "inet" { split($2,a,"/"); split(a[1],b,".");
          if (b[1] == 10 || (b[1] == 192 && b[2] == 168) ||
              (b[1] == 172 && b[2] >= 16 && b[2] <= 31)) { print a[1]; exit } }')
    if [ "$address" != "$bound" ] || ! listener_alive; then
        stop_listener
    fi
    if [ -n "$address" ] && [ -z "$listener" ]; then
        # Password login, forwarding, and SFTP are disabled at build time.
        /system/diagnostic/dropbear -F -E -e -p "$address:2222" \
            -D "$state" -r "$state/ssh_host_ed25519_key" \
            -P /tmp/eufy-diagnostic-ssh.pid -I 1800 -T 3 &
        listener=$!
        listener_start=$(process_start "$listener")
        bound=$address
    fi
    sleep 2
done
