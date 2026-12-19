# SD recording and audio

The camera records to its SD card in one of two formats: Eufy's own, which is
encrypted, or ordinary fragmented MP4 that plays anywhere. Eufy's format stays
the default after installation. Both of the project's cameras run plain MP4
with HEVC video and 48 kHz AAC audio.

## Select the format

```sh
./eufyctl recording camera
./eufyctl recording camera plain --apply
./eufyctl reboot camera --apply
```

Replace `camera` with your enrolled camera name. Selection applies at the next
boot. To return to native recording:

```sh
./eufyctl recording camera native --apply
./eufyctl reboot camera --apply
```

Switching to native recording changes more than the card format, because the
vendor recorder cannot take HEVC and the 48 kHz and `steady20` paths only run
beside the MP4 writer. With native recording the camera streams H.264 at
25 fps with 16 kHz audio, and recordings are in the vendor's encrypted
format. Select `codec camera h264` first; the toolkit refuses otherwise, and
it lists these changes when you select native.

The CLI reports saved selection separately from the running recorder. Older
firmware without the recording capability needs an update first. A failed
persistent startup falls back to normal streaming on the following boot;
inspect status before assuming recording has resumed.

## What plain mode does

- Writes ordinary fragmented MP4 with selectable H.264 or HEVC video and mono
  AAC-LC audio to the mounted SD card, in the folders the vendor recorder
  uses and with its naming: `YYYYMMDDHHMMSS.mp4`, the local time of the
  clip's first frame. See "Where clips go" below. Clock resynchronization can
  end a clip early; gapless playback across files is not guaranteed. Files
  are created exclusively, a name already taken moves on by a second, and
  within one run of the recorder a name never precedes the one before it.
  Images built before 24 November 2026 wrote `eufy-mp4/rolling-v1/segment-*.mp4`
  instead.
- Uses the RTSP/SD video encoder (1080p at a configured 25 fps and about 1 Mbps).
  Actual frame spacing can vary; steady 25 fps is not guaranteed.
- Captures microphone audio at 48 kHz and shares 128 kbps AAC-LC between RTSP,
  MP4 and the HomeKit recording path. Home live view supports negotiated
  16 or 24 kHz AAC-ELD at 64 kbps from the same capture, encoding each rate
  only while a live client needs it. Fixed-camera live video/sound has passed
  with Home selecting 16 kHz, and a new HSV clip played with sound during
  the verified 48 kHz recording trial. The combined plain-MP4 trial also
  passed owner Home live/HSV checks, two MP4 segment decodes and 90 seconds
  of RTSP decoding. Actual 24 kHz live-client playback and endurance of this
  negotiated-rate revision still need validation.
- Prevents native SD recording while the plain recorder runs. It does not
  rewrite or decrypt native recordings, or change motion settings. Optional
  retention deletes only its own eligible managed MP4 files.
- Drains queued media before toolkit-managed reboot or update. If shutdown
  cannot establish that the writer released the file, the operation stops.

HomeKit still requires motion detection and Apple's recording setting. Actual
48 kHz RTSP/MP4 decoding, rotation, saved-mode reboots and return to native mode
have passed fixed-camera tests. A 30-minute run produced 63 structurally valid
MP4 files; three sampled clips decoded in FFmpeg and macOS AVFoundation. The
run reported two clock resynchronizations; full-interval kernel-log coverage
was unavailable. Higher-rate Home live sound, new HSV clips and
physical audio/video synchronization still need owner confirmation. Returning
to native mode restores the normal 16 kHz audio profile.

## Microphone level

Eufy's HomeKit code stores a microphone volume, 100 until a HomeKit app has
changed it, and applies it at every start to Home, RTSP and SD recordings.
Apple's Home app does not show that volume. This reads and changes it:

```sh
./eufyctl mic CAMERA                  # running and stored level
./eufyctl mic CAMERA 80 --apply       # 0 to 100, from the next reboot
```

