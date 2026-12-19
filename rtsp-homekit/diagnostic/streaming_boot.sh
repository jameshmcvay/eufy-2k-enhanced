#!/bin/sh
# Versioned appfs hook. Stock launch is the default; SSH starts independently.
# No automatic firmware update or service killing. The coupled-audio gate may
# request one drained reboot after a verified early unconfirmed startup failure.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
package=/system/streaming-v1
state=/data/eufy-streaming
runtime=/tmp/eufy-streaming
mode=${1:-status}
stock_main=/system/bin/home_security
stock_push=/system/bin/pushMuxer
# Interrupted boots and start-up crashes retry within a bound; other refusals stay latched.
boot_retry() {
    if test -x "$package/boot-retry.sh" && test ! -L "$package/boot-retry.sh"; then
        "$package/boot-retry.sh" "$@" || :
    fi
}
quality=detail
frame_rate=25
if test -e "$runtime/frame-rate" || test -L "$runtime/frame-rate"; then
    test -f "$runtime/frame-rate" && test ! -L "$runtime/frame-rate" &&
        test "$(wc -c < "$runtime/frame-rate")" -le 3 || exit 1
    frame_rate=$(cat "$runtime/frame-rate")
    test "$frame_rate" = 20 || exit 1
fi
if test -f "$package/quality-version"; then
    quality=balanced
    if test -f "$runtime/quality"; then quality=$(cat "$runtime/quality"); fi
fi
select_quality() {
    case "$quality" in
        balanced) launcher="$package/streaming-launch-balanced"; inspector="$package/streaming-boot-state-balanced";;
        detail) launcher="$package/streaming-launch"; inspector="$package/streaming-boot-state";;
        *) return 1;;
    esac
    case "$frame_rate" in
        25) ;;
        20) launcher="$launcher-fps20"; inspector="$inspector-fps20";;
        *) return 1;;
    esac
}
if ! select_quality; then
    rm -f "$runtime/prepared"
    quality=detail; frame_rate=25; select_quality
fi

