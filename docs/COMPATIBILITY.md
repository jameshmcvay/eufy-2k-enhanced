# Compatibility and validation

Tested on one T8400P (fixed) and one T8410P (Pan/Tilt). Images are built on
Eufy's 2.3.2.6 firmware. The installer accepts a camera on stock 2.3.2.4 or
2.3.2.6. A first installation from stock 2.3.2.6 passed on the fixed camera on
1 December 2026, after `eufyctl uninstall` had returned it to stock. No other
model or version is supported. A matching CPU family is not sufficient
evidence of compatibility.

| Capability | Current evidence | Limit |
| --- | --- | --- |
| Initial installation | Two owner-run installations on the fixed camera from stock 2.3.2.6 (after `eufyctl uninstall`), the second with the guided installer, passed image, identity, sensor and partition readback checks | Pan/Tilt has not been installed from stock 2.3.2.6; stopping and resuming an installation is untested on hardware |
| Start-up | Every boot is health-checked; a failed start falls back to stock streaming | Eufy's program occasionally crashes within a minute of starting, mostly in evening bursts; the cause is unknown and the camera stays on stock streaming until `profile CAMERA retry --apply` |
| SSH updates | Owner-operated updates passed on both models | Interrupted flash and cold-power recovery are not established |
| HomeKit and RTSP together | Both models have owner-confirmed live video/audio and playable Home recordings | Multiple-client and longer endurance coverage remains incomplete |
| 1296p detail profile | Runtime HomeKit encoder configuration and owner playback passed on both models; fixed-camera confirmation followed a normal reboot | Downloaded HSV clip dimensions and correct capability negotiation remain unverified |
| RTSP decoding | Fixed has a ten-minute two-client HEVC/48 kHz pass at 1080p20, with measured video intervals within 50±2 ms | Original intermittent client-startup failure and sustained continuity remain open; 25 fps gaps are not resolved |
| ONVIF | Discovery, authentication, event snapshots and persistence tested; one recorder integration confirmed | Not certified; broader recorder, overflow, reconnect and cold-boot testing remains |
| SD recording coexistence | Shares the RTSP video encoder; earlier card-removal checks retained streaming | Current-image SD-absent startup and extended storage testing remain |
| Optional plain MP4 / shared 48 kHz audio | Both models run HEVC, plain MP4 and 48 kHz audio every day; in one watch (34 hours on the fixed camera, 25 on Pan/Tilt) they saved 776 motion clips, none empty. Clips download with `eufyctl footage` and play as ordinary MP4 | Lip sync has not been measured |
| HomeKit Talk | Both models played Home's voice through the speaker at 24 kHz, and one also at 16 kHz, with no decoder errors; the delay was judged at under a second | Not measured beside RTSP and SD recording; chimes, echo and Home's Mute and Volume are untested |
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
and explicit retry have passed. The fixed camera kept streaming when its card
was pulled and resumed recording on a new one; a start-up with no card has
not been tried.

## Remaining release work

- Validate installer interruption/resume and delayed-network behavior on
  hardware, including Keychain permission, reuse and forgetting.
- Fixed-camera RTSP timing persistence, fallback and recovery have passed;
  occasional longer frame intervals remain. Validate Home live/HSV alignment,
  longer-run drift and equivalent Pan/Tilt behavior.
- Exercise quality switching, motion off/on, credential rotation, updater
  blocking and RTSP service restart across normal boots on both models.
- Test concurrent clients, storage absence, delayed Wi-Fi and cold-power recovery.
- Select a stable LAN time source and validate isolation startup, restoration,
  DHCP changes, discovery, clock behavior and hub-mediated Home remote access.

Full internet blocking and perfect frame pacing are not finished features
until those checks pass. No firmware binaries are published; the toolkit
builds the image on your Mac.
