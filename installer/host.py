"""What differs between the computers this toolkit runs on: macOS, and Windows through MSYS2.

On Windows the toolkit runs under MSYS2's own Python (sys.platform 'cygwin').
It has POSIX modes, symlinks and file locks, which the installer depends on;
the Python from python.org has none of them. Zig, Node.js, CMake and FFmpeg are
ordinary Windows programs, and MSYS2 translates their path arguments.
"""
import os
import platform
import re
import shutil
import subprocess
import sys

MAC = sys.platform == 'darwin'
WINDOWS = sys.platform in ('cygwin', 'msys')
NAME = 'Mac' if MAC else 'PC'
KEYSTORE = 'macOS Keychain' if MAC else 'Windows user encryption (DPAPI)'

ZIG = {
    'darwin-arm64': ('zig-aarch64-macos-0.14.1', '.tar.xz', 45903552,
                     '39f3dc5e79c22088ce878edc821dedb4ca5a1cd9f5ef915e9b3cc3053e8faefa'),
    'darwin-x86_64': ('zig-x86_64-macos-0.14.1', '.tar.xz', 51044512,
                      'b0f8bdfb9035783db58dd6c19d7dea89892acc3814421853e5752fe4573e5f43'),
    'windows-x86_64': ('zig-x86_64-windows-0.14.1', '.zip', 82229343,
                       '554f5378228923ffd558eac35e21af020c73789d87afeabf4bfd16f2e6feed2c'),
}


def key():
    machine = platform.machine().lower().replace('amd64', 'x86_64')
    if MAC:
        return 'darwin-' + machine
    # Windows on Arm runs the x86_64 tools in emulation, and MSYS2 itself is x86_64.
    return 'windows-' + machine if WINDOWS else sys.platform + '-' + machine


def supported():
    return key() in ZIG


def requirement():
    if WINDOWS or os.name == 'nt':
        return 'Run the toolkit through eufyctl.cmd on 64-bit Windows 10 or 11, after windows\\setup.cmd.'
    return 'Supported computers: Macs, Apple Silicon or Intel, and 64-bit Windows 10 or 11 through eufyctl.cmd.'


def zig_source():
    """(archive name, url, size, sha256) of the pinned compiler; unsupported hosts get the macOS one."""
    folder, suffix, size, digest = ZIG.get(key(), ZIG['darwin-arm64'])
    return folder + suffix, 'https://ziglang.org/download/0.14.1/' + folder + suffix, size, digest


def zig_path(parent):
    folder = ZIG.get(key(), ZIG['darwin-arm64'])[0]
    return parent / folder / ('zig.exe' if WINDOWS else 'zig')


def prepare_environment():
    """Make every child see native symlinks and leave camera paths in compiler options alone."""
    if not WINDOWS:
        return
    # '-DMODULE="/system/..."' names a file on the camera. MSYS2 would turn it into C:/msys64/system/...
    os.environ['MSYS2_ARG_CONV_EXCL'] = '-D'
    # A copied link would end up in the image as a second file.
    if 'winsymlinks' not in os.environ.get('MSYS', ''):
        os.environ['MSYS'] = (os.environ.get('MSYS', '') + ' winsymlinks:sys').strip()
    # MSYS2 presets configure scripts for Windows programs; these builds are for the camera.
    os.environ['CONFIG_SITE'] = '/dev/null'
    # Zig otherwise looks for LOCALAPPDATA, which a clean MSYS2 shell does not always pass on.
    cache = os.path.join(os.path.expanduser('~'), '.cache', 'eufy-zig')
    os.environ.setdefault('ZIG_GLOBAL_CACHE_DIR', cache)


def required_tools():
    tools = ['node', 'npm', 'python3', 'ssh', 'ssh-keygen', 'make', 'mksquashfs', 'unsquashfs', 'ffmpeg']
    return tools + (['xcrun'] if MAC else ['bash', 'cygpath'] if WINDOWS else [])


def private_modes_work(folder):
    """Whether files here are really private. Call with umask 077.

    MSYS2 mounts drives without ACLs by default; modes are then only made up and secrets unprotected.
    """
    import tempfile
    with tempfile.TemporaryDirectory(dir=folder) as name:
        probe = os.path.join(name, 'mode')
        with open(probe, 'w'):
            pass
        # Entries inherited from the drive override the umask, and would leave new keys readable by others.
        if os.stat(probe).st_mode & 0o077:
            return False
        for mode in (0o600, 0o755, 0o640):
            os.chmod(probe, mode)
            if os.stat(probe).st_mode & 0o777 != mode:
                return False
        os.symlink('missing-target', os.path.join(name, 'link'))
        return os.readlink(os.path.join(name, 'link')) == 'missing-target'


def chmod_link(path):
    """Links are 0777 in the image. Only macOS gives them a mode of their own that needs setting."""
    if os.chmod in os.supports_follow_symlinks:
        os.chmod(path, 0o777, follow_symlinks=False)


