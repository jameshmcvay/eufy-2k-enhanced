# Third-party components

This repository builds on existing projects and the camera's vendor firmware.
The project's GPL-3.0 licence covers its own code. It does not replace
third-party notices or grant rights to redistribute vendor firmware. No vendor
images or prebuilt camera binaries are included.

| Component | Use | Pin / notice location |
| --- | --- | --- |
| [eufy-security-client](https://github.com/bropat/eufy-security-client) | Owner login and initial P2P updater communication | `installer/package-lock.json` |
| [Dropbear](https://matt.ucc.asn.au/dropbear/dropbear.html) | Camera SSH service | Installer download/build recipe and upstream source notices |
| [Zig](https://ziglang.org/) | Cross-compilation | Installer's pinned toolchain download |
| [FDK AAC](https://github.com/mstorsjo/fdk-aac) | Matching headers for the camera's existing audio library | `rtsp-homekit/diagnostic/fdk-header-manifest.json`; headers/library are not bundled here |
| [onvif_simple_server](https://github.com/roleoroleo/onvif_simple_server) | Optional ONVIF implementation | `installer/onvif_build.py`; package includes `ONVIF-COPYING` |
| [LibTomCrypt](https://github.com/libtom/libtomcrypt) | Optional ONVIF cryptography | Same pinned build recipe; `LIBTOMCRYPT-LICENSE` |
| [json-c](https://github.com/json-c/json-c) | Optional ONVIF JSON handling | Same pinned build recipe; `JSON-C-COPYING` |
| [Chrony](https://chrony-project.org/) | Experimental local timekeeping | `installer/clock_build.py`; `CHRONY-COPYING` |
| [WebRTC](https://webrtc.googlesource.com/src) | Three-band filter-bank adaptation for the optional 48 kHz noise-suppression trial | `rtsp-homekit/research/three_band_filter/upstream.json`; package includes `WEBRTC-LICENSE` and `WEBRTC-PATENTS` |
| [thingino-dfu](https://github.com/wltechblog/thingino-dfu) | Deferred USB recovery research | `installer/usb_recovery.py`; not a working recovery promise |
| [MSYS2](https://www.msys2.org/) | Build tools on Windows, installed by `windows/setup.cmd` | Archive pinned there; its packages are current versions signed by MSYS2 |

The builders fetch pinned inputs separately and retain applicable package
notices where implemented. Before any binary distribution, review every included
component's notices and source obligations, plus vendor redistribution rights.
This inventory is preparation for that review, not a claim that binary-release
obligations have been completed.