nas_registration_ready() {
    # Caller holds the boot-check lock. Only refresh the existing vendor IPC;
    # never enable NAS, replace credentials or restart either native service.
    nas_state=$("$inspector" inspect "$main") || return 1
    nas_active=$(printf '%s\n' "$nas_state" | awk -F '[,:{}]' '
        {for(i=1;i<=NF;i++) if($i=="\"nas_active\"") {n++; value=$(i+1)}}
        END {if(n!=1 || value !~ /^[01]$/) exit 1; print value}') || return 1
    test "$nas_active" != 1 || return 0
    config=/userdata/user_info/record.ini
    test -f "$config" && test ! -L "$config" || return 1
    test "$(wc -c < "$config")" -le 65536 || return 1
    enabled=$(awk '
        {sub(/\r$/, ""); gsub(/^[ \t]+|[ \t]+$/, "")}
        /^($|[;#])/ {next}
        /^\[/ {inside=($0=="[recordinfo]"); if(inside) sections++; next}
        inside && /^[ \t]*nas_enable[ \t]*=/ {
            n++; sub(/^[^=]*=/, ""); gsub(/^[ \t]+|[ \t]+$/, ""); value=$0
        }
        END {if(sections!=1 || n!=1 || value !~ /^[01]$/) exit 1; print value}' "$config") || return 1
    test "$enabled" != 0 || return 0
    identities=$(process_identity home_security && process_identity pushMuxer) || return 1
    test "$(pidof home_security)" = "$main" || return 1
    key=$(printf '%s' "$identities" | tr '\n:' '--')
    case "$key" in ''|*[!0-9-]*) return 1;; esac
    if mkdir "$runtime/nas-refresh-$key" 2>/dev/null; then
        # A pre-existing vendor notification is already pending. Do not clobber
        # it or follow a symlink. The per-process receipt bounds retries.
        test ! -L /tmp/pmreboot || return 1
        if test -e /tmp/pmreboot; then test -f /tmp/pmreboot || return 1
        else (umask 077; set -C; : > /tmp/pmreboot) || return 1
        fi
    fi
    return 1
}

capture_last_exit() (
    # Legacy capture has no audio-stream wrapper. Retain its bounded exit
    # evidence across a later watchdog reset, without authorizing any restart.
    # Receipt failure must never change the launch/fallback decision below.
    test -d "$state" && test ! -L "$state" || exit 1
    destination="$state/capture-launch-last"
    test ! -L "$destination" || exit 1
    test ! -e "$destination" || test -f "$destination" || exit 1
    boot=$(cat /proc/sys/kernel/random/boot_id) || exit 1
    case "$boot" in ''|*[!a-zA-Z0-9-]*) exit 1;; esac
    test "${#boot}" -le 64 || exit 1
    case "$1" in ''|*[!0-9]*) exit 1;; esac
    test "$1" -le 255 || exit 1
    case "$2" in rtsp|video) ;; *) exit 1;; esac
    started=0
    if test -e "$runtime/capture-main-started" || test -L "$runtime/capture-main-started"; then started=1; fi
    umask 077
    temporary=$(mktemp "$state/.capture-exit.XXXXXX") || exit 1
    trap 'rm -f "$temporary"' EXIT
    printf 'boot=%s\nmode=%s\nlauncher_return=%s\nmain_marker_present=%s\n' \
        "$boot" "$2" "$1" "$started" > "$temporary" || exit 1
    for kind in launch-failure pre-main-exit main-exit; do
        diagnostic="$runtime/capture-$kind"
        test -f "$diagnostic" && test ! -L "$diagnostic" || continue
        test "$(wc -c < "$diagnostic")" -le 256 || continue
        # Print nothing unless the complete numeric schema is valid. Native
        # output, settings and media never enter this internal-flash receipt.
        awk -F = -v kind="$kind" '
          BEGIN {
            if(kind=="launch-failure") {
              limit["launch_failure_stage"]=8; limit["launch_failure_elapsed_ms"]=3600000;
              limit["launch_failure_deadline"]=1; limit["launch_failure_signal"]=64;
              limit["launch_failure_errno_snapshot"]=4095; count=5
            } else {
              prefix=(kind=="main-exit" ? "main_exit_" : "pre_main_exit_"); count=3;
              limit[prefix "elapsed_ms"]=4294967295; limit[prefix "kind"]=2;
              limit[prefix "status"]=255
            }
          }
          NF!=2 || !($1 in limit) || $2!~/^[0-9]+$/ || length($2)>10 {bad=1; next}
          {if(seen[$1]++ || $2>limit[$1]) bad=1; value[$1]=$2}
          END {
            if(bad || NR!=count) exit 1;
            for(key in limit) if(!seen[key]) exit 1;
            if(kind=="launch-failure") {if(value["launch_failure_stage"]<1) exit 1}
            else if(value[prefix "kind"]<1 || (value[prefix "kind"]==2 &&
              (value[prefix "status"]<1 || value[prefix "status"]>64))) exit 1;
            for(key in limit) print key "=" value[key]
          }' "$diagnostic" >> "$temporary" || :
    done
    mv "$temporary" "$destination" || exit 1
    sync
)

