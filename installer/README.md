# Installation and local camera controls

For **T8400P** (fixed) and **T8410P** (Pan/Tilt) cameras on stock firmware
**2.3.2.4** or **2.3.2.6**; the image it installs is built on 2.3.2.6. Read the [current limits](../docs/COMPATIBILITY.md)
before installing. Use the toolkit on cameras you own.

## Camera time

Check the camera's clock against your computer with `./eufyctl clock camera`.
Use `--json` for the detailed measurements. A large offset can cause ONVIF
authentication failures and incorrect event timestamps even when RTSP plays.
Clients can retrieve ONVIF device time to compensate for authentication, but
this does not correct the camera's timestamps.

`./eufyctl clock camera set --apply` sets the camera's time once from your
computer and measures it again. The timezone is left alone. Updates and `setup`
read the clock after each restart and stop if it stays more than 5 s out,
because the checks that follow depend on it.

Cameras without internet access need a reachable LAN time source, such as an
always-on NAS with NTP enabled. Test it without changing camera time:

```sh
./eufyctl clock camera probe --server 192.168.1.10
```

Replace the example address with your time server's private IPv4 address.
`clock camera configure --server IP --apply` saves a validated source for the
next normal boot. The current clock service only runs during camera-side
local-only isolation; blocking the camera at a router alone does not activate
it. Persistent isolation is still gated, so this is not yet a complete
unattended offline setup. A laptop is suitable for a temporary test, but cannot
keep cameras synchronized while it is away or asleep.

## Before starting

On Windows, `windows\setup.cmd` installs all of this; see
[Windows](../docs/WINDOWS.md). On a Mac, Apple Silicon or Intel, use macOS with Python 3.12+, Node.js 20+, Xcode command-line tools,
Make, OpenSSH, SquashFS tools and FFmpeg. The prerequisite check reports missing
tools without installing system packages:

```sh
python3 installer/eufy_installer.py doctor
```

The Mac and camera need to be on a reachable local network. Have the camera
owner's Eufy login, its HomeKit pairing code, reliable power and a microSD card
that the Eufy app reports as healthy. The first installation cannot independently
read the camera's flash layout or measure SD health before root access exists.

The wizard downloads checksum-pinned dependencies and vendor inputs, builds
locally, and installs pinned npm dependencies with lifecycle scripts disabled.
The first build can take several minutes. No firmware binaries are distributed
with this source repository.

## Install

```sh
./eufyctl install --name camera
```

1. Sign in and select the camera. Its model is detected automatically. Login
   supports verification codes and CAPTCHA; passwords are hidden by default.
2. Let the toolkit prepare and verify the build. It chooses local network
   addresses from available account/routing information.
3. Press SYNC for about two seconds **when prompted**. Holding it much longer
   can reset pairing. The toolkit first probes the updater without serving
   firmware, then restores the original server address.
4. Review the selected camera and confirm installation with yes/no. Keep power
   and the SD card connected until verification completes.
5. If prompted, pair with Apple Home. The toolkit configures authenticated RTSP
   and basic motion locally, checks streaming, and verifies an ordinary reboot.

Default installation uses short automated checks. For a longer decode and
explicit Home live/recording confirmation, use `--validate`. Set Home to
**Stream & Allow Recording** for the appropriate home/away mode to get clips.
The toolkit does not change those Apple Home permissions.

Use `--preflight-only` to stop after building and the no-firmware probe. This
still temporarily redirects and restores the updater; it is not a camera-free
operation. `--model T8400P` or `--model T8410P` optionally filters selection.
Use `--camera-ip` or `--host-ip` only to override incorrect address detection.

## Resume, rather than restart

```sh
./eufyctl install --resume
```

This selects an unfinished tracked installation or presents a camera choice.
It retains its name and opt-in login/validation preferences. Add
`--preflight-only` again if you want to stop before flash confirmation. An
uncertain recorded flash is verified, **never automatically sent again**.
Original-server restoration is handled before another updater attempt.

If the firmware transfer broke before the image reached the camera, resuming
shows that from the transfer log, sets the attempt aside and starts the
install again. An attempt made before v1.6 has no such log, and checking it
needs SSH, which only the installed firmware has. If that camera still runs
Eufy's stock firmware and works in the Eufy app, close the old attempt
yourself, then resume:

```sh
python3 installer/eufy_installer.py set-aside-attempt --state PATH --execute --camera-is-stock
./eufyctl install --state PATH
```

