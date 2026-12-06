# Roadmap

What runs today is described in the [README](../README.md) and
[Recording and audio](RECORDING.md). [Compatibility](COMPATIBILITY.md) says
what has been tested and how.

## Known issue

- Eufy's program occasionally crashes within a minute of starting, mostly in
  bursts in the evening, at 1080p as well as 2K. The camera then falls back to
  stock streaming until `./eufyctl profile CAMERA retry --apply`. The cause has
  not been found. An automatic retry, delayed so that the camera recovers on
  its own after a burst, is built and being tested.

## Next

- Pairing with Apple Home without the Eufy app or its cloud. Eufy's program
  will not take the HomeKit code until its cloud has marked the camera, so a
  camera kept off Eufy's servers cannot be added to Home. Setting that mark at
  start-up worked in a live test.
- Faster, steadier live view in Home. While HomeKit Secure Video records,
  Eufy's program ignores Home's request for a key frame, so live view can wait
  up to 4 s to start or to recover from a freeze. Letting the request through
  broke the recordings; a shorter key-frame interval for HomeKit is the next
  thing to try.
- Talk: measure it beside RTSP and SD recording, and check chimes, echo and
  Home's Mute and Volume.
- Moving the timestamp overlay. Turning it on and off is done.
- Using the 512 KiB the build keeps free in the firmware image, which is
  otherwise at its size limit.

## Still to test

- Stopping an installation or update partway and resuming it, and a power cut
  during an update.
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