case "$mode" in
prepare)
    # Only one prepare at boot. Missing/failed checks leave stock launch selected.
    test ! -e "$runtime"
    umask 077
    mkdir "$runtime"
    # A failed dependency/manifest check can exit through `set -e` before
    # publishing a status. Preserve specific errors, but never leave the host
    # waiting for confirmation of a profile that was not prepared.
    trap 'result=$?; trap - EXIT
        if test "$result" -ne 0 && test ! -e "$runtime/prepared" && test ! -s "$runtime/status"; then
            echo prepare-refused-stock-fallback > "$runtime/status"
        fi
        if test "$result" -ne 0; then
            boot_retry verdict "prepare $(cat "$runtime/status" 2>/dev/null || :)"
        fi
        exit "$result"' EXIT
    awk '$2 == "/data" && $3 == "jffs2" && $4 ~ /(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts
    test ! -L "$state"
    # The vendor can invoke its sensor/audio loader only after native launch.
    # Latch before consuming the timing request or creating current-boot
    # capture/recording markers. Later select still refuses a failed choice.
    if test -x "$package/tuning-profile.sh" && test ! -L "$package/tuning-profile.sh"; then
        "$package/tuning-profile.sh" choose >/dev/null || :
    fi
    # Not paired with Home, the vendor program runs outside its HomeKit mode.
    # Stock for this boot, decided before any request is consumed or pending
    # marker written, so the profile returns on the first boot after Home has paired.
    if test -x "$package/boot-retry.sh" && test ! -L "$package/boot-retry.sh" && "$package/boot-retry.sh" unpaired; then
        echo homekit-unpaired > "$runtime/status"
        exit 0
    fi
    # steady20-v1 selects these; ordinary boots leave them empty.
    audio_cursor=; rtsp_gop=; recorder_timing=; jpeg_source2=; buffers=
    capture=
    if test -e "$state/capture-next-boot" || test -L "$state/capture-next-boot"; then
        test -f "$state/capture-next-boot" && test ! -L "$state/capture-next-boot"
        capture=$(cat "$state/capture-next-boot")
        rm "$state/capture-next-boot"
        sync
        case "$capture" in rtsp|video) :;; *) echo capture-request-invalid > "$runtime/status"; exit 1;; esac
    elif test -f "$package/capture-policy-version"; then
        test "$(cat "$package/capture-policy-version")" = 1
        capture=$("$package/capture-policy.sh" select)
    fi
    if test -f "$package/audio-stream-gate.sh"; then
        "$package/audio-stream-gate.sh" prepare "$capture"
    fi
    # Let existing owners consume explicit requests before tuning can refuse.
    tuning=native
    if test -e "$package/tuning-profile.sh" || test -L "$package/tuning-profile.sh" ||
       test -e "$state/tuning-profile" || test -L "$state/tuning-profile" ||
       test -e /tmp/eufy-tuning || test -L /tmp/eufy-tuning; then
        test -x "$package/tuning-profile.sh" && test ! -L "$package/tuning-profile.sh" || exit 1
        if ! tuning=$("$package/tuning-profile.sh" select); then
            echo persistent-tuning-fallback > "$runtime/status"
            exit 1
        fi
        case "$tuning" in native|steady20-v1) ;; *) exit 1;; esac
    fi
    if test "$tuning" = steady20-v1; then
        # One coherent selection shared with the driver loader; all ordinary
        # per-component validation below still applies before any media launch.
        audio_cursor=record-v1; rtsp_gop=25-v1; recorder_timing=timed-v1
        jpeg_source2=fs2; buffers=rtsp2; frame_rate=20
        printf '%s\n' "$tuning" > "$runtime/tuning-profile"
    fi
    codec=h264
    if test -f "$package/video-codec-version"; then
        test "$(cat "$package/video-codec-version")" = 1
        test ! -L "$state/video-codec"
        if test -e "$state/video-codec"; then
            test -f "$state/video-codec"
            test "$(wc -c < "$state/video-codec")" -le 8
            codec=$(cat "$state/video-codec")
        fi
        case "$codec" in h264|h265) ;; *) exit 1;; esac
        if test "$codec" = h265 && test "$(cat "$runtime/audio-stream-mode" 2>/dev/null || :)" != plain48; then
            # Failed/plain-recording fallback must also return the shared codec
            # to H.264; never send HEVC to the vendor encrypted SD writer.
            echo plain-recording-unavailable > "$runtime/video-codec-fallback"
            codec=h264
        fi
        printf '%s\n' "$codec" > "$runtime/video-codec"
    fi
    test -f "$state/enabled" && test ! -e "$state/disabled" || exit 0
    if test -e "$state/boot-pending"; then
        echo previous-unconfirmed-boot > "$runtime/status"
        exit 0
    fi
    (cd "$package" && md5sum -c manifest.md5)
    if test -f "$package/quality-version"; then
        test ! -L "$state/quality"
        if test -e "$state/quality"; then quality=$(cat "$state/quality"); fi
        select_quality
        printf '%s\n' "$quality" > "$runtime/quality"
    fi
    if test -n "$rtsp_gop"; then
        test "$(cat "$runtime/audio-stream-mode")" = plain48
        test "$(cat "$runtime/video-codec")" = h265
        test -f "$runtime/recording-persistent" && test ! -L "$runtime/recording-persistent" || exit 1
        case "$capture" in rtsp|video) ;; *) exit 1;; esac
        printf '%s\n' "$rtsp_gop" > "$runtime/rtsp-gop"
    fi
    if test -n "$jpeg_source2"; then
        test "$(cat "$runtime/audio-stream-mode")" = plain48
        test -f "$package/jpeg-source2.so" && test ! -L "$package/jpeg-source2.so" || exit 1
        test -x "$package/camera-load" && test ! -L "$package/camera-load" || exit 1
        printf '%s\n' "$jpeg_source2" > "$runtime/jpeg-source2"
    fi
    if test "$frame_rate" = 20; then
        test "$(cat "$runtime/audio-stream-mode")" = plain48
        select_quality
        test -x "$launcher"
        test -x "$inspector"
        printf '%s\n' "$frame_rate" > "$runtime/frame-rate"
    fi
    test "$(md5sum "$stock_main" | awk '{print $1}')" = d7e9fbdc10e624ea6e7fa1466dd2f5b6
    if test -n "$capture"; then
        if test "$(cat "$package/capture-version" 2>/dev/null || :)" = 2 && test ! -e "$state/trial"; then
            printf '%s\n' "$capture" > "$runtime/capture-mode"
        else
            echo capture-request-refused > "$runtime/capture-status"
        fi
    fi
    test ! -e /tmp/eufy-rtsp-pcm-lc-v2.so
    cp "$package/rtsp_pcm_lc_v2.so" /tmp/eufy-rtsp-pcm-lc-v2.so
    mkdir /tmp/eufy-codec-bench-libs
    ln -s /system/lib/libfdk-aac.so.2.0.0 /tmp/eufy-codec-bench-libs/libfdk-aac.so.1
    if test ! -f "$runtime/audio-stream-mode"; then
        cat /proc/sys/kernel/random/boot_id > "$state/boot-pending.new"
        mv "$state/boot-pending.new" "$state/boot-pending"
    fi
    sync
    if test -n "$buffers"; then
        test "$(cat "$runtime/audio-stream-mode")" = plain48
        printf '%s\n' "$buffers" > "$runtime/encoder-buffers"
    fi
    if test -n "$recorder_timing"; then
        printf '%s\n' "$recorder_timing" > "$runtime/recorder-timing"
        "$package/audio-stream-gate.sh" timing
    fi
    if test -n "$audio_cursor"; then
        printf '%s\n' "$audio_cursor" > "$runtime/audio-cursor"
        "$package/audio-stream-gate.sh" cursor
    fi
    # Optional pan and tilt. It checks itself and turns itself off after failed starts.
    test ! -x /data/eufy-ptz/prepare.sh || /data/eufy-ptz/prepare.sh || :
    touch "$runtime/prepared"
    echo prepared > "$runtime/status"
    ;;