It sends the camera nothing and keeps every record. It needs the camera to
answer on the network at its saved address with its own Wi-Fi hardware
address (so your computer must be on the same network segment), to refuse the
installer's SSH port three times running (our firmware opens that port unless
its SSH has been switched off), its server address to have been restored, and 15 minutes to have passed since the attempt. It then asks you to
confirm, because the rest is your word: these checks cannot tell a stock camera
from one that took the image and has its SSH switched off, and that one would
be installed a second time. If it says the server address still
needs restoring, it prints the `restore-domain` command to run first. Run
these from the folder that holds `eufyctl`, or use the full command the
installer prints.

If your Python's `arp` lookup finds no entry for the camera, the installer
tries the same lookup through Apple's `/usr/bin/python3`, which sees it on
some Macs where Homebrew's Python does not. If it says the address it sees is
not the one your Eufy account records, and the Eufy app's About Device page
shows the camera at that IP address, add `--camera-mac` with the MAC address
shown on that page. It must still match what your computer sees there.

The printed `--state PATH` command remains available for older sessions and
explicit recovery. `install-status --state PATH` inspects saved checkpoints
without contacting the camera. A failed local enrollment after confirmed
streaming can resume without another flash or reboot.

Keep the private installation directory: it contains your SSH key, pinned host
identity and recovery snapshots. Do not upload it to an issue or shared drive.
The snapshots are taken **after** bootstrap, not before the first flash.

## Optional saved login

```sh
./eufyctl install --name camera --remember
./eufyctl auth status
./eufyctl auth forget
```

`--remember` stores the cloud session in macOS Keychain. It never saves the
password and has no plaintext-token fallback. Expired or rejected sessions need
another login. Forgetting removes the local Keychain entry; it does not revoke
a token at Eufy or change SSH/RTSP credentials. Normal local camera controls
need no cloud login. Use `--account NAME` for separate login profiles.

## View settings and connection details

```sh
./eufyctl list
./eufyctl status camera
./eufyctl rtsp camera
./eufyctl rtsp camera --reveal --url-only
./eufyctl motion camera
./eufyctl quality camera
./eufyctl profile camera
./eufyctl recording camera
./eufyctl updater camera
./eufyctl cloud camera
./eufyctl network camera
```

Credentials are hidden unless `--reveal` is used. The full RTSP URL contains its
password; do not paste it into public reports. These status views support
`--json`. They distinguish saved settings from running state; profile settings
are not a measurement of real frame timing.

`status` brings together the boot-selected RTSP/MP4 codec, HomeKit profile,
SD recorder and card state, retention policy and reported microphone rate when
available. Saved selections appear separately, so a pending reboot or recording
fallback is visible. Use `check` to test actual RTSP decoding and frame timing.

`recording` reports the SD mount, saved selection and running recorder separately.
New builds support `recording camera plain --apply` and
`recording camera native --apply`, followed by `reboot camera`. Native remains
the default and existing files are retained. Plain mode also selects shared
48 kHz recording audio. See [recording and audio](../docs/RECORDING.md) for
validation status and storage requirements. Builds with retention support also
accept `recording camera plain --retention oldest --apply`; reboot to apply it.
This deletes only the recorder's own oldest completed clips when space is
low; Eufy recordings and earlier flat MP4 files are preserved. Add
`--clips continuous` or `--clips events` to record all the time or only
around motion. `--retention off` restores stop-on-low-space behavior.
Omitting the option preserves the saved policy (off by default). This feature
has host tests; camera full-card and removal/reinsertion validation is pending.

## Change settings

Commands show a plan without `--apply`. Saved RTSP, motion, quality and updater
settings take effect after a normal reboot. Inspect the plan before applying.

```sh
./eufyctl quality camera detail --apply     # HomeKit 2304×1296
./eufyctl quality camera balanced --apply   # HomeKit 1920×1080
./eufyctl motion camera enable --apply
./eufyctl updater camera disable --apply
./eufyctl cloud camera disable --apply
./eufyctl reboot camera --apply
```

The two quality commands above are alternatives. RTSP/SD stays 1080p at about
1 Mbps in both.

