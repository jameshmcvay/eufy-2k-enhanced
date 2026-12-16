# The toolkit on Windows

Everything the Mac version does runs on 64-bit Windows 10 (1809 or newer) and
Windows 11. **One camera has been installed from Windows so far**; see
[what has been checked](#what-has-been-checked).

## Set up

You need about 4 GB of free space and, for the first installation of a camera only,
**Bluetooth 4.0 or newer**. No administrator rights.

```bat
windows\setup.cmd
.\eufyctl.cmd install --name camera
```

`setup.cmd` downloads [MSYS2](https://www.msys2.org/), checks it against a fixed
checksum, and installs the tools into `%LOCALAPPDATA%\eufyctl\msys64`. It changes
nothing else: no PATH, registry or services. To use another folder, name it; it
must be called `msys64`, be on an NTFS drive, and have no accented letters in its
path:

```bat
windows\setup.cmd D:\Tools\eufyctl\msys64
```

Running it again updates the tools. `.\eufyctl.cmd doctor` checks them, and says
whether this PC's Bluetooth will do. Many older adapters, such as the small
"CSR" USB sticks, only have Bluetooth 2.1; Windows then works with headphones and
controllers, but cannot reach the camera.

In the rest of the documentation, read `.\eufyctl.cmd` for `./eufyctl`, and
`.\eufyctl.cmd doctor` for `python3 installer/eufy_installer.py doctor`.

## No Bluetooth LE? Use an ESP32 board

Instead of a Bluetooth adapter, an ESP32 board on USB can talk to the camera. It
must have Espressif's own USB, as the Seeed Studio XIAO ESP32C6 does, and run
[MicroPython](https://micropython.org/download/ESP32_GENERIC_C6/). To install that
with Python for Windows, which **erases the board** (replace `COM3` and the name):

```powershell
py -m pip install esptool
py -m esptool --port COM3 erase-flash
py -m esptool --port COM3 write-flash 0 ESP32_GENERIC_C6-20260824-v1.29.0.bin
```

Then just leave it plugged in with a data cable, near the camera. The toolkit uses
it whenever the PC has no working Bluetooth LE, and stores nothing on it. If the PC
stops answering while the camera is redirected, the board sets the camera back
itself, as long as it has power and the connection lasts. It is needed only for the
installation.

## Firewall

During installation and updates over SYNC the camera fetches its files **from
your PC**. If Windows asks about Python, allow private networks. Your Wi-Fi has to be
set to "Private network" in Windows. The toolkit never changes the firewall.

If the camera is in another network or VLAN than the PC, the router must also let the
camera open connections to the PC on TCP port 8080 during the installation. Once the
camera runs the new firmware, the PC only has to reach the camera.

## Where things are

- **Sessions and SSH keys:** `home\eufy` in the `msys64` folder. Its Windows access
  rights admit only you. **Keep this folder:** without the SSH key you lose access to
  the camera's settings. Deleting `msys64` deletes it.
- **Downloaded clips** (`footage get`): `eufy-footage` in your Downloads folder, or
  where `--output` says, for example `--output D:\Clips`.
- **Saved Eufy sign-in** (`--remember`): `%LOCALAPPDATA%\eufyctl\sign-in`, encrypted
  by Windows for your user account, in place of the macOS Keychain.
- **What the camera said to an ESP32 board:** `bluetooth-board.log` next to the sessions
  in `home\eufy\.local\state\eufy-installer`.
- **Bluetooth helper:** built on your PC from `installer/assets/windows_helper.cs`
  by the compiler that comes with Windows.

## Differences from the Mac

- Ctrl-T does not toggle details; they are in `install.log` in the session folder.
- USB recovery research is Mac-only. It is not a working recovery there either.

## What has been checked

| Checked | How |
| --- | --- |
| `setup.cmd`, first run and repeat, user name with a space and an umlaut | Windows 11 |
| Full firmware build, twice, byte-identical, within the size limit | Windows 11, from Eufy's 2.3.2.6 |
| ONVIF package build, npm libraries, saved sign-in, private file modes | Windows 11 |
| Bluetooth helper, 30 cases with refusals, lost connections and stopping midway | Its real code against an imitated Windows Bluetooth and camera |
| Connection check and firmware transfer, with failures | The real workflow and server, the same imitation, and a program fetching the files |
| Eufy login with CAPTCHA and code, reusing and forgetting it | Against an imitated Eufy service |
| ESP32 board in place of the adapter, 33 cases, connection check and transfer | A real XIAO ESP32C6 with the camera imitated on it |
| The guided `install` from start to finish, recommended settings, pan and tilt | Windows 11, XIAO ESP32C6, a real T8410P on 2.3.2.6 in another VLAN |
| Stream check | Against a local RTSP server |

Not checked: a Bluetooth LE adapter in the PC itself.