push)
    # Both the initial launch and vendor recovery pass through this entry.
    # Do not start a second server when it is already running.
    test -z "$(pidof pushMuxer || :)" || exit 0
    unset EUFY_AUDIO_CAPTURE_CLOCK EUFY_AUDIO_CAPTURE_CURSOR EUFY_MP4_TIMED EUFY_JPEG_SOURCE2 LD_PRELOAD EUFY_RTSP_STARTUP_AUTH EUFY_RTSP_LC EUFY_RTSP_PCM EUFY_RTSP_LC48 EUFY_AUDIO48 EUFY_RTSP_HEVC EUFY_VIDEO_CODEC EUFY_MOTION_CACHE EUFY_NS48 EUFY_VIDEO_EARLY_RELEASE
    if test -f "$runtime/prepared"; then
        if test -e /tmp/eufy-tuning || test -L /tmp/eufy-tuning ||
           test -e "$runtime/tuning-profile" || test -L "$runtime/tuning-profile"; then
            test -x "$package/tuning-profile.sh" && test ! -L "$package/tuning-profile.sh" || exit 1
            "$package/tuning-profile.sh" verify
        fi
        export EUFY_RTSP_STARTUP_AUTH=1
        # IPC reconnect can replace the native audio callback registration.
        # Recheck after startup; serialize against the initial boot check.
        (trap '' HUP; sleep 10; tries=0
         while test "$tries" -lt 24; do
             "$package/boot.sh" check && exit 0
             code=$?; test "$code" = 75 || exit "$code"
             tries=$((tries+1)); sleep 5
         done) </dev/null >> /tmp/eufy-rtsp-restart-check.log 2>&1 &
        if test -f "$runtime/audio-stream-mode"; then
            export EUFY_RTSP_LC48=pushMuxer
            rtsp_module=rtsp-lc48.so
            if test "$(cat "$runtime/video-codec" 2>/dev/null || :)" = h265; then
                export EUFY_RTSP_HEVC=h265
                rtsp_module=rtsp-hevc.so
            fi
            # Select the codec before exporting a preload: command substitutions
            # must not load the camera-specific constructor into busybox.
            export LD_PRELOAD="$package/rtsp-startup-auth.so:$package/$rtsp_module"
            exec "$stock_push"
        fi
        export EUFY_RTSP_PCM=pushMuxer
        export LD_LIBRARY_PATH=/tmp/eufy-codec-bench-libs:/system/lib:/lib
        export LD_PRELOAD="$package/rtsp-startup-auth.so:/tmp/eufy-rtsp-pcm-lc-v2.so"
    fi
    exec "$stock_push"
    ;;
