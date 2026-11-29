# Compatibility and validation

This is a development preview for T8400P (fixed) and T8410P (Pan/Tilt) cameras
on the reviewed vendor 2.3.2.4 base. No other model or version is supported.
A matching CPU family is not sufficient evidence of compatibility.

| Capability | Current evidence | Limit |
| --- | --- | --- |
| Initial installation | Owner-operated fixed-camera installation passed image, identity, sensor and partition readback checks | Revised streamlined installer flow still needs fresh hardware acceptance |
| SSH updates | Owner-operated updates passed on both models | Interrupted flash and cold-power recovery are not established |
| HomeKit and RTSP together | Both models have owner-confirmed live video/audio and playable Home recordings | Multiple-client and longer endurance coverage remains incomplete |
| 1296p detail profile | Runtime HomeKit encoder configuration and owner playback passed on both models; fixed-camera confirmation followed a normal reboot | Downloaded HSV clip dimensions and correct capability negotiation remain unverified |
| RTSP decoding | Fixed has a ten-minute two-client HEVC/48 kHz pass at 1080p20, with measured video intervals within 50±2 ms | Original intermittent client-startup failure and sustained continuity remain open; 25 fps gaps are not resolved |
| ONVIF | Discovery, authentication, event snapshots and persistence tested; one recorder integration confirmed | Not certified; broader recorder, overflow, reconnect and cold-boot testing remains |
| SD recording coexistence | Shares the RTSP video encoder; earlier card-removal checks retained streaming | Current-image SD-absent startup and extended storage testing remain |
| Optional plain MP4 / shared 48 kHz audio | Fixed-camera HEVC/H.264 selection, RTSP/MP4 decoding, rotation, persistent reboots and coordinated stop passed; earlier combined-profile Home live/HSV sound was owner-confirmed | Current-image Home live/HSV confirmation, physical A/V sync and Pan/Tilt acceptance remain |
| Plain MP4 retention and full-filesystem recovery | Fixed-camera isolated filesystem tests passed real ENOSPC recovery, resumed HEVC/AAC48 decoding and oldest-file retention with active/unrelated files preserved | Synthetic footage only; physical card removal/reinsertion and equivalent Pan/Tilt validation remain |
| Camera internet isolation | Bounded trials with automatic restoration are implemented | Permanent isolation is disabled pending clock and recovery validation |
| USB recovery | Research tools exist | The tested OTG route did not work; not a recovery guarantee |

The balanced profile targets 1920×1080 at 25 fps and 2 Mbps for HomeKit. The detail
profile targets 2304×1296 at 25 fps and approximately 2 Mbps. RTSP/SD targets
1920×1080 at 25 fps and 1 Mbps in both modes. These are configuration targets,
not promises about decoded frame cadence, visual quality or Apple's stored clips.

The optional `steady20` profile changes both video paths to 20 fps while retaining
those resolutions and bitrate targets, plain MP4/HEVC and shared 48 kHz audio.
Its 25-frame GOP is 1.25 seconds. Fixed normal reboot, startup-failure fallback
and explicit retry have passed. The newer storage-independent startup candidate
is built and tested offline; physical absent-card boot and reinsertion remain
unverified, and it has not replaced either camera's installed firmware.

## Remaining release work

- Validate the default installer UX, interruption/resume and delayed-network
  behavior on hardware, including actual Keychain permission/reuse/forgetting.
- Fixed-camera RTSP timing persistence, fallback and recovery have passed;
  occasional longer frame intervals remain. Validate Home live/HSV alignment,
  longer-run drift and equivalent Pan/Tilt behavior.
- Exercise quality switching, motion off/on, credential rotation, updater
  blocking and RTSP service restart across normal boots on both models.
- Test concurrent clients, storage absence, delayed Wi-Fi and cold-power recovery.
- Select a stable LAN time source and validate isolation startup, restoration,
  DHCP changes, discovery, clock behavior and hub-mediated Home remote access.

Full internet blocking and stable frame pacing must not be described as completed
features until those checks pass. No public firmware binary release is prepared.