Disabling the updater only stops Eufy's firmware updates, and installation
already does that. `cloud camera disable` stops the rest of Eufy's cloud
traffic. It answers the Eufy server names built into Eufy's programs with the
camera's own address, so each request fails at once. Apple Home, RTSP, SD
recording, ONVIF and time keep working, but the Eufy app loses the camera.
Pair the camera with Home through the Eufy app before you disable the cloud.
Anything the camera reaches by address is not covered, so block the camera at
your router too if it must stay off the internet (see the
[README](../README.md#keeping-eufys-cloud-out)).

RTSP also has `enable`, `disable`, `rotate` and `recover` actions. New passwords
can be read with `--password-stdin`; they are never accepted as command-line
arguments. Changing credentials requires updating your recorder's saved login.
Motion provides `recover` for interrupted settings changes. Recovery commands
are explicit; no command silently clears a foreign or uncertain transaction.

## ONVIF and checks

See [ONVIF integration](../docs/ONVIF.md) for optional installation, authentication,
subscriptions and event semantics. The service shares the RTSP credentials.

```sh
./eufyctl onvif camera
./eufyctl check camera --seconds 600
```

`check` decodes video/audio without saving footage, reports every 30 seconds
and ends with a short summary; `--json` prints the full measurement.
Its final result separates successful decoding from steady frame timing, using
the camera’s selected 20 or 25 fps target. A frame-rate change during the check
invalidates the result.
It does not observe Home live view or verify HSV clips. Status/URL retrieval
remains available during a long check.

`quality` and `status` distinguish a temporary frame-rate selection from the
saved profile for the next boot. They report profile targets; use `check` for
measured RTSP delivery. A one-boot 20 fps trial does not make 20 fps persistent.

On firmware with persistent profile support, `profile` shows the saved choice,
this boot's selection and any retained startup failure. For a camera already
configured with plain MP4, HEVC and verified saved RTSP timing:

```sh
./eufyctl profile camera
./eufyctl profile camera steady20 --apply
./eufyctl reboot camera --apply
```

`steady20` selects a coherent 20 fps configuration for both video paths,
retaining the selected HomeKit resolution, RTSP/SD 1080p at about 1 Mbps and
48 kHz recording audio. The bundle requests GOP25, nominally 1.25 seconds
at 20 fps, but the latest Fixed capture has mostly 40-frame (two-second)
keyframe intervals. The runtime override remains under investigation.
It does not silently enable unencrypted recording or change an incompatible
codec setting. Without the prerequisites, the command explains what is missing.
Saving leaves current streams running until the requested normal reboot.

Use `profile camera off --apply`, then reboot, to disable this tuning bundle;
that does not reset the separate codec, recording or quality choices. A
start-up in which Eufy's program crashes is retried automatically, at most
twice in a row, then again from the fallback after about 26 stable minutes,
at most twice between confirmed boots. After a
failed startup, `profile camera retry --apply` explicitly authorizes another
attempt when status reports that retry is available. It preserves unrelated
failure markers. Normal boot, automatic fallback and explicit retry have passed
on a Fixed development image; final storage and Pan/Tilt qualification remain.
Retry also recognizes the legacy H.264/native-SD/16 kHz timing failure when
its two retained markers identify the same previous boot. It archives those
markers and preserves the saved codec, recording, timing and profile choices.
Any other fallback left by an earlier boot, whatever the saved recording,
codec and profile, is cleared the same way: retry copies every start-up
marker into `recovery-startup-<boot>` on the camera, removes them, and the
next reboot tries the saved settings again. Retry refuses while the current
boot owns a marker, during a trial or with a diagnostic request pending. An interrupted
marker cleanup can resume from its archive; retry never reboots the camera.
This legacy recovery extension has offline interruption and refusal coverage;
its camera acceptance is still pending.
The name describes the selected profile, not a guarantee of perfect frame timing.

## Subsequent firmware updates

```sh
./eufyctl update camera --prepare-only
./eufyctl update camera
./eufyctl update-status camera
```

Completed installations block vendor automatic updates by default. The installer
applies this during its existing streaming reboot and checks both the runtime
block and absence of the vendor update executor before reporting success.
This protection is not active during the initial stock bootstrap. You can
explicitly change the policy later with `eufyctl updater`. Existing enrolled
cameras keep their policy when running a toolkit update.

Updates use the enrolled camera's pinned SSH access, without SYNC or cloud login.
The first command builds and verifies local files without staging or pausing
recording. The second asks for a yes/no confirmation, finishes the current clip,
then backs up, stages and updates. If interrupted before dispatch, it reports
that SD recording may be paused: resume the update or reboot the camera to
restore recording. Running it again resumes its
saved attempt; an uncertain attempt is never automatically replayed. If the
verified image's sources have not changed, it does not flash the same image again.
Keep reliable power and a healthy SD card connected through verification.
`update-status` reads the saved journal without contacting the camera. When
verification was interrupted, it shows the last recorded check if available;
this is not a live health result. Resuming repeats verification, including full
firmware readback, without resending the update.

If an update installs but the camera will not start on it, the camera falls
back to Eufy's own streaming and the update can never verify. Look at the
camera first (`./eufyctl status camera`, `./eufyctl profile camera status`).
Then `./eufyctl update camera --supersede-failed BOOT` closes that update and
keeps its record, `./eufyctl profile camera retry --apply` clears the refused
start, and `./eufyctl update camera --from-fallback BOOT` sends a corrected
image. `BOOT` is the first 8 characters of the boot id the commands print, so
each one acts only on the boot you inspected. Neither has been needed on a
camera since it was built; both are covered by tests.

After successful verification, `update` removes obsolete, verified SD installer
payloads while keeping the five newest verified payload sets. Recordings and
local firmware/recovery copies are retained. An interrupted cleanup never causes
the firmware to be resent or changes the successful update result.

```sh
./eufyctl cleanup camera --dry-run
./eufyctl cleanup camera
```

Cleanup requires matching camera/image verification records, intact local recovery
copies, the same confirmed camera boot, idle OTA state and the mounted card. It
refuses extra files, changed payloads and symlinks. Unknown or incomplete update
folders are retained. Repeating `cleanup` reconciles an interrupted deletion;
`--state-root DIR` includes completed sessions stored under another private parent
directory. Each invocation handles up to 40 old folders. `--json` provides a
structured result; reclaimed-byte totals include only acknowledged deletions.

## Recovery boundaries

The normal updater writes appfs plus the matching vendor kernel; it excludes
rootfs, bootloader and pairing partitions. Runtime streaming patches are guarded
against the expected vendor instructions. The original executable remains on
flash, and independent SSH starts separately from the streaming profile.

An interrupted or failed streaming startup leaves a marker that selects stock
streaming on the following boot. This **does not** recover an interrupted flash,
a broken boot image or damaged storage. No automatic full-flash restoration or
working USB recovery is promised. Do not power-cycle a camera while firmware may
still be transferring or flashing.

If an operation stops, keep its private state and resume that operation. Do not
start a new installation to get around an identity, host-key or uncertain-update
error. Share the concise error and model/version when requesting help, never the
private session, passwords or keys.

For a booted camera with working installer SSH, the original installation state
can explicitly select and verify stock streaming:

```sh
python3 installer/eufy_installer.py rollback --state PATH --execute
```

Use the original private installation directory for `PATH`. This reboots the
camera and retains SSH; it is not a factory-firmware reflash. Do not use it while
an update may still be in progress.

Even frame timing for Home video is a separate, saved setting. `setup` turns
it on for a new installation. On a camera that was set up before v1.6, run
`./eufyctl timing camera video --apply`, restart it with `./eufyctl reboot
camera --apply`, then `./eufyctl timing camera persist --apply` and restart
once more. Updating the firmware does not switch it on by itself.

Permanent internet isolation is gated.
The Fixed persistent streaming profile has passed normal reboot, startup-failure
fallback and explicit retry. Final storage, playback and Pan/Tilt checks remain.
Experimental trials need recovery and playback testing;
see [compatibility and remaining work](../docs/COMPATIBILITY.md).


HEVC is opt-in for the shared RTSP/plain-MP4 video encoder. It is hardware-tested
on the fixed T8400P with 1080p video and 48 kHz AAC audio at both 25 fps and
the newer 20 fps setting, including normal reboots. The 20 fps configuration
has a ten-minute two-client decode/cadence pass; intermittent client startup,
longer-run continuity and final profile switching remain release requirements.
HomeKit stays H.264 on its separate encoder; HEVC on the
Pan/Tilt and RTSP UDP have not been validated.

With a healthy SD card and firmware containing selectable codec support:

```sh
./eufyctl recording fixed plain --apply
./eufyctl codec fixed h265 --apply
./eufyctl reboot fixed --apply
./eufyctl codec fixed
```

Use your enrolled camera name in place of `fixed`. To return to H.264, run
`./eufyctl codec fixed h264 --apply`, then reboot. HEVC requires plain MP4 mode;
select H.264 before changing back to native Eufy recording. Older firmware
refuses codec changes rather than saving an ineffective setting. The commands
preserve existing RTSP credentials and do not change the running codec until
reboot.
