"""Ingenic boot-ROM recovery preparation, RAM bootstrap and flash backup.

No erase/write command is exposed. USB IDs identify a transport, not a camera
model or owner. Connect only the intended camera; hardware validation is pending.
"""
import contextlib
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import time
from common import Stop, require, private_dir, load, save, sha, lock

UPSTREAM = 'https://github.com/wltechblog/thingino-dfu.git'
COMMIT = 'fccb3e5935eb6a957fab9531f1ed44a75b725553'
PAYLOADS = {
    'tpl.bin': '04d047823a614c38672d247e733c5bf94968425b2809f09064f2ea9eedb6c0c1',
    'uboot.bin': '21a552be39acc7863fd931ff810b79aa21c995e59dae4d204207418cccd4d121',
}
FLASH_BYTES = 32 * 1024 * 1024
DEFAULT_TOOLS = Path.home() / '.cache/eufy-usb-recovery'
PRODUCTS = {0xc309: 'bootrom', 0x4d44: 'dfu'}


def command(args, *, cwd=None, timeout=60):
    try:
        r = subprocess.run([str(x) for x in args], cwd=cwd, capture_output=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Stop('USB recovery host command failed: ' + type(e).__name__ + '. No automatic retry.') from None
    require(r.returncode == 0, 'USB recovery host command failed (exit ' + str(r.returncode) + '). No automatic retry; raw output withheld.')
    return r.stdout


def mac_devices(tree):
    result = []
    def visit(value):
        if isinstance(value, dict):
            if value.get('idVendor') == 0xa108 and value.get('idProduct') in PRODUCTS:
                result.append({'stage': PRODUCTS[value['idProduct']],
                               'vendor': 'a108', 'product': f"{value['idProduct']:04x}",
                               'location': str(value.get('locationID', 'unknown'))})
            for child in value.values():
                visit(child)
        elif isinstance(value, list):
            for child in value:
                visit(child)
    visit(tree)
    return result


def devices():
    # OS inventory only: unlike upstream -l, this does not upload a SoC probe.
    if sys.platform == 'darwin':
        return mac_devices(plistlib.loads(command(['/usr/sbin/ioreg', '-a', '-p', 'IOUSB', '-l'])))
    require(sys.platform.startswith('linux'), 'USB recovery currently supports macOS and Linux.')
    found = []
    for p in sorted(Path('/sys/bus/usb/devices').iterdir()):
        try:
            vid = int((p / 'idVendor').read_text().strip(), 16)
            pid = int((p / 'idProduct').read_text().strip(), 16)
        except (OSError, ValueError):
            continue
        if vid == 0xa108 and pid in PRODUCTS:
            found.append({'stage': PRODUCTS[pid], 'vendor': 'a108',
                          'product': f'{pid:04x}', 'location': p.name})
    return found


def single(stage):
    found = devices()
    require(len(found) == 1, 'Connect exactly one Ingenic camera over USB before proceeding.')
    require(found[0]['stage'] == stage, 'Expected USB ' + stage + ' mode. No automatic bootstrap or flash operation attempted.')
    return found[0]


def prepare(root):
    """Build a pinned host tool and stage only reviewed T31X RAM payloads."""
    for name in ('git', 'cmake', 'cc'):
        require(shutil.which(name), 'Missing host prerequisite: ' + name)
    source = root / 'thingino-dfu'
    if not source.exists():
        command(['git', 'clone', '--no-checkout', UPSTREAM, source], timeout=180)
        command(['git', 'checkout', '--detach', COMMIT], cwd=source)
    require(command(['git', 'rev-parse', 'HEAD'], cwd=source).decode().strip() == COMMIT,
            'USB source revision differs from the pinned revision; use a separate tool directory.')
    require(not command(['git', 'status', '--porcelain', '--untracked-files=no'], cwd=source).strip(),
            'USB source has tracked modifications; refusing to build.')
    for name, digest in PAYLOADS.items():
        require(sha(source / 'firmware/dfu/t31x' / name) == digest, 'RAM bootstrap payload hash mismatch.')
    command(['cmake', '-S', source, '-B', source / 'build', '-DCMAKE_BUILD_TYPE=Release'], timeout=120)
    command(['cmake', '--build', source / 'build', '--target', 'thingino-dfu', '-j', '4'], timeout=180)
    # Restrict auto-detection to the reviewed T31X payload directory. Unknown
    # variants fail for lack of a loader; never override the detected CPU.
    payload_dir = root / 'ram-firmware/dfu/t31x'
    payload_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    for name, digest in PAYLOADS.items():
        destination = payload_dir / name
        require(not destination.is_symlink(), 'Unsafe RAM payload path.')
        shutil.copyfile(source / 'firmware/dfu/t31x' / name, destination)
        destination.chmod(0o600)
        require(sha(destination) == digest, 'Staged RAM payload hash mismatch.')
    tool = source / 'build/cli/thingino-dfu'
    save(root / 'tool.json', {'schema': 1, 'commit': COMMIT, 'tool_sha256': sha(tool), 'payloads': PAYLOADS})
    return {'host_tool_prepared': True, 'source_commit': COMMIT,
            'camera_contacted': False, 'hardware_validated': False}


def checked_tool(root):
    require((root / 'tool.json').is_file(), 'USB host tools are not prepared. Run eufyctl usb prepare first.')
    manifest = load(root / 'tool.json')
    tool = root / 'thingino-dfu/build/cli/thingino-dfu'
    require(manifest.get('schema') == 1 and manifest.get('commit') == COMMIT and
            not tool.is_symlink() and sha(tool) == manifest.get('tool_sha256'), 'USB host tool verification failed; run usb prepare.')
    for name, digest in PAYLOADS.items():
        p = root / 'ram-firmware/dfu/t31x' / name
        require(not p.is_symlink() and sha(p) == digest, 'USB RAM payload verification failed.')
    return tool


@contextlib.contextmanager
def awake():
    # Prevent the host sleep that previously invalidated camera tests. Own only
    # this child process; never kill another session's sleep inhibitor.
    child = None
    if sys.platform == 'darwin':
        child = subprocess.Popen(['/usr/bin/caffeinate', '-i', '-s', '-w', str(os.getpid())],
                                 stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    from host import WINDOWS, keep_awake
    if WINDOWS:
        keep_awake(True)
    try:
        yield
    finally:
        if WINDOWS:
            keep_awake(False)
        if child is not None and child.poll() is None:
            child.terminate()
            child.wait(timeout=5)


def bootstrap(root, apply=False):
    if not apply:
        return {'action': 'bootstrap', 'camera_changes': False, 'flash_writes': False,
                'on_apply': 'Auto-detect silicon; load pinned T31X recovery code into RAM. Interrupts normal operation.'}
    tool = checked_tool(root)
    before = single('bootrom')
    save(root / 'bootstrap.json', {'schema': 1, 'stage': 'requested', 'transport': before,
                                  'commit': COMMIT, 'time': time.time(), 'flash_writes': False})
    with awake():
        command([tool, '--firmware-dir', root / 'ram-firmware', '-b'], timeout=120)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            found = devices()
            if len(found) == 1 and found[0]['stage'] == 'dfu':
                result = {'schema': 1, 'stage': 'dfu-detected', 'transport': found[0],
                          'commit': COMMIT, 'time': time.time(), 'flash_writes': False,
                          'camera_identity_verified': False}
                save(root / 'bootstrap.json', result)
                return result
            time.sleep(1)
    raise Stop('DFU re-enumeration not observed. No flash write attempted; do not retry blindly.')


def backup(root, output):
    """Two complete, matching reads; never auto-bootstrap from a read request."""
    tool = checked_tool(root)
    transport = single('dfu')
    receipt = load(root / 'bootstrap.json')
    require(receipt.get('stage') == 'dfu-detected' and receipt.get('transport') == transport and
            receipt.get('commit') == COMMIT,
            'No matching local bootstrap receipt. Start with usb bootstrap; do not assume a foreign DFU layout.')
    output = Path(output).expanduser().absolute()
    require(not output.exists() and not output.is_symlink(), 'Backup destination already exists; use a new directory.')
    output.mkdir(mode=0o700)
    private_dir(output)
    save(output / 'backup.json', {'schema': 1, 'verified': False, 'contains_device_secrets': True})
    # An empty firmware directory ensures upstream cannot implicitly bootstrap
    # a newly attached bootrom device when executing its read command.
    empty = output / 'no-bootstrap'
    empty.mkdir(mode=0o700)
    listing = command([tool, '--firmware-dir', empty, '-l']).decode()
    require('alt 0: "flash"' in listing, 'Expected whole-flash DFU alternate is absent. No reads attempted.')
    entries = []
    with awake():
        for name in ('flash-a.bin', 'flash-b.bin'):
            require(single('dfu') == transport, 'USB transport changed during backup.')
            print('Reading ' + name + ' (32 MiB expected)…', flush=True)
            path = output / name
            # The destination is inside a newly created private directory.
            command([tool, '--firmware-dir', empty, '--alt', 'flash', '-r', path], timeout=300)
            require(path.is_file() and not path.is_symlink() and path.stat().st_size == FLASH_BYTES,
                    'Flash read length differs from the reviewed 32 MiB family. Partial files preserved privately.')
            path.chmod(0o600)
            with path.open('rb') as source:
                os.fsync(source.fileno())
            entries.append({'file': name, 'bytes': FLASH_BYTES, 'sha256': sha(path)})
        require(single('dfu') == transport, 'USB transport changed after backup.')
    require(entries[0]['sha256'] == entries[1]['sha256'], 'Flash reads differ. Backup is NOT verified; no flash write attempted.')
    result = {'schema': 1, 'verified': True, 'contains_device_secrets': True,
              'flash_writes': False, 'camera_identity_verified': False,
              'commit': COMMIT, 'transport': transport, 'files': entries}
    save(output / 'backup.json', result)
    return {'backup': str(output), 'verified': True, 'matching_reads': 2,
            'bytes': FLASH_BYTES, 'flash_writes': False}


def verify_backup(output):
    output = private_dir(Path(output).expanduser().absolute())
    receipt = load(output / 'backup.json')
    require(receipt.get('schema') == 1 and receipt.get('verified') is True and
            receipt.get('commit') == COMMIT, 'No verified backup receipt.')
    entries = receipt.get('files', [])
    require(len(entries) == 2 and [e.get('file') for e in entries] == ['flash-a.bin', 'flash-b.bin'], 'Unexpected backup files.')
    for entry in entries:
        path = output / entry['file']
        require(not path.is_symlink() and path.is_file() and path.stat().st_size == FLASH_BYTES and
                entry.get('bytes') == FLASH_BYTES and sha(path) == entry.get('sha256'), 'Backup file length or hash mismatch.')
    require(entries[0]['sha256'] == entries[1]['sha256'], 'Backup reads do not match.')
    return {'verified': True, 'matching_reads': 2, 'camera_contacted': False,
            'camera_identity_verified': False, 'backup': str(output)}


def dispatch(args):
    if args.action == 'detect':
        return {'devices': devices(), 'probe_uploaded': False, 'camera_identity_verified': False}
    if args.action == 'verify-backup':
        return verify_backup(args.output)
    root = args.tool_dir.expanduser().absolute()
    root.mkdir(parents=True, exist_ok=True, mode=0o700)
    private_dir(root)
    with lock(root):
        if args.action == 'prepare':
            return prepare(root)
        if args.action == 'bootstrap':
            return bootstrap(root, args.apply)
        if args.action == 'backup':
            return backup(root, args.output)
    raise Stop('Unknown USB recovery action.')
