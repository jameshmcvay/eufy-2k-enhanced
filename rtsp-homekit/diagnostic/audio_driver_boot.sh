#!/bin/sh
# Generated exact-module hashes/patch bytes; original flash module stays intact.
# Consume the request durably BEFORE loading any experimental kernel code.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
stock=/system/lib/audio.ko
state=/data/eufy-streaming
package=/system/streaming-v1
runtime=/tmp/eufy-audio-driver
loaded=/sys/module/audio
request="$state/audio-driver-next-boot"
umask 077
if ! mkdir "$runtime"; then
    # Never load a second module because the loader was invoked twice.
    test ! -L "$runtime" && test -d "$loaded"
    exit $?
fi
stock_load() {
    test ! -e "$loaded" || return 1
    insmod "$stock" || { echo stock-load-failed > "$runtime/status"; return 1; }
    echo stock > "$runtime/status"
}
trial_load() {
    test -f "$runtime/request" && test ! -L "$runtime/request" || return 1
    test "$(wc -c < "$runtime/request")" -eq 9 || return 1
    test "$(cat "$runtime/request")" = empty-v1 || return 1
    test -f "$package/audio-driver-trial-version" && test ! -L "$package/audio-driver-trial-version" || return 1
    test "$(wc -c < "$package/audio-driver-trial-version")" -eq 2 || return 1
    test "$(cat "$package/audio-driver-trial-version")" = 1 || return 1
    test -f "$stock" && test ! -L "$stock" || return 1
    test "$(md5sum "$stock")" = "@STOCK_MD5@  $stock" || return 1
    test ! -e "$loaded" || return 1
    cp "$stock" "$runtime/audio.ko" || return 1
    printf '@PATCH0@' | dd of="$runtime/audio.ko" bs=1 seek=@OFFSET0@ conv=notrunc 2>/dev/null || return 1
    printf '@PATCH1@' | dd of="$runtime/audio.ko" bs=1 seek=@OFFSET1@ conv=notrunc 2>/dev/null || return 1
    test "$(md5sum "$runtime/audio.ko")" = "@CANDIDATE_MD5@  $runtime/audio.ko" || return 1
    echo loading-trial > "$runtime/status" || return 1
    insmod "$runtime/audio.ko" || return 1
    echo empty-v1 > "$runtime/status" || return 1
}
profile=stock
if test -x "$package/tuning-profile.sh" && test ! -L "$package/tuning-profile.sh"; then
    profile=$("$package/tuning-profile.sh" driver) || profile=stock
fi
if test "$profile" = empty-v1; then
    printf 'empty-v1\n' > "$runtime/request"
    if trial_load; then
        rm -f "$runtime/audio.ko"
        exit 0
    fi
    echo profile-driver-rejected > "$runtime/trial-error"
    test ! -e "$loaded" || exit 1
    stock_load
    exit $?
fi
if test ! -L "$state" && test -d "$state" &&
   { test -e "$request" || test -L "$request"; }; then
    # Moving a link moves the link itself; the later checks never follow it.
    if mv "$request" "$runtime/request"; then
        sync || { stock_load; exit $?; }
        # Every operation returns explicitly on failure: this conditional call
        # suppresses implicit errexit inside the function on common shells.
        if trial_load; then
            rm -f "$runtime/audio.ko"
            exit 0
        fi
        echo trial-rejected > "$runtime/status"
        echo trial-rejected > "$runtime/trial-error"
        # A failed module init normally removes its sysfs entry. If it did
        # not, do not attempt a second load or unload a possibly active module.
        test ! -e "$loaded" || exit 1
    fi
fi
stock_load
