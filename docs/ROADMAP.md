# Roadmap

What runs today is described in the [README](../README.md) and
[Recording and audio](RECORDING.md). [Compatibility](COMPATIBILITY.md) says
what has been tested and how.

## Known issue

- Eufy's program occasionally crashes within a minute of starting, mostly in
  bursts in the evening, at 1080p as well as 2K. Since v1.5 the camera
  restarts into its profile by itself, up to twice in a row. After a third
  crash it runs stock streaming for about 26 minutes and then tries again, so
  it recovers on its own after a burst. The cause has not been found.

## Next

- Faster recovery of a frozen live view while Home records. Since v1.6 a new
  live view opens at once. But while HomeKit Secure Video records, Eufy's
  program still ignores Home's request for a key frame, so a view that
  freezes can wait up to 4 s. Letting the request through broke the
  recordings twice; a shorter key-frame interval for HomeKit is the next
  thing to try.
- Why Home asks for several key frames in each live view, and why about 2
  percent of frames still land 50 ms off with Home timing on.
- Talk: measure it beside RTSP and SD recording, and check chimes, echo and
  Home's Mute and Volume.
- Moving the timestamp overlay. Turning it on and off is done.
- Using the 512 KiB the build keeps free in the firmware image, which is
  otherwise at its size limit.

## Still to test

- Pan and tilt in Home: scenes, automations, the limits and Eufy's privacy mode
  on a real camera.
- An installation from Windows with the PC's own Bluetooth adapter.
- Pairing with Home without the Eufy app (`eufyctl pairing CAMERA direct`,
  new in v1.5): removing a camera from Home and adding it again with the
  check removed. Removing a camera deletes its Home recordings, so it has
  not been done yet.
- Stopping an installation or update partway and resuming it, and a power cut
  during an update. This includes the v1.6 recovery commands (`update
  --supersede-failed` and `--from-fallback`, an interrupted `uninstall`, and
  the retry after a transfer that never delivered the image), which are
  tested but have not been needed on a camera.
- A first installation from stock 2.3.2.6 on the Pan & Tilt camera.
- Starting without an SD card, and changing the card while the camera runs.
- Several RTSP clients over long runs, and ONVIF with more recorder apps.
- Lip sync in plain MP4 clips.

## Later

- Letting the camera block the internet itself. Today `eufyctl cloud` stops
  Eufy's own lookups and a router rule does the rest. Timed trials of
  camera-side blocking work; making it permanent waits on clock and recovery
  tests.
- Removing what is left of the vendor recorder while plain MP4 runs: its
  100-second retry and its pre-recording cache.
- Native HomeKit HEVC.
- A 25 fps profile with even pacing, alongside the 20 fps one.
- USB recovery for a camera that no longer boots.
