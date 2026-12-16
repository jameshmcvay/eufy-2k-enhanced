# Compatibility and validation

Tested on one T8400P (fixed) and one T8410P (Pan/Tilt). Images are built on
Eufy's 2.3.2.6 firmware. The installer accepts a camera on stock 2.3.2.4 or
2.3.2.6. A first installation from stock 2.3.2.6 passed on the fixed camera on
1 December 2026, after `eufyctl uninstall` had returned it to stock. No other
model or version is supported. A matching CPU family is not sufficient
evidence of compatibility.

| Capability | Current evidence | Limit |
| --- | --- | --- |
| Initial installation | Two owner-run installations on the fixed camera from stock 2.3.2.6 (after `eufyctl uninstall`), the second with the guided installer, passed image, identity, sensor and partition readback checks | Pan/Tilt was installed from stock 2.3.2.6 once, from Windows; stopping and resuming an installation is untested on hardware |
| SSH updates | Owner-operated updates passed on both models | Interrupted flash and cold-power recovery are not established |
| Start-up | Every boot is health-checked. On Pan/Tilt a crashed start-up went back to the profile by itself twice in a row; on Fixed, three forced crashes latched the fallback and the camera returned to the profile by itself 26 minutes later | Eufy's program sometimes crashes 35 to 47 s into start-up, mostly in the evening with people moving in view: 18 of about 130 evening boots, none of about 120 overnight. Cause not found |
| HomeKit and RTSP together | Both models have owner-confirmed live video/audio and playable Home recordings | Multiple-client and longer endurance coverage remains incomplete |
| 1296p detail profile | Runtime HomeKit encoder configuration and owner playback passed on both models; fixed-camera confirmation followed a normal reboot | Downloaded HSV clip dimensions and correct capability negotiation remain unverified |
| RTSP decoding | Fixed has a ten-minute two-client HEVC/48 kHz pass at 1080p20, with measured video intervals within 50±2 ms | Original intermittent client-startup failure and sustained continuity remain open; 25 fps gaps are not resolved |
| ONVIF | Discovery, authentication, event snapshots and persistence tested; one recorder integration confirmed | Not certified; broader recorder, overflow, reconnect and cold-boot testing remains |
| SD recording coexistence | Shares the RTSP video encoder; earlier card-removal checks retained streaming | Current-image SD-absent startup and extended storage testing remain |
| Pan and tilt in Home | Off by default. Eufy's motor code with the module passes in emulation, and the HomeKit service passes against an independent client in an emulated MIPS Linux. On one T8410P with 2.3.2.6 the lens moves exactly, and that client paired, pressed buttons and unpaired; its owner then added it in the Home app | Buttons, scenes and automations in the Home app not recorded; see [Pan and tilt](PAN-TILT.md) |
| Toolkit on Windows | Set-up and reproducible firmware and ONVIF builds pass on Windows 11; one T8410P was installed from there, with a XIAO ESP32C6 as the Bluetooth adapter | A Bluetooth adapter in the PC itself is untested; see [Windows](WINDOWS.md) |
| Optional plain MP4 / shared 48 kHz audio | Both models run HEVC, plain MP4 and 48 kHz audio every day; in one watch (34 hours on the fixed camera, 25 on Pan/Tilt) they saved 776 motion clips, none empty. Clips download with `eufyctl footage` and play as ordinary MP4 | Lip sync has not been measured |
| HomeKit Talk | Both models played Home's voice through the speaker at 24 kHz, and one also at 16 kHz, with no decoder errors; the delay was judged at under a second | Not measured beside RTSP and SD recording; chimes, echo and Home's Mute and Volume are untested |
| Pairing with Home without the Eufy app | Off by default. With `eufyctl pairing CAMERA direct` the fixed camera starts with Eufy's check removed, on the profile and on stock streaming, and in emulation Eufy's program then reads only its stored pairings | No camera has been removed from Home and paired again with it. The start-up an unpaired camera takes, and its return to the profile after pairing, pass in fixtures only. Removing a camera from Home deletes its HomeKit Secure Video recordings |
| Plain MP4 retention and full-filesystem recovery | Fixed-camera isolated filesystem tests passed real ENOSPC recovery, resumed HEVC/AAC48 decoding and oldest-file retention with active/unrelated files preserved | Synthetic footage only; physical card removal/reinsertion and equivalent Pan/Tilt validation remain |
| Keeping Eufy's cloud out | Both cameras run with Eufy's updater blocked and `eufyctl cloud` making Eufy's own lookups fail at once, behind a router rule that allows NTP and DNS and rejects the rest; clocks set themselves on every boot. Bounded camera-side blocking trials restore themselves | The cloud setting is not a firewall: traffic by IP address needs the router rule. No guarded camera has been offered a real Eufy update; the refusal is proven in emulation. Permanent camera-side blocking waits on clock and recovery tests |
| USB recovery | Research tools exist | The tested OTG route did not work; not a recovery guarantee |

The balanced profile targets 1920×1080 at 25 fps and 2 Mbps for HomeKit. The detail
profile targets 2304×1296 at 25 fps and approximately 2 Mbps. RTSP/SD targets
1920×1080 at 25 fps and 1 Mbps, or 2304×1296 at 1 to 2 Mbps with `eufyctl
resolution`, which needs HomeKit at 1080p. These are configuration targets,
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
builds the image on your computer.