It changes one byte in the program's own HomeKit store and leaves the pairing
keys beside it alone; they never leave the camera. It refuses a store that does
not look as expected, and there is nothing to change while no volume is stored.
Each 2 is 1 dB, and noise rises with it. On one T8410P, 80 measured 16 dB louder
than 50 in a quiet room. A level of 100 that is still quiet has another cause.

## Where clips go

One mode at a time, saved with `--clips` and applied at the next reboot:

```sh
./eufyctl recording camera plain --clips continuous --apply
./eufyctl recording camera plain --clips events --apply
```

| Mode | Folder on the card | Clip length |
| --- | --- | --- |
| `continuous` (default) | `video/continue/` | about 30 seconds, cut at a key frame |
| `events` | `Camera00/` | one clip per motion event, split at 2 minutes |

An event clip starts at the key frame 5 to 7 seconds before the motion and
ends at the first key frame once no motion has been seen for 10 seconds.
Motion less than 10 seconds apart shares a clip. The trigger is the camera's
own motion detection, the property HomeKit and the ONVIF service read. If
that property cannot be read, or motion detection is switched off, the
recorder keeps everything rather than record nothing.

In events mode `./eufyctl recording CAMERA` shows the time of the last
motion frame the recorder saw and how many motion frames it has counted
since startup, or says when it cannot read motion. The time comes from
when the status was last written (every 2.6 seconds or so), so treat it as
accurate to a few seconds.

## Getting clips onto the Mac

The card is ext4, which macOS cannot read, so clips come over SSH:

```sh
./eufyctl footage CAMERA                                   # today's clips
./eufyctl footage CAMERA --folder events --since 14:00 --until 15:30
./eufyctl footage CAMERA get --since 14:00 --until 15:30   # download them
./eufyctl footage CAMERA get --name 20261125143000.mp4
```

Times are the camera's local time; `--since` and `--until` take `14:30`,
`2026-11-25` or `"2026-11-25 14:30"`, and a range is at most seven days.
Downloads go to `~/Downloads/eufy-footage/CAMERA/events|continuous/` unless
`--output` names another folder. Each copy is kept only when its size matches
the camera's file and `ffprobe` can read it; a clip already downloaded is
skipped, and the clip still being written is left for later. One `get`
downloads at most 200 clips. Nothing on the camera is changed. Lengths in the list come from the clip's name and the file's
last write, less the 7 s events-mode hold, so they are good to about a second.
A clip left open by a power cut is finished after the next boot, so its last
write says nothing about its length. The list shows `restart` for a clip cut
by the camera's latest restart. One cut by an earlier restart still shows the
time until its repair, which is too long; `get` reports the real length.

To have the lead-in, the writer runs 7 seconds behind capture in events
mode, holding that media in the recorder's queue. That leaves less of the
queue to ride out a stalled SD card: by slot count about 6 seconds of video
at 20 fps instead of about 10.

Names use the camera's own time-zone rule from `/etc/TZ`, including
daylight time when the rule gives it in the usual `M3.5.0,M10.5.0/3` form.
A rule the recorder cannot read gives names in UTC.

The vendor's own files in these folders (`.dat`, `.txt`, `.jpg`) are left
alone. The recorder adds hidden files of its own to a folder it writes to:
a lock, a retention marker when retention is on, a marker beside any clip
that is still open, and a working folder while it repairs a clip that a
power cut left unfinished. Whether the vendor program minds files it did not write in
these folders has not been tested on a camera.

## Codec and retention

HEVC uses the shared RTSP/plain-MP4 encoder; HomeKit stays H.264. Select plain
recording before selecting HEVC. Both settings apply after a normal reboot:

```sh
./eufyctl recording camera plain --retention oldest --apply
./eufyctl codec camera h265 --apply
./eufyctl reboot camera --apply
```

Use `codec camera h264 --apply` for H.264. If plain recording is unavailable at
startup, the shared encoder falls back to H.264 rather than feeding HEVC into
the native encrypted SD writer. Inspect saved and running status separately.

