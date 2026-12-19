#!/bin/sh
# Keeps the pan and tilt HomeKit service running, and clears the failed-start count.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
state=/data/eufy-ptz
keep=/data/eufy-ptz-state
runtime=/tmp/eufy-ptz
umask 077
# Absent when this boot runs without the module.
[ -f "$runtime/ptz-control.so" ] && [ -d "$keep" ] && [ ! -L "$keep" ] || exit 0
mkdir "$runtime/service" || exit 1
child=; failures=0; confirmed=
alive() { [ -n "$child" ] && grep -q ptzd "/proc/$child/cmdline" 2>/dev/null; }
cleanup() {
    if alive; then kill "$child" 2>/dev/null || :; fi
    rm -f "$runtime/service/pid"
    rmdir "$runtime/service" 2>/dev/null || :
}
trap cleanup EXIT
trap 'exit 0' HUP INT TERM
ulimit -c 0
ulimit -n 64
while [ -f "$state/enabled" ] && [ ! -L "$state/enabled" ]; do
    if [ -z "$confirmed" ] && [ "$(cat /tmp/eufy-streaming/status 2>/dev/null || :)" = confirmed ]; then
        rm -f "$state/pending"; sync; confirmed=1
    fi
    if alive; then
        [ "$failures" = 0 ] || failures=$((failures-1))
    else
        # Repeated failures wait longer, up to a minute.
        [ "$failures" -ge 12 ] || failures=$((failures+2))
        sleep $((failures*5-9))
        "$state/ptzd" serve "$keep" wlan0 47130 </dev/null >"$runtime/last-result" 2>&1 &
        child=$!
        echo "$child" > "$runtime/service/pid"
    fi
    sleep 5
done
