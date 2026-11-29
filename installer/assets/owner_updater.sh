#!/bin/sh
# Never stop an existing flasher. This gate is used only during system startup.
set -eu
if test -f /data/eufy-control/updater-disabled; then
    echo 'Vendor update executor disabled by owner policy.'
    # The vendor executor also restarts a crashed RTSP process. Retain that
    # service availability without retaining its firmware-writing worker.
    exec /system/streaming-v1/rtsp-watch.sh
fi
PATH=/system/streaming-v1:/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
exec /system/bin/upgrade