main)
    if test -f "$runtime/prepared"; then
        if test -e /tmp/eufy-tuning || test -L /tmp/eufy-tuning ||
           test -e "$runtime/tuning-profile" || test -L "$runtime/tuning-profile"; then
            test -x "$package/tuning-profile.sh" && test ! -L "$package/tuning-profile.sh" || exit 1
            if ! "$package/tuning-profile.sh" verify; then
                boot_retry verdict main tuning-verify-refused
                exit 1
            fi
        fi
    fi
    if test -f "$runtime/audio-stream-mode" && test -f "$runtime/prepared"; then
        exec "$package/audio-stream-gate.sh" main "${launcher##*/}"
    fi
    unset EUFY_AUDIO_CAPTURE_CLOCK EUFY_AUDIO_CAPTURE_CURSOR EUFY_MP4_TIMED EUFY_JPEG_SOURCE2 LD_PRELOAD EUFY_RTSP_LC EUFY_RTSP_PCM EUFY_CAPTURE_TIME EUFY_AUDIO48 EUFY_RTSP_LC48 EUFY_MOTION_CACHE EUFY_NS48 EUFY_VIDEO_EARLY_RELEASE
    if test -e "$runtime/capture-main-started" || test -L "$runtime/capture-main-started"; then
        echo capture-already-started > "$runtime/status"
        exit 1
    fi
    if test -f "$runtime/prepared"; then
        if test -f "$runtime/capture-mode"; then
            capture=$(cat "$runtime/capture-mode")
            case "$capture" in rtsp|video) :;; *) echo capture-mode-invalid > "$runtime/status"; exit 1;; esac
            code=0
            "$launcher" launch-capture "$capture" || code=$?
            capture_last_exit "$code" "$capture" || :
            # The timing launcher supervises its child until exit. A marker,
            # signal death or unknown return status forbids a second launch.
            if test -e "$runtime/capture-main-started" || test -L "$runtime/capture-main-started"; then
                echo capture-process-ended > "$runtime/status"
                exit 1
            fi
            case "$code" in 1|3) :;; *) echo capture-start-uncertain > "$runtime/status"; exit 1;; esac
            rm "$runtime/capture-mode"
            rm -f "$runtime/capture-persistent"
            echo capture-refused-baseline-fallback > "$runtime/capture-status"
        fi
        code=0
        "$launcher" launch || code=$?
        test "$code" != 0 || exit 0
        case "$code" in 1|3) :;; *) echo launcher-exit-uncertain > "$runtime/status"; exit 1;; esac
        echo launcher-refused-stock-fallback > "$runtime/status"
        boot_retry verdict main launcher-refused-stock-fallback
        rm -f "$runtime/prepared"
    fi
    (boot_retry rearm) </dev/null >/dev/null 2>&1 &
    (boot_retry paired) </dev/null >/dev/null 2>&1 &
    # Updater policy survives streaming fallback. Never silently launch an
    # unguarded main process when the owner has disabled updates.
    if test -f /data/eufy-control/updater-disabled; then
        "$package/streaming-launch" launch-stock && exit 0
        echo updater-guard-refused > "$runtime/status"
        exit 1
    fi
    # Direct pairing is applied by the launcher, on stock streaming too. If the
    # launcher refuses before the vendor program runs, start it without.
    if test -e "$state/homekit-pairing" || test -L "$state/homekit-pairing"; then
        code=0
        "$package/streaming-launch" launch-stock || code=$?
        test "$code" != 0 || exit 0
        case "$code" in 1|3) ;; *) exit 1;; esac
    fi
    exec "$stock_main"
    ;;