def _windows_ping(text):
    # ping.exe also succeeds when a router or this PC answers "unreachable"; only a reply carries a TTL.
    return re.search(r'\bTTL[=:]\s*\d+', text or '', re.I) is not None


def ping(address, seconds=2):
    if not WINDOWS:
        return subprocess.run(['ping', '-c', '1', '-t', str(seconds), address], capture_output=True).returncode == 0
    program = windows_tool('ping.exe')
    result = subprocess.run([program, '-4', '-n', '1', '-w', str(seconds * 1000), address], capture_output=True)
    return result.returncode == 0 and _windows_ping(result.stdout.decode('latin-1'))


def windows_tool(name):
    """A program from System32, not a same-named one from MSYS2."""
    root = os.environ.get('SYSTEMROOT') or os.environ.get('SystemRoot') or 'C:\\Windows'
    root = '/' + root[0].lower() + root[2:].replace('\\', '/')
    return root + '/System32/' + name


def arp_output(address):
    """Neighbour table text in the `... at aa:bb:...` form that common.py reads."""
    if not WINDOWS:
        return subprocess.run(['arp', '-n', address], capture_output=True, text=True).stdout
    text = subprocess.run([windows_tool('arp.exe'), '-a', address], capture_output=True).stdout.decode('latin-1')
    found = re.search(r'^\s*' + re.escape(address) + r'\s+([0-9a-fA-F]{2}(?:-[0-9a-fA-F]{2}){5})\b', text, re.M)
    return address + ' at ' + found[1].replace('-', ':') if found else ''


def keep_awake(on):
    """Windows counterpart of caffeinate; lasts only as long as this thread."""
    import ctypes
    ES_CONTINUOUS, ES_SYSTEM_REQUIRED = 0x80000000, 0x00000001
    call = ctypes.CDLL('kernel32.dll').SetThreadExecutionState
    call.argtypes = [ctypes.c_uint]
    call.restype = ctypes.c_uint
    call(ES_CONTINUOUS | (ES_SYSTEM_REQUIRED if on else 0))


def native_path(path):
    """A path for a Windows program when MSYS2 cannot translate it, such as one inside a script."""
    if not WINDOWS:
        return str(path)
    return subprocess.run(['cygpath', '-m', str(path)], capture_output=True, text=True, check=True).stdout.strip()


# The camera connects to this computer; macOS asks by itself when that is blocked.
FIREWALL_HINT = (' Windows Firewall may have blocked the camera: in "Allow an app through firewall", python3 '
                 'needs "Private", and this Wi-Fi must be set to "Private network".') if WINDOWS else ''


def windows_path(path):
    return subprocess.run(['cygpath', '-w', str(path)], capture_output=True, text=True, check=True).stdout.strip()


def windows_helper():
    """The Bluetooth and sign-in helper, built once per version of its source by Windows' own compiler."""
    import hashlib
    import json
    from pathlib import Path
    from common import HERE, private_dir, require
    source = HERE / 'assets/windows_helper.cs'
    folder = Path.home() / '.local/share/eufyctl/windows'
    folder.mkdir(parents=True, exist_ok=True, mode=0o700)
    private_dir(folder)
    binary, receipt = folder / 'eufy-helper.exe', folder / 'eufy-helper.json'

    def digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()
    if binary.exists() and receipt.exists():
        if receipt.read_text() == json.dumps({'source': digest(source), 'binary': digest(binary)}):
            return binary
    framework = Path(windows_tool('x')).parent.parent / 'Microsoft.NET/Framework64/v4.0.30319'
    metadata = Path(windows_tool('WinMetadata'))
    require((framework / 'csc.exe').exists() and (metadata / 'Windows.Devices.winmd').exists(),
            'This Windows lacks .NET Framework 4.8 or its Bluetooth description; both are part of Windows 10 and 11.')
    fresh = folder / 'fresh.exe'
    fresh.unlink(missing_ok=True)
    references = [framework / name for name in (
        'System.Runtime.dll', 'System.Runtime.InteropServices.WindowsRuntime.dll')]
    references += [metadata / name for name in ('Windows.Devices.winmd', 'Windows.Foundation.winmd', 'Windows.Storage.winmd')]
    result = subprocess.run([str(framework / 'csc.exe'), '-nologo', '-target:exe', '-platform:x64', '-optimize+', '-warn:0',
                             '-out:' + windows_path(fresh), '-r:System.Web.Extensions.dll', '-r:System.Security.dll',
                             *('-r:' + windows_path(path) for path in references), windows_path(source)],
                            capture_output=True, timeout=180)
    if result.returncode or not fresh.exists():
        (folder / 'build.log').write_bytes(result.stdout + result.stderr)
        require(False, 'The Windows helper could not be built. Details: ' + windows_path(folder / 'build.log'))
    fresh.chmod(0o700)
    os.replace(fresh, binary)
    receipt.write_text(json.dumps({'source': digest(source), 'binary': digest(binary)}))
    return binary


