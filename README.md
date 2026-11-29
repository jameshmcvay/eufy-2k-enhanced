# Custom firmware and local control for Eufy Indoor Cam 2K

Custom firmware and a command-line toolkit for Eufy Indoor Cam 2K cameras.
Run **HomeKit Secure Video, continuous RTSP and SD recording together**, talk
through the camera's speaker from the Home app, and if you like, keep the
camera's recordings as plain MP4 on the card. ONVIF discovery and motion
events work with compatible recorders.

The toolkit handles firmware installation, local configuration, authenticated
stream access, updater controls and subsequent SSH updates. Camera-side internet
isolation is available for timed trials; permanent isolation remains under
validation.

The camera does the streaming. A Mac is needed for installation and management,
but does not need to stay running as a video bridge.

**Release `v1.3-talk`, 29 November 2026.** Built on Eufy's 2.3.2.6
firmware and tested on one camera of each model below. Nothing here is published. This is not an official Eufy product or an ONVIF-certified camera.

<!-- support:start -->
<!-- support:end -->

## Supported cameras

| Camera | Model | Install from | Image built on |
| --- | --- | --- | --- |
| Indoor Cam 2K, fixed | T8400P | stock 2.3.2.4 | 2.3.2.6 |
| Indoor Cam 2K Pan & Tilt | T8410P | stock 2.3.2.4 | 2.3.2.6 |

Other models and firmware versions are not supported. Initial installation
requires the camera owner's Eufy account, access to the SYNC button, reliable
power and a healthy microSD card. The installer verifies the selected target;
matching a product name is not enough.

## What it does

On the camera:

- **HomeKit, RTSP and SD recording at the same time.** HomeKit live view and
  HomeKit Secure Video stay native, while authenticated RTSP and local
  recording run beside them on an encoder of their own. There is no bridge
  box: the camera does the streaming.
- **Two-way Talk in the Home app.** Eufy's firmware never offered it in
  HomeKit. Here Home's voice plays through the camera's speaker at the 16 or
  24 kHz Home chooses, with under a second of delay. Switch it with
  `eufyctl talk`.
- **HEVC (H.265) or H.264** in hardware for RTSP and SD recording, at a
  steady 20 fps. HomeKit keeps H.264.
- **Optional plain MP4 on the microSD card**, unencrypted, in place of Eufy's
  own format and in Eufy's own folders and names: all the time in
  `video/continue/`, or only around motion in `Camera00/`, from about 5 s
  before the motion to 10 s after it. Old clips
  are deleted as the card fills, and Eufy's own files are never touched.
  `eufyctl footage` lists clips by time and downloads them. See
  [recording and audio](docs/RECORDING.md).
- **48 kHz audio**, captured once and shared as AAC-LC by RTSP, the MP4 clips
  and HomeKit recording.
- **Two HomeKit picture profiles:** 1080p balanced by default, or 2304×1296
  detail, both at about 2 Mbps. RTSP and SD stay 1080p at about 1 Mbps.
- **ONVIF discovery and motion events** for compatible recorders, driven by
  the camera's own motion detector rather than another video-analysis
  service.

From your Mac:

- **One CLI for everything:** installation, RTSP credentials, motion
  detection, quality, codec, the timestamp overlay (`eufyctl osd`), Talk and
  the Eufy updater, all over pinned, key-only SSH.
- **Updates without the SYNC button or a cloud login** once installed.
  Installation can keep its login session in the macOS Keychain.
- **A start-up that looks after itself.** Every boot is health-checked, a
  failed one falls back to stock streaming, and after a Wi-Fi outage the
  camera tries its own profile again.

1296p encoder operation and playable Home recordings have been observed on both
models. This is not proof that Apple negotiates or stores every HSV clip at that
resolution. See [compatibility and validation](docs/COMPATIBILITY.md).

## Get started

The supported host is **Apple Silicon macOS**, with Python 3.12+, Node.js 20+,
Xcode command-line tools, OpenSSH, Make, SquashFS tools and FFmpeg.

From a checkout:

```sh
python3 installer/eufy_installer.py doctor
./eufyctl install --name camera
```

The installer selects the model from your account, builds locally, prompts when
Bluetooth is listening, and asks for a readable yes/no confirmation before
flashing. Do not disconnect power during an update. Firmware modification can
leave a camera unusable; stock-streaming fallback is not full firmware recovery.

[Read the installation and recovery guide before flashing.](installer/README.md)
Normal installation uses automated health checks. Add `--validate` for extended
decoding and guided Home live/recording checks.

## Everyday commands

```sh
./eufyctl list
./eufyctl status camera
./eufyctl rtsp camera --reveal --url-only
./eufyctl onvif camera
./eufyctl motion camera
./eufyctl osd camera
./eufyctl talk camera
./eufyctl quality camera
./eufyctl codec camera
./eufyctl recording camera
./eufyctl recording camera plain --clips events --apply
./eufyctl footage camera
./eufyctl footage camera get --since 14:00 --until 15:00
./eufyctl update camera
```

To change HomeKit quality:

```sh
./eufyctl quality camera detail --apply
./eufyctl reboot camera --apply
```

Use `balanced` to return to 1080p. The setting takes effect after a normal reboot;
check live video/audio and a new Home recording afterward. RTSP/SD resolution
stays the same. Most configuration commands show a plan unless `--apply` is
provided. Commands print a short summary and offer `--json` for automation.
`footage` lists the clips on the card by time and downloads them; see
[recording and audio](docs/RECORDING.md#getting-clips-onto-the-mac).

Firmware with persistent profile support also provides:

```sh
./eufyctl profile camera
./eufyctl profile camera steady20 --apply
./eufyctl profile camera off --apply
```

`steady20` retains the tested 20 fps timing, buffer and audio-driver combination.
It requires plain MP4, HEVC and saved RTSP timing; it preserves the selected
resolution, bitrate and codec/audio settings. `off` disables this tuning for
future boots. Neither command interrupts live streams or reboots the camera.
After a failed profile boot, `profile camera retry --apply` explicitly schedules
another attempt; unrelated failed-startup markers are preserved. If reboots
during a Wi-Fi outage used up the automatic retries, the camera tries the
profile again by itself once it has stayed up for 11 minutes with a Wi-Fi link,
at most twice between confirmed boots.

## Current limits

- **No permanent internet isolation yet.** Camera-side timed trials and local
  clock tools exist, but persistent blocking remains gated on recovery tests.
- **Frame pacing is bounded, not perfect.** The released setting is 20 fps.
  Expect about one missing frame an hour, and on the fixed camera a rare
  stream skip of up to two seconds; see the release note.
- **HomeKit recording needs camera motion detection enabled.** Apple Home must
  also allow recording for the current home/away mode.
- **No proven USB recovery.** USB tooling is research; the OTG route did not work
  on the tested units. Keep the private installation directory and its SSH key.
- Native Home pan/tilt controls, Matter support and other camera families are
  outside this release.

## Documentation

- [Installation, configuration and recovery](installer/README.md)
- [Compatibility, evidence and remaining work](docs/COMPATIBILITY.md)
- [How the streaming paths work](docs/ARCHITECTURE.md)
- [SD recording and audio](docs/RECORDING.md)
- [ONVIF integration](docs/ONVIF.md)
- [Roadmap](docs/ROADMAP.md)
- [Security reporting and sensitive data](SECURITY.md)
- [Third-party components](docs/THIRD-PARTY.md)

This repository contains source and build recipes, not vendor firmware dumps,
personalized camera images, account sessions, SSH keys or recordings. Vendor
files and build dependencies are fetched separately and checked against pinned
hashes. The source licence is not yet chosen.
