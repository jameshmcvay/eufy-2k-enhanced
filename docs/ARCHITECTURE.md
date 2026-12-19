# Streaming architecture

The modifications run on the camera. The host toolkit performs installation and
configuration; normal video does not pass through the Mac.

The diagram shows the optional plain-MP4/high-rate audio profile:

```mermaid
flowchart LR
    S[Sensor / ISP] --> E0[Video encoder 0: 1080p]
    S --> E1[Video encoder 1: HomeKit profile]
    E0 --> SD[Plain MP4 on SD]
    E0 --> R[RTSP: H.264 or HEVC]
    E1 --> H[H.264 Home live]
    E1 --> V[H.264 HSV]
    M[Microphone PCM: 48 kHz] --> A[AAC-LC: 48 kHz]
    A --> R
    A --> SD
    A --> V
    M --> N[Negotiated AAC-ELD: 16 or 24 kHz]
    N --> H
    D[Existing motion detector] --> V
    D --> O[Optional ONVIF events]
```

Two video encoder channels are used; this is not a claim about the silicon's
absolute maximum. Encoder 0 is shared by SD recording and RTSP. Stopping SD
recording would not free that encoder while RTSP is active. Encoder 1 serves
HomeKit live view and recording, so those uses still share encoder resources.
Both channels also share the sensor, ISP, memory and CPU budget.

Plain mode shares one 48 kHz AAC-LC encode between RTSP, MP4 and the HomeKit
recording path. Home live AAC-ELD rates are encoded on demand from the same
capture. An advertised or supported rate is not proof of client negotiation;
see [recording and audio validation](RECORDING.md). Native recording mode keeps
the earlier 16 kHz profile. Avoiding duplicate encodes does not eliminate the
vendor audio-input DSP or guarantee a fixed CPU load.

The RTSP timing option forwards capture timestamps into RTSP and plain MP4.
It improves timestamp spacing without filling missing frames or changing the
encoder target. Remaining gaps are visible in the encoder queue itself; steady
25 fps and rendered A/V synchronization are not yet established. HomeKit-inclusive
timing remains experimental; native HomeKit HEVC work is parked for this release.

### Preview picture in Home

Eufy's program takes a preview picture every 20 seconds, queues three and hands
Home the oldest, so the preview runs 40 to 60 seconds behind. With `steady20` the
`jpeg-source2.so` module hands out the newest one instead and lets the next be
taken within a second of each request, through Eufy's own timer. While Home keeps
asking, each picture is therefore about as old as the time since Home last asked.
The first one can be up to 20 seconds old.

## Startup and control

The image includes the reviewed vendor executable, guarded runtime patches,
streaming helpers and an independent key-only SSH service. The patch launcher
checks expected instructions before applying changes in RAM. The vendor
executable on flash is not replaced by an edited executable.

A startup marker provides stock-streaming fallback on a following boot if local
health confirmation fails. It is not an A/B firmware system or automatic recovery
from a failed flash. SSH recovery itself depends on a bootable image and working
network hardware.

Local configuration uses pinned SSH and checks camera identity. Cloud login and
Bluetooth are needed for initial installation; later SSH updates avoid both.
Optional ONVIF advertises the existing RTSP stream and publishes motion state.
It does not transcode video or run a separate detector.