check)
    test -f "$runtime/prepared" || exit 0
    checklock="$runtime/check-lock"
    if ! mkdir "$checklock" 2>/dev/null; then
        owner=$(cat "$checklock/pid" 2>/dev/null || :)
        case "$owner" in ''|*[!0-9]*) exit 75;; esac
        kill -0 "$owner" 2>/dev/null && exit 75
        rm "$checklock/pid"; rmdir "$checklock"; mkdir "$checklock" || exit 75
    fi
    echo "$$" > "$checklock/pid"
    trap 'code=$?
        case "$code" in 0|75|130) ;;
            *) boot_retry verdict "check $(cat "$runtime/status" 2>/dev/null || :)";;
        esac
        rm -f "$checklock/pid"; rmdir "$checklock"' EXIT
    trap 'exit 130' HUP INT TERM
    process_identity() {
        p=$(pidof "$1" || :)
        case "$p" in ''|*[!0-9]*) return 1;; esac
        ticks=$(awk '{print $22}' "/proc/$p/stat")
        case "$ticks" in ''|*[!0-9]*) return 1;; esac
        printf '%s:%s\n' "$p" "$ticks"
    }
    # The main and RTSP startup paths can both enqueue a check. Do not rerun
    # a completed check on the same processes while host readbacks are busy.
    # Start ticks prevent PID reuse from accepting an unrelated new process.
    if test "$(cat "$runtime/status" 2>/dev/null || :)" = confirmed &&
       test -f "$runtime/confirmed-processes"; then
        current=$(process_identity home_security && process_identity pushMuxer) || current=
        if test -n "$current" && test "$current" = "$(cat "$runtime/confirmed-processes")"; then exit 0; fi
    fi
    # Retry only initialized-state requests. Instruction writes already happened
    # atomically at exec-stop, not in active encoders/recorder threads.
    if test -f "$runtime/audio-stream-mode"; then
        attempt=0
        # Vendor startup waits on its cloud requests and took over five minutes
        # behind a dropping firewall. Seven minutes stays inside the recorder's
        # eight-minute admission limit; health checks below still have to pass.
        while test "$attempt" -lt 84; do
            main=$(pidof home_security || :)
            if test -n "$main" && "$inspector" configure "$main" && "$package/audio-stream-gate.sh" check "$main"; then
                if ! nas_registration_ready; then
                    attempt=$((attempt+1)); sleep 5; continue
                fi
                if test -f "$runtime/recording-persistent"; then
                    push=$(pidof pushMuxer || :)
                    case "$push" in ''|*[!0-9]*) exit 1;; esac
                    rtsp_module=rtsp-lc48.so
                    if test "$(cat "$runtime/video-codec" 2>/dev/null || :)" = h265; then rtsp_module=rtsp-hevc.so; fi
                    grep -q "$package/$rtsp_module" "/proc/$push/maps"
                    if test -f "$runtime/capture-persistent"; then
                        "$package/capture-policy.sh" confirm
                    fi
                    if test -e "$runtime/tuning-profile" || test -L "$runtime/tuning-profile"; then
                        "$package/tuning-profile.sh" confirm
                    fi
                    if test -e "$state/recording-boot-pending"; then
                        test ! -L "$state/recording-boot-pending"
                        test "$(cat "$state/recording-boot-pending")" = "$(cat /proc/sys/kernel/random/boot_id)"
                        rm "$state/recording-boot-pending"
                        sync
                    fi
                    echo confirmed > "$runtime/status"
                    boot_retry settled
                fi
                exit 0
            fi
            attempt=$((attempt+1)); sleep 5
        done
        echo audio48-trial-unconfirmed > "$runtime/status"
        exit 1
    fi
    attempt=0
    while test "$attempt" -lt 60; do
        main=$(pidof home_security || :)
        push=$(pidof pushMuxer || :)
        case "$main:$push" in *[!0-9:]*|:*|*:) sleep 5;;
          *) if "$inspector" configure "$main" &&
                "$package/audio-pcm-route" "$main" "$push" pcm; then
                 echo video-and-audio-configured > "$runtime/status"
                 break
             fi
             sleep 5;;
        esac
        attempt=$((attempt+1))
    done
    test "$attempt" -lt 60 || { echo initialization-unconfirmed > "$runtime/status"; exit 1; }
    # The first trial requires host-side playback verification before confirmation.
    # Later boots can self-confirm only after bounded local health checks.
    "$package/camera-load" 30 > "$runtime/load.json"
    test "$(pidof home_security)" = "$main"
    test "$(pidof pushMuxer)" = "$push"
    "$inspector" inspect "$main" > "$runtime/encoder.json"
    awk -v fps="$frame_rate" -F '"framesource_fps":\\[' 'NF==2 {split($2,a,"]"); split(a[1],b,","); ok=1; for(i=1;i<=3;i++) if(b[i]<fps-1 || b[i]>fps+1) ok=0} END {exit !ok}' "$runtime/load.json"
    grep -q '"audio_format":0' "$runtime/encoder.json"
    audio_inputs() {
        awk -F '[,:{}]' '{for(i=1;i<=NF;i++) {if($i=="\"pcm_inputs\"") n=$(i+1); if($i=="\"decode_errors\"" || $i=="\"encode_errors\"" || $i=="\"format_errors\"") {fields++; errors+=$(i+1)}}} END {if(fields!=3 || errors || n<=0) exit 1; print n}' /tmp/eufy-rtsp-pcm-status.json
    }
    before=$(audio_inputs)
    sleep 5
    after=$(audio_inputs)
    test "$after" -gt "$before"
    test "$(pidof home_security)" = "$main"
    test "$(pidof pushMuxer)" = "$push"
    if test -f "$runtime/capture-mode"; then
        capture=$(cat "$runtime/capture-mode")
        if ! "$launcher" inspect-capture "$main" "$capture" > "$runtime/capture.json"; then
            echo capture-health-unconfirmed > "$runtime/status"
            exit 1
        fi
    fi
    echo ready-for-playback-verification > "$runtime/status"
    # Pending remains during trial, guaranteeing stock fallback on next boot.
    if test ! -f "$state/trial"; then
        if test -f "$runtime/capture-persistent"; then
            "$package/capture-policy.sh" confirm
        fi
        rm -f "$state/boot-pending"
        sync
        if identities=$(process_identity home_security && process_identity pushMuxer); then
            printf '%s\n' "$identities" > "$runtime/confirmed-processes"
        fi
        echo confirmed > "$runtime/status"
        boot_retry settled
    fi
    ;;
status)
    test ! -f "$runtime/status" || cat "$runtime/status"
    ;;
*) exit 2;;
esac
