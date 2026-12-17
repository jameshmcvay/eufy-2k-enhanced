# Eufy 2K Enhanced

Custom firmware for the Eufy Indoor Cam 2K, and a command-line tool for Mac and
Windows that installs and runs it. Everything happens on the camera: there is no bridge
box and no server to keep running.

**Release `v1.4.1-installer`, 2 December 2026.** Built on Eufy's 2.3.2.6 firmware
and tested on one camera of each model below. This is not an official Eufy
product or an ONVIF-certified camera.

<!-- support:start -->
<!-- support:end -->

## What it does

On the camera:

- **HomeKit Secure Video, RTSP and SD recording at the same time.** HomeKit
  live view and recording stay native, and RTSP and the SD card get a video
  encoder of their own.
- **Live view in Home that opens at once and stays smooth.** A new viewer
  gets the picture straight away, the stream no longer stalls on each key
  frame, and Home can change the bitrate without the picture freezing.
- **Two-way Talk in the Home app.** Eufy never offered it in HomeKit. Hold
  Talk and your voice comes out of the camera's speaker in under a second.
- **Recordings you can get at.** Eufy encrypts what it writes to the SD card,
  so you cannot copy a clip off and play it. Switch to plain MP4 and the
  camera writes ordinary video files instead, all the time or only around
  motion (from about 5 s before it to 10 s after). `eufyctl footage` lists
  them by time and downloads them to your Mac over Wi-Fi, with the card
  still in the camera. The oldest clips make room as the card fills.
- **HEVC (H.265) or H.264**, hardware encoded, for RTSP and the SD card at an
  even 20 fps. HomeKit keeps H.264.
- **48 kHz audio**, captured once and shared by RTSP, the MP4 clips and
  HomeKit recordings.
- **2K where you want it.** RTSP and the SD card can run at 2304×1296, the
  sensor's full size, at up to 2 Mbps. Or HomeKit can, at about the same
  rate. The camera's video memory holds one 2K stream, so the other side
  runs 1080p.
- **Pan and tilt in the Home app** on the Pan & Tilt model: buttons for the four
  directions and for saved positions. Optional, tested on one camera; see
  [Pan and tilt](docs/PAN-TILT.md).
- **ONVIF discovery and motion events** for network recorders, driven by the
  camera's own motion detector.

From your Mac or PC:

- **One command for everything.** `eufyctl` installs the firmware and sets
  the RTSP login, motion detection, resolution, picture quality, codec,
  timestamp overlay, Talk, Eufy's updater and its cloud, over key-only SSH.
- **Updates over Wi-Fi** once installed, with no SYNC button and no Eufy
  login.
- **A start-up that looks after itself.** Every boot is health-checked. If
  Eufy's program crashes while starting, the camera tries again by itself;
  any other failure falls back to stock streaming. After a Wi-Fi outage or a
  run of crashes, the camera returns to its own profile once it has been up
  and stable for a while.

The 1296p profile has produced playable Home recordings on both models. That
is not proof that Apple stores every clip at that size. See
[compatibility and validation](docs/COMPATIBILITY.md) for what has been
tested, and [recording and audio](docs/RECORDING.md) for the MP4 details.

## Supported cameras

| Camera | Model | Install from | Image built on |
| --- | --- | --- | --- |
| Indoor Cam 2K, fixed | T8400P | stock 2.3.2.4 or 2.3.2.6 | 2.3.2.6 |
| Indoor Cam 2K Pan & Tilt | T8410P | stock 2.3.2.4 or 2.3.2.6 | 2.3.2.6 |

A first installation from stock 2.3.2.6 passed on the fixed camera after
`eufyctl uninstall` had put it back on stock. Other models and firmware
versions are not supported. The installer checks
the camera itself; a matching product name is not enough.

## Get started

**On Windows**, run `windows\setup.cmd` once and then
`.\eufyctl.cmd install --name camera`; see [Windows](docs/WINDOWS.md). One
camera has been installed from Windows so far.

**On a Mac** you need Apple Silicon, Python 3.12+, Node.js 20+, the Xcode
command-line tools, OpenSSH, Make, SquashFS tools and FFmpeg. The first
installation also needs the camera owner's Eufy account, the camera's SYNC
button, reliable power and a healthy microSD card.

```sh
python3 installer/eufy_installer.py doctor
./eufyctl install --name camera
```