def board_ports():
    """Serial ports of plugged-in boards with Espressif's own USB; nothing else is ever opened."""
    from pathlib import Path
    ports = []
    for name in Path('/proc/registry/HKEY_LOCAL_MACHINE/SYSTEM/CurrentControlSet/Enum/USB').glob('VID_303A*/*/Device Parameters/PortName'):
        found = re.fullmatch(r'COM(\d+)', name.read_bytes().rstrip(b'\0').decode('latin-1'))
        port = Path('/dev/ttyS' + str(int(found[1]) - 1)) if found else None
        if port and port.exists():  # The registry also remembers boards that are no longer there.
            ports.append(str(port))
    return sorted(set(ports))


def bluetooth_board():
    """Port of an ESP32 that can stand in for the PC's Bluetooth, or None."""
    from ble_bridge import describe
    return next((port for port in board_ports() if describe(port)), None)


_bluetooth_command = None


def bluetooth_command():
    """What starts the Bluetooth helper: the PC's own adapter if it will do, otherwise a board on USB."""
    global _bluetooth_command
    if _bluetooth_command is None:
        board = bluetooth_board() if _adapter_problem() else None
        if not board:
            return [str(windows_helper())]
        from common import HERE
        _bluetooth_command = [sys.executable, str(HERE / 'ble_bridge.py'), board]
    return _bluetooth_command


def bluetooth_problem():
    """Why this PC cannot set up a camera over Bluetooth, or None. macOS reports it when the scan starts."""
    if not WINDOWS:
        return None
    problem = _adapter_problem()
    if not problem or len(bluetooth_command()) > 1:
        return None
    if board_ports():
        return problem + ' The ESP32 board on USB did not answer either: it needs MicroPython, see docs/WINDOWS.md.'
    return problem


def _adapter_problem():
    import json
    result = subprocess.run([str(windows_helper()), 'status'], stdin=subprocess.DEVNULL, capture_output=True, timeout=30)
    try:
        state = json.loads(result.stdout)
    except ValueError:
        state = {}
    if not state.get('adapter'):
        return 'This PC has no Bluetooth adapter that Windows can use. A USB adapter with Bluetooth 4.0 or newer is enough.'
    if not state.get('on'):
        return 'Bluetooth is turned off. Turn it on under Settings > Bluetooth & devices, then try again.'
    if not state.get('low_energy'):
        return ('This Bluetooth adapter has no Bluetooth Low Energy, which the camera uses. '
                'Use a USB adapter with Bluetooth 4.0 or newer, or an ESP32 board as described in docs/WINDOWS.md; '
                'only the installation needs it.')
    return None


def node_environment():
    """For Node.js programs that use the saved sign-in: they cannot build the helper themselves."""
    return {**os.environ, 'EUFY_WINDOWS_HELPER': windows_path(windows_helper())} if WINDOWS else None


def _argument(text):
    option, equals, value = text.partition('=') if text.startswith('--') else ('', '', text)
    if not re.match(r'[A-Za-z]:[\\/]|\.{1,2}\\|\\\\', value):
        return text
    return option + equals + subprocess.run(['cygpath', '-u', value], capture_output=True, text=True, check=True).stdout.rstrip('\n')


def downloads():
    """The user's own download folder: the private home of MSYS2 is out of sight."""
    from pathlib import Path
    profile = os.environ.get('USERPROFILE') if WINDOWS else None
    return Path(_argument(profile) if profile else Path.home()) / 'Downloads'


def shown_path(path):
    return windows_path(path) if WINDOWS else str(path)


class _Words:
    """Console output in the words of this computer; everything else passes through."""
    CHANGES = (('./eufyctl', '.\\eufyctl.cmd'), ('his Mac', 'his PC'), ('macOS Keychain', KEYSTORE))

    def __init__(self, stream):
        self._stream = stream

    def write(self, text):
        structured = text.lstrip()[:1] in ('{', '[')  # JSON needs its backslashes doubled.
        for mac, windows in self.CHANGES:
            text = text.replace(mac, windows.replace('\\', '\\\\') if structured else windows)
        return self._stream.write(text)

    def __getattr__(self, name):
        return getattr(self._stream, name)


def localize():
    """Messages name ./eufyctl and "this Mac" in many places; change them once, where they are shown.

    The other way round, folders given as D:\\Clips or .\\clips become paths this Python understands.
    """
    if WINDOWS:
        sys.argv[1:] = [_argument(text) for text in sys.argv[1:]]
        sys.stdout = sys.__stdout__ = _Words(sys.stdout)
        sys.stderr = sys.__stderr__ = _Words(sys.stderr)


def command_name():
    return '.\\eufyctl.cmd' if WINDOWS else './eufyctl'


prepare_environment()
