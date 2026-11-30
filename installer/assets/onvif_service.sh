#!/bin/sh
# Opt-in background supervisor; credentials/configuration are regenerated in RAM.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
state=/data/eufy-onvif
runtime=/tmp/eufy-onvif-service
native=/userdata/user_info/record.ini
umask 077
[ -d "$state" ] && [ ! -L "$state" ] || exit 1
[ -f "$state/enabled" ] && [ ! -L "$state/enabled" ] || exit 0
(cd "$state" && md5sum -c manifest.md5 >/dev/null 2>&1)
mkdir "$runtime" || exit 1
printf '%s\n' "$$" > "$runtime/pid"
child=; child_start=; signature=; failures=0; credentials_at_start=; confirmed_identity=; healthy_since=
status() { printf '%s\n' "$1" > "$runtime/status.new"; mv "$runtime/status.new" "$runtime/status"; }
start_time() { awk '{sub(/^.*\) /, ""); print $20}' "/proc/$1/stat" 2>/dev/null || :; }
start_time "$$" > "$runtime/start"
alive() { [ -n "$child" ] && [ -n "$child_start" ] && [ "$(start_time "$child")" = "$child_start" ] && kill -0 "$child" 2>/dev/null; }
stop_child() {
    if alive; then
        kill "$child" 2>/dev/null || :
        n=0; while alive && [ "$n" -lt 5 ]; do sleep 1; n=$((n+1)); done
        if alive; then kill -KILL "$child" 2>/dev/null || :; fi
    fi
    if [ -n "$child" ]; then wait "$child" 2>/dev/null || :; fi
    child=; child_start=; signature=; healthy_since=
}
cleanup() { stop_child; rm -f "$runtime/config" "$runtime/config.new" "$runtime/pid" "$runtime/start" "$runtime/status" "$runtime/status.new" "$runtime/last-result.json"; rmdir "$runtime" 2>/dev/null || :; }
trap cleanup EXIT
trap 'exit 0' HUP INT TERM
# Set inherited bounds only on this optional service, never on vendor processes.
ulimit -c 0
ulimit -n 64
ulimit -v 16384
export EUFY_ONVIF_PERSISTENT=1
while [ -f "$state/enabled" ] && [ ! -L "$state/enabled" ]; do
    eligible=yes
    boot_status=$(cat /tmp/eufy-streaming/status 2>/dev/null || :)
    [ ! -e /userdata/user_info/.eufy-rtsp-config-lock ] || eligible=no
    [ ! -e /userdata/user_info/.eufy-motion-lock ] || eligible=no
    ip=$(ip -4 addr show dev wlan0 2>/dev/null | awk '/inet / {split($2,a,"/"); print a[1]}')
    printf '%s\n' "$ip" | awk -F. 'NR!=1 || NF!=4 {exit 1} {for(i=1;i<=4;i++)if($i!~/^[0-9]+$/||$i>255)exit 1;
        if(!($1==10||($1==172&&$2>=16&&$2<=31)||($1==192&&$2==168)))exit 1}' || eligible=no
    pid=$(pidof home_security || :)
    case "$pid" in ''|*[!0-9]*) eligible=no;; esac
    main_start=
    if [ "$eligible" = yes ]; then main_start=$(start_time "$pid"); fi
    case "$main_start" in ''|*[!0-9]*) eligible=no;; esac
    main_identity="$pid:$main_start"
    # Confirm once per process identity. Routine health checks briefly replace
    # "confirmed" with progress states; they must not tear down a healthy feed.
    # Unknown/failure states invalidate the latch, as does a new PID/start time.
    case "$boot_status" in
        confirmed) if [ "$eligible" = yes ]; then confirmed_identity=$main_identity; fi;;
        video-and-audio-configured|ready-for-playback-verification)
            [ -n "$confirmed_identity" ] && [ "$confirmed_identity" = "$main_identity" ] || eligible=no;;
        *) confirmed_identity=; eligible=no;;
    esac
    # Read the running boot selection. A saved next-boot change or a failed HEVC
    # initialization must never cause us to advertise a codec not being served.
    codec=h264
    if [ -e /system/streaming-v1/video-codec-version ]; then
        codec=$(cat /tmp/eufy-streaming/video-codec 2>/dev/null || :)
        [ ! -L /tmp/eufy-streaming/video-codec ] || eligible=no
    fi
    case "$codec" in h264|h265) ;; *) eligible=no;; esac
    audio_profile=lc16
    if [ -e /tmp/eufy-streaming/audio-stream-mode ] || [ -L /tmp/eufy-streaming/audio-stream-mode ]; then
        [ ! -L /tmp/eufy-streaming/audio-stream-mode ] || eligible=no
        case "$(cat /tmp/eufy-streaming/audio-stream-mode 2>/dev/null || :)" in
            stream48|record48|plain48) audio_profile=lc48;;
            *) eligible=no;;
        esac
    fi
    frame_rate=25
    if [ -e /tmp/eufy-streaming/frame-rate ] || [ -L /tmp/eufy-streaming/frame-rate ]; then
        frame_rate=unknown
        if [ -f /tmp/eufy-streaming/frame-rate ] && [ ! -L /tmp/eufy-streaming/frame-rate ] &&
           [ "$(wc -c < /tmp/eufy-streaming/frame-rate)" -le 3 ] && [ "$(cat /tmp/eufy-streaming/frame-rate)" = 20 ]; then
            frame_rate=20
        else eligible=no; fi
    fi
    resolution=1080p
    if [ -e /tmp/eufy-streaming/rtsp-resolution ] || [ -L /tmp/eufy-streaming/rtsp-resolution ]; then
        resolution=unknown
        if [ -f /tmp/eufy-streaming/rtsp-resolution ] && [ ! -L /tmp/eufy-streaming/rtsp-resolution ] &&
           [ "$(wc -c < /tmp/eufy-streaming/rtsp-resolution)" -le 8 ]; then
            resolution=$(cat /tmp/eufy-streaming/rtsp-resolution)
        fi
        case "$resolution" in 2k-1[0-9]00|2k-2000) ;; *) eligible=no;; esac
    fi
    # Parser rejects ambiguous/auth-disabled settings and never evaluates text.
    if ! awk -v codec="$codec" -v audio_profile="$audio_profile" -v frame_rate="$frame_rate" -v resolution="$resolution" -f "$state/config.awk" "$native" "$state/template.conf" > "$runtime/config.new"; then eligible=no; fi
    config_hash=$(md5sum "$runtime/config.new" | awk '{print $1}')
    credential_hash=$(awk '/^(user|password)=/' "$runtime/config.new" | md5sum | awk '{print $1}')
    if [ "$eligible" = yes ]; then
        [ -n "$credentials_at_start" ] || credentials_at_start=$credential_hash
        [ "$credential_hash" = "$credentials_at_start" ] || eligible=no
    fi
    current="$ip:$main_identity:$config_hash"
    if [ "$eligible" != yes ]; then
        stop_child; failures=0; status waiting-for-camera; sleep 5; continue
    fi
    if alive && [ "$signature" != "$current" ]; then stop_child; failures=0; fi
    if ! alive; then
        stop_child
        # An interrupted supervisor may leave ownership ambiguous: never erase it.
        if [ -e /tmp/eufy-onvif ] || [ -e /dev/shm/eufy_onvif_subscription ] || [ -e /dev/shm/sem.eufy_onvif_lock ]; then
            status stale-runtime; sleep 10; continue
        fi
        if [ "$failures" -gt 0 ]; then
            status retry-backoff
            delay=5; [ "$failures" -lt 3 ] || delay=60
            while [ "$delay" -gt 0 ] && [ -f "$state/enabled" ]; do sleep 1; delay=$((delay-1)); done
            [ -f "$state/enabled" ] || break
        fi
        failures=$((failures+1))
        mv "$runtime/config.new" "$runtime/config"
        signature=$current
        status starting
        (cd "$state/package"; exec ./onvif-trial "$ip" wlan0 8899 0 "$runtime/config" "$pid") >"$runtime/last-result.json" 2>/dev/null &
        child=$!; child_start=$(start_time "$child")
        sleep 1
        if ! alive; then
            status retry-backoff
            continue
        fi
    fi
    child_state=$(cat /tmp/eufy-onvif/status 2>/dev/null || echo starting)
    if [ "$child_state" = running ]; then
        # A stable service earns a fresh restart budget. Use uptime rather than
        # the adjustable camera clock; brief crash loops retain their backoff.
        uptime=$(awk '{printf "%.0f\n", int($1)}' /proc/uptime 2>/dev/null || :)
        case "$uptime" in ''|*[!0-9]*) healthy_since=;;
            *) [ -n "$healthy_since" ] || healthy_since=$uptime
               if [ "$uptime" -ge "$healthy_since" ] && [ "$((uptime-healthy_since))" -ge 30 ]; then failures=0; fi;;
        esac
    else healthy_since=; fi
    status "$child_state"
    sleep 5
 done
