# Pan and tilt in Apple Home

For the Indoor Cam 2K Pan & Tilt (T8410P). Optional, off by default, and **tested
on one camera only**: see [what has been checked](#what-has-been-checked).

Apple Home has no pan and tilt control for third-party cameras, and HomeKit's
tilt and pan characteristics never show up there for a camera. So the camera
offers a second, small HomeKit bridge of its own:

- **Four buttons**, left, right, up and down. Each tap moves the lens 10
  degrees, or as far as you choose; quick taps add up.
- **Saved positions**, up to eight, each with its own button. "Door" or "Crib"
  turns the lens there. Positions also work in scenes, automations and Siri.

Every button is a switch that turns itself off again. Put them in the same
room as the camera. The bridge runs on the camera, needs no internet, and has
its own pairing: the camera's own HomeKit pairing and recordings stay as they
are.

## Turn it on

The camera needs an image built with this version of the toolkit. A camera that
was installed earlier gets it with `./eufyctl update camera`.

```sh
./eufyctl ptz camera enable --apply
./eufyctl reboot camera --apply
./eufyctl ptz camera                   # shows the state and the setup code
```

In Home choose Add Accessory, then More options, pick the bridge and enter the
code. Home may note that the accessory is not certified.

## Use it

```sh
./eufyctl ptz camera step 10 5 --apply      # degrees per tap: left and right, up and down
./eufyctl ptz camera right 2                # once, to line it up exactly
./eufyctl ptz camera save "Door" --apply    # the current lens position
./eufyctl ptz camera goto "Door"
./eufyctl ptz camera remove "Door" --apply
./eufyctl ptz camera names "Links" "Rechts" "Hoch" "Runter" --apply
./eufyctl ptz camera stop
```

While Eufy's own privacy mode (camera off in the Eufy app) has parked the lens,
or the Eufy app is moving it, the buttons report an error in Home instead of
doing nothing.

**Off in the Home app is not that privacy mode.** It stops Home's live view and
recordings only. RTSP and SD recording carry on, the lens stays where it is, and
the buttons still move it. To park the lens as well:

```sh
./eufyctl ptz camera park on --apply    # or: park off
```

The lens then moves to Eufy's own parking place within a few seconds of Off, the
buttons wait, and it returns when the camera is on again. This also holds after a
restart. It moves the lens only: RTSP and SD recording still carry on, with
sound, and show what the parked lens sees.

## Preview picture in Home

Eufy takes a preview picture every 20 seconds, keeps three and gives Home the
oldest, so the preview runs 40 to 60 seconds behind although Home says "now".
With this package Home gets the newest one. A new picture is taken right after
the lens stops, and about every 6 seconds while Home is asking for them. Home
itself asks about every 10 seconds.

## Microphone level

Eufy's HomeKit part sets the microphone to 50 of 100 at each start, which makes
it very quiet. This package can hold another level:

```sh
./eufyctl mic camera                  # show it
./eufyctl mic camera 80 --apply       # or: default
```

It applies within seconds to Home, RTSP and SD recordings, and stays after a
restart. Noise rises too: try 70 to 80 first. Each 2 is 1 dB; 80 measured 16 dB
louder than 50 in a quiet room.

## Turn it off

`ptz camera disable --apply` removes it and keeps pairing and positions;
`--forget` removes those too. If the bridge was deleted in Home while the camera
was off, `ptz camera unpair --apply` makes it ready to be added again.

## How it works

A module loaded into Eufy's program adds one thread to it and moves the lens through Eufy's own motor functions, so their limits and mirrored
image setting apply. It starts only if the program is exactly the reviewed
one from 2.3.2.6. A separate program, `ptzd`, speaks HomeKit on TCP port 47130
and passes requests to the module over a local socket.

If the camera does not finish starting twice in a row with the module, it
starts without it from then on. Nothing here writes firmware.

Sources: `rtsp-homekit/ptz/`, `installer/ptz.py`, `installer/assets/ptz_*.sh`.

## What has been checked

| Checked | How |
| --- | --- |
| Movement, limits, taps that add up, parked, busy, stop | Eufy's real motor code from 2.3.2.6 in a CPU emulator, with an imitated motor |
| Pairing, wrong codes, events, scenes, several connections, discovery | `ptzd` in an emulated MIPS Linux, against an independent HomeKit client |
| Start, crash, restart, automatic shut-off, damaged package | The real scripts in that emulated Linux |
| Start, all four directions with exact steps, discovery across two networks | A real T8410P on 2.3.2.6 |
| Pairing, reading, pressing buttons, unpairing | The same camera, with the same independent client |
| Adding the bridge in the Home app | The same camera, by its owner |
| Off in Home: no parking unless asked for, RTSP carries on | The same camera |
| Parking, waiting buttons, return (also when turned on in Home), parking after a restart | The same camera and the emulator |
| Newest preview picture only, and a new one after a move | The same camera, read from the running program, and the emulator |
| Extra preview pictures while Home is asking | The same camera, 6 s apart instead of 20, and the emulator |
| Microphone level 50 to 80 and back, and after a restart | The same camera, measured in the RTSP stream, and the emulator |
| Every `eufyctl ptz` command | Against that emulated Linux |

Not checked: scenes and automations in the Home app, and limits and Eufy's privacy mode on a real camera.

`rtsp-homekit/ptz/tests/` holds the first two checks. In the emulated Linux, start
`ptzd` through `linux310.c` from that folder: it withholds the system calls that
the camera's older Linux 3.10 lacks, which a newer one would silently offer.
