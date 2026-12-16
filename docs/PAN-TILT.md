# Pan and tilt in Apple Home

For the Indoor Cam 2K Pan & Tilt (T8410P). Optional, off by default, and **tested
on one camera only**: see [what has been checked](#what-has-been-checked).

Apple Home has no pan and tilt control for third-party cameras, and HomeKit's
tilt and pan characteristics never show up there for a camera. So the camera
offers a second, small HomeKit bridge of its own:

- **Four buttons**, left, right, up and down. Each tap moves the lens one step;
  quick taps add up.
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
./eufyctl ptz camera right --steps 3
./eufyctl ptz camera save "Door" --apply    # the current lens position
./eufyctl ptz camera goto "Door"
./eufyctl ptz camera remove "Door" --apply
./eufyctl ptz camera names "Links" "Rechts" "Hoch" "Runter" --apply
./eufyctl ptz camera stop
```

While privacy mode has parked the lens, or the Eufy app is moving it, the
buttons report an error in Home instead of doing nothing.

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
| Every `eufyctl ptz` command | Against that emulated Linux |

Not checked: scenes and automations in the Home app, and limits and privacy mode on a real camera.

`rtsp-homekit/ptz/tests/` holds the first two checks. In the emulated Linux, start
`ptzd` through `linux310.c` from that folder: it withholds the system calls that
the camera's older Linux 3.10 lacks, which a newer one would silently offer.
