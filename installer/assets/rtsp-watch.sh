#!/bin/sh
# Used only in place of the disabled vendor update worker. Never kill services,
# write firmware, reset a watchdog, change network settings or reboot a camera.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
while test -f /data/eufy-control/updater-disabled; do
    sleep 15
    if test -z "$(pidof pushMuxer || :)"; then
        /system/streaming-v1/boot.sh push >> /tmp/eufy-rtsp-restart.log 2>&1 &
        # Match the vendor restart notification: refresh credentials and NAS IPC.
        touch /tmp/pmreboot
        # Bound failed launch attempts to one per 30 seconds.
        sleep 15
    fi
done
# Enabling updates takes effect at the next boot, never halfway through one.
