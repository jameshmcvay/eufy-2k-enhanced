# Roadmap

What runs today is described in the [README](../README.md) and
[Recording and audio](RECORDING.md).

## Next

- Talk: measure it beside RTSP and SD recording, and check chimes, echo and
  Home's Mute and Volume.
- Moving the timestamp overlay. Turning it on and off is done.
- A first installation on a camera already on stock 2.3.2.6.
- Using the 512 KiB the build keeps free in the firmware image, which is
  otherwise at its size limit.

## Later

- Shorter freezes in Home's live view. While HomeKit Secure Video records,
  Eufy's program ignores Home's request for a key frame, so a frozen picture
  waits up to 4 s. Letting the request through broke the recordings, so it
  needs another approach.
- Removing what is left of the vendor recorder while plain MP4 runs: its
  100-second retry and its pre-recording cache.
- Native HomeKit HEVC.
- A 25 fps profile with even pacing, alongside the 20 fps one.
- USB recovery for a camera that no longer boots.