The installer walks through seven numbered steps: it checks your Mac, signs
in, builds the firmware for your camera, checks the camera can update from
your Mac, asks for a yes or no before it flashes, and starts streaming. You
press the camera's SYNC button two or three times, each time it asks. Each
step shows one line of progress; Ctrl-T shows every detail, and the whole run
is kept in `install.log` in the session folder. At the end it offers the
recommended settings (2K for RTSP and SD, plain MP4, HEVC, the 20 fps profile,
Talk, ONVIF, and Eufy's cloud off once the camera is paired with Home), which
`./eufyctl setup camera --apply` also sets later.
`./eufyctl uninstall camera` puts Eufy's own firmware back. Keep the power
connected during an update. Modified firmware can leave a camera unusable, and
the fallback to stock streaming is not a full firmware recovery.

[Read the installation and recovery guide before flashing.](installer/README.md)
Add `--validate` for longer decoding checks and guided checks in Home.

## Commands

```sh
./eufyctl list
./eufyctl status camera
./eufyctl setup camera --apply                            # the recommended settings
./eufyctl rtsp camera --reveal --url-only
./eufyctl footage camera                                  # today's clips on the card
./eufyctl footage camera get --since 14:00 --until 15:00  # download them
./eufyctl recording camera plain --clips events --apply   # plain MP4, motion only
./eufyctl talk camera on --apply                          # Talk in the Home app
./eufyctl pairing camera direct --apply                   # add to Home without the Eufy app (untested)
./eufyctl mic camera 80 --apply                            # louder microphone, with the ptz package
./eufyctl osd camera off --apply                          # timestamp overlay
./eufyctl resolution camera 2k --apply                    # 2K for RTSP and SD
./eufyctl quality camera detail --apply                   # or 2K in HomeKit
./eufyctl codec camera
./eufyctl motion camera
./eufyctl onvif camera
./eufyctl ptz camera enable --apply                       # pan and tilt in Home
./eufyctl cloud camera disable --apply                    # stop Eufy's cloud lookups
./eufyctl update camera
./eufyctl reboot camera --apply
```

Replace `camera` with the name you gave yours. Most commands show what they
would change until you add `--apply`, and most settings take effect at the
next reboot. Each prints a short summary; `--json` gives the full detail.
After changing resolution or HomeKit quality, check live video and a new Home
recording. 2K for RTSP and SD needs HomeKit at 1080p (`quality camera
balanced`), and `eufyctl` refuses the pair that does not fit.

The `steady20` profile holds the tested 20 fps timing, buffer and audio
settings together:

```sh
./eufyctl profile camera
./eufyctl profile camera steady20 --apply
./eufyctl profile camera off --apply
```

It needs plain MP4, HEVC and saved RTSP timing, and keeps your resolution,
bitrate and codec. Neither command interrupts a live stream or reboots the
camera. If Eufy's program crashes in the first minutes of a profile boot, the
camera reboots into the profile again, at most twice in a row. Crashes come
in clusters, so after a third one the camera runs stock streaming and tries
the profile again once it has been up for about 26 minutes with a Wi-Fi link,
at most twice between confirmed boots. If a profile boot fails any other way,
the camera falls back to stock streaming and `profile camera retry --apply`
schedules another attempt. If reboots during
a Wi-Fi outage used up the automatic retries, the camera tries again by
itself once it has been up for 11 minutes with a Wi-Fi link, at most twice
between confirmed boots.

## Keeping Eufy's cloud out

Once installed, the camera ignores Eufy's firmware updates, so Eufy can't
replace this firmware. The recommended settings also turn the rest of Eufy's
cloud traffic off, but only once Home has paired the camera. To do it
yourself:

```sh
./eufyctl cloud camera disable --apply
./eufyctl reboot camera --apply
```

This points the Eufy server names built into Eufy's programs back at the
camera itself, so every request to them fails straight away. Apple Home,
RTSP, SD recording, ONVIF and the clock keep working; both test cameras run
this way. The Eufy app works through those servers, so expect it to lose the
camera. If you add the camera to Home through the Eufy app, do that before
turning the cloud off, because Eufy's program won't take the HomeKit code
until its cloud has approved the camera. `./eufyctl cloud camera enable
--apply` turns it back on.

It isn't a firewall: anything the camera reaches by IP address still gets
out. To keep a camera off the internet entirely, block it at your router as
well. The tested rule allows NTP, and DNS to 8.8.8.8 and 8.8.4.4, which
Eufy's program asks first. It rejects everything else rather than dropping
it, because dropped requests slow start-up.

## Current limits

- **An occasional crash just after start-up.** Now and then Eufy's program
  stops within a minute of starting, mostly in evening bursts. The camera
  now tries again by itself, as described above, but the cause has not been
  found; see the [roadmap](docs/ROADMAP.md).
- **Direct pairing is untested.** `eufyctl pairing camera direct` removes
  Eufy's check that lets Home pair only through the Eufy app. It runs on one
  camera and passes in emulation, but no camera has yet been removed from
  Home and paired again with it. It is off unless you turn it on.
- **Talk is new.** It has not been measured beside RTSP and SD recording,
  and chimes, echo and Home's Mute and Volume are untested.
- **Frame pacing is close, not perfect.** At 20 fps expect about one missing
  frame an hour, and on the fixed camera a rare skip of up to two seconds.
- **HomeKit recording needs the camera's motion detection on,** and Apple
  Home must allow recording for the current home or away mode.
- **Blocking the internet is your router's job.** `eufyctl cloud` stops
  Eufy's own lookups, but the camera can't yet cut itself off from the
  internet. See [Keeping Eufy's cloud out](#keeping-eufys-cloud-out).
- **No proven USB recovery.** The OTG route did not work on the tested
  units. Keep the private installation folder and its SSH key.
- **Pan and tilt in Home, and Windows, were tested with one camera only:** see
  [Pan and tilt](docs/PAN-TILT.md#what-has-been-checked) and
  [Windows](docs/WINDOWS.md#what-has-been-checked). Home has no joystick over
  the live picture for third-party cameras.
- **Off in the Home app stops only Home.** RTSP and SD recording carry on.
  The lens can park meanwhile: `./eufyctl ptz camera park on --apply`.
- Matter and other camera families are outside this release.

## Documentation

- [Installation, configuration and recovery](installer/README.md)
- [Windows](docs/WINDOWS.md)
- [Pan and tilt in Home](docs/PAN-TILT.md)
- [Compatibility and what has been tested](docs/COMPATIBILITY.md)
- [How the streaming paths work](docs/ARCHITECTURE.md)
- [SD recording and audio](docs/RECORDING.md)
- [ONVIF integration](docs/ONVIF.md)
- [Roadmap](docs/ROADMAP.md)
- [Security reporting and sensitive data](SECURITY.md)
- [Third-party components](docs/THIRD-PARTY.md)

## Licence

[GPL-3.0](LICENSE). It covers this repository's own code. The repository
holds source and build recipes only: no Eufy firmware, camera images, account
sessions, SSH keys or recordings. The build downloads Eufy's firmware and its
other inputs separately and checks them against pinned hashes.