Retention is opt-in. `--retention oldest` deletes only this recorder's own
completed clips: files named `YYYYMMDDHHMMSS.mp4` in `video/continue/` and
`Camera00/`, and `segment-*.mp4` in the earlier `eufy-mp4/rolling-v1/` pool.
It never deletes the open clip, vendor recordings or earlier flat MP4 files.
When the 256 MiB free-space reserve cannot be kept it clears the earlier
pool first, then the folder of the mode that is not running, then the
oldest clips of the running mode. `--retention off` stops
writing when the reserve cannot be maintained; it does not delete old footage.
On the fixed camera, an isolated filesystem test passed real write failures
from a full filesystem, automatic recorder recovery and decoded HEVC/AAC
recordings after recovery. A separate low-space test verified oldest-file
retention while preserving active and unrelated files. These tests used
synthetic footage; removing and reinserting a card has not been tried on
either camera.

## Storage and recovery limits

`./eufyctl recording camera --json` includes queue diagnostics on firmware
with recorder IPC v8. Separate counters report capacity exhaustion, explicit
source discontinuities, rejected packets, queued packets discarded during
recovery, and worker-observed video/audio gaps or audio clock boundaries.
They saturate at 4,294,967,295, survive writer replacement, and reset when a
new recorder mapping is created (normally at startup). Packets can include
control markers; these counters are not a count of lost video frames or a
duration of missing footage. Startup keyframe drops are reported separately.

Normal status calls out reported interruptions even after the recorder has
recovered. Older firmware reports queue diagnostics as unavailable. Zero
counters do not certify continuous footage; source frame timing and recorded
coverage require separate checks.

Recorder IPC V14 uses a 2 MiB video queue with 256 packet slots and a 128 KiB
audio queue with 512 packet slots. Either the byte limit or the slot limit can
be reached while the SD writer is stalled. At an illustrative 350 bytes per
tagged AAC packet, an empty audio queue fits about 374 packets, or eight seconds
at 48 kHz. Actual capacity depends on packet sizes, queued control markers and
how much audio is already waiting when a stall begins.

The recorder waits for three seconds of audio clock observations before assigning
timestamps. Video accumulates in the meantime, so some video queue capacity is
already occupied during normal operation. These bounds describe the current
implementation; they do not guarantee loss-free recording during every SD stall.

A healthy mounted ext4 SD card is required to save footage. The recorder never
falls back to internal flash, formats the card, or adopts unrelated files for
deletion. Eufy's SD timeline is not a supported viewer for these MP4 files.

Streaming starts while the recorder waits for a writable card. Its startup
check still requires advancing audio and video, a responsive recorder and the
expected capture hooks. The CLI reports “Waiting for writable storage”; that
does not mean footage is being recorded. A missing card no longer expires the
recording startup deadline once the encoder profile is ready. These checks
pass in tests; starting without a card and inserting one later have not been
tried on a camera.

The storage recovery state machine closes the segment on storage loss,
discards media while storage is unavailable, and attempts to reopen validated
storage before resuming at a fresh keyframe. It does not buffer all missing
footage in RAM. Removing and reinserting a card while the camera runs has not
been tried on a camera. Status exposes storage waiting/recovery/discard
counters; waiting is not active recording. A persistent startup failure still
retains its boot guard and can select baseline streaming on the next boot.

Forward video timestamp gaps over one second now use the queue discontinuity
path: close the segment and await a fresh keyframe without stretching a stale
frame. Capture-to-worker regression tests pass. Three hardware stress runs kept
recording healthy, but did not reproduce that particular gap, so on-device
forward-gap recovery is not yet proven. Backwards timestamps, malformed media
and other fatal producer faults still require diagnosis rather than an automatic
restart loop.

Interrupted files may retain completed fragments, but abrupt power loss can lose
the unwritten tail. Orderly-stop tests do not establish safety during interrupted
firmware flashing.
