#!/bin/sh
# Background only: never delay camera/Wi-Fi startup. Clock control is opt-in
# and active only while the camera-side local-only network policy is ready.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
package=/system/streaming-v1
setting=/data/eufy-control/time-server
runtime=/tmp/eufy-clock
isolation=/tmp/eufy-local-only/ready
umask 077
[ -f "$setting" ] && [ ! -L "$setting" ] || exit 0
server=$(cat "$setting")
printf '%s\n' "$server" | awk -F . '
 NF!=4 {exit 1}
 {for(i=1;i<=4;i++) if($i!~/^[0-9]+$/ || $i>255 || (length($i)>1 && substr($i,1,1)=="0")) exit 1;
 if(!($1==10 || ($1==172 && $2>=16 && $2<=31) || ($1==192 && $2==168))) exit 1}' || exit 1
# mkdir owns this boot's service instance; a failed instance is not silently
# restarted with permission to step the clock again.
mkdir "$runtime" || exit 1
printf '%s\n' "$server" > "$runtime/server"
cat /proc/sys/kernel/random/boot_id > "$runtime/boot-id"
child=
child_start=
status() {
    printf '%s\n' "$1" > "$runtime/status.new"
    mv "$runtime/status.new" "$runtime/status"
}
process_start() {
    awk '{sub(/^.*\) /, ""); print $20}' "/proc/$1/stat" 2>/dev/null || :
}
alive() {
    [ -n "$child" ] && [ -n "$child_start" ] &&
        [ "$(process_start "$child")" = "$child_start" ] && kill -0 "$child" 2>/dev/null
}
stop_child() {
    if alive; then
        kill "$child" 2>/dev/null || :
        n=0
        while alive && [ "$n" -lt 5 ]; do sleep 1; n=$((n+1)); done
        if alive; then kill -KILL "$child" 2>/dev/null || :; fi
    fi
    if [ -n "$child" ]; then wait "$child" 2>/dev/null || :; fi
    child=; child_start=
}
cleanup() { stop_child; }
trap cleanup EXIT
trap 'status stopped; exit 0' HUP INT TERM
configured() { [ -f "$setting" ] && [ ! -L "$setting" ] && [ "$(cat "$setting")" = "$server" ]; }
active() { configured && [ -f "$isolation" ]; }
# One explicit IPv4 source. No pools, includes, DHCP sources or public fallback.
# Server and command UDP ports are closed. Monitoring uses a private Unix socket.
cat > "$runtime/common.conf" <<CONFIG
port 0
cmdport 0
bindcmdaddress $runtime/chronyd.sock
pidfile $runtime/chronyd.pid
maxdistance 1.5
maxslewrate 500
maxdrift 500
leapsecmode slew
CONFIG
printf 'server %s iburst minpoll 4 maxpoll 6 maxdelay 0.5\n' "$server" > "$runtime/steady.conf"
cat "$runtime/common.conf" >> "$runtime/steady.conf"
printf 'maxchange 5 0 0\n' >> "$runtime/steady.conf"
# A LAN source may become reachable after iburst has exhausted its attempts.
# Keep acquisition polls four seconds apart within the existing boot deadline;
# normal tracking retains its lower query rate and never gains step permission.
printf 'server %s iburst minpoll 2 maxpoll 2 maxdelay 0.5\n' "$server" > "$runtime/initial.conf"
cat "$runtime/common.conf" >> "$runtime/initial.conf"
# Normal acquisition survives the vendor's early restoration of the saved
# wall clock. -q aborts on that external jump before it can select a source.
# Only the first source update may step; later large corrections still fail.
printf 'makestep 0.5 1\nmaxchange 5 1 0\n' >> "$runtime/initial.conf"
# Initial correction is a separate bounded process. It cannot recur after a
# daemon crash or a later isolation trial in this boot. Steady mode never steps.
start_child() {
    phase=$1; shift
    # Keep the one-shot correction evidence when steady tracking starts.
    # Append steady attempts so an isolation transition cannot erase a failure.
    "$package/clock-child" "$package/chronyd" -d -4 "$@" >> "$runtime/$phase.log" 2>&1 &
    child=$!; child_start=$(process_start "$child")
}
status waiting-for-isolation
while configured; do
    if ! active; then sleep 2; continue; fi
    # Do not run two independent clock disciplines or overwrite their state.
    # The vendor also has an external ntpclient launcher. This process check
    # does not cover its embedded time_calibration thread; retain isolation.
    if [ -n "$(pidof ntpd chronyd ntpclient 2>/dev/null || :)" ]; then status competing-time-service; exit 1; fi
    if [ ! -f "$runtime/initial-attempted" ]; then
        touch "$runtime/initial-attempted"
        uptime=$(awk '{print int($1)}' /proc/uptime)
        case "$uptime" in ''|*[!0-9]*) status invalid-uptime; exit 1;; esac
        remaining=$((180-uptime))
        if [ "$remaining" -gt 0 ]; then
            [ "$remaining" -le 120 ] || remaining=120
            status initial-correction
            start_child initial -t "$remaining" -f "$runtime/initial.conf"
            while alive && active; do sleep 1; done
            if ! active; then stop_child; status waiting-for-isolation; continue; fi
            if wait "$child"; then
                printf '0\n' > "$runtime/initial-exit"
                status initial-correction-complete
            else
                result=$?
                printf '%s\n' "$result" > "$runtime/initial-exit"
                status initial-correction-failed
            fi
            child=; child_start=
        fi
    fi
    active || continue
    status tracking
    start_child steady -R -f "$runtime/steady.conf"
    while alive && active; do sleep 2; done
    if active; then
        stop_child; status clock-service-failed; exit 1
    fi
    stop_child; status waiting-for-isolation
done
status disabled-or-configuration-changed
