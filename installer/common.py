"""Private resumable state and bounded, verified downloads. No camera operations."""
from pathlib import Path
import contextlib
import fcntl
import hashlib
import ipaddress
import json
import os
import stat
import subprocess
import tempfile
import threading
import time
import urllib.parse
import urllib.request

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
DIAG = ROOT / 'rtsp-homekit/diagnostic'
DOMAINS = {'https://security-app-eu.eufylife.com', 'https://security-app.eufylife.com'}
MODEL_NAMES = {'T8400P': 'Fixed Indoor Cam 2K', 'T8410P': 'Pan/Tilt Indoor Cam 2K'}

def camera_label(target):
    serial = target.get('station_sn', '')
    model = serial[:6] if serial else target.get('model', '')
    require(model in MODEL_NAMES, 'Unrecognized camera model; refusing an ambiguous target label.')
    suffix = ' …' + serial[-4:] if serial else ''
    return MODEL_NAMES[model] + ' (' + model + ')' + suffix

class Stop(RuntimeError):
    """A deliberately safe user-facing diagnostic, never raw network data."""

@contextlib.contextmanager
def progress(label):
    """Keep long offline build steps visibly alive without exposing compiler logs."""
    started=time.monotonic();done=threading.Event()
    import os,sys
    import guide
    if guide.pages():
        # Quiet: one live line that the next status replaces; a tick only in detail mode.
        guide.status(label+'…')
        def tick():
            while not done.wait(5):
                guide.status(f'{label}… {int(time.monotonic()-started)} s')
        worker=threading.Thread(target=tick,daemon=True);worker.start()
        try:yield
        finally:done.set();worker.join()
        if guide.detailed():guide.done(f'{label} ({int(time.monotonic()-started)} s)')
        return
    print(label+'…',flush=True)
    def report():
        while not done.wait(15):
            print(label+f'… {int(time.monotonic()-started)} seconds',flush=True)
    worker=threading.Thread(target=report,daemon=True);worker.start()
    try:yield
    finally:done.set();worker.join()

SILENT_PEAK_DB = -70  # a quiet room peaks near -45 dB; a dead microphone near -84 dB

def audio_level_problem(final):
    """Why the checker's decoded microphone level fails, or None."""
    peak = final.get('audio_peak_db')
    if type(peak) not in (int, float):
        return 'The microphone level was not measured, so sound is unverified. Run the check again; if this repeats, update FFmpeg.'
    if peak < SILENT_PEAK_DB:
        return (f'The microphone is silent (peak {peak:g} dB). Check that the camera microphone is not muted '
                'or turned down in Apple Home and the Eufy app.')

APPLE_PYTHON='/usr/bin/python3'
_ARP_LINE=r'\bat ([0-9a-fA-F]{1,2}(?::[0-9a-fA-F]{1,2}){5})\b'

def neighbour_hardware_address(host):
    """The hardware address this computer has for an IPv4 neighbour, as aa:bb:cc:dd:ee:ff, or None."""
    import re,sys
    def parse(out):
        found=re.search(_ARP_LINE,out or '')
        return ':'.join(part.zfill(2) for part in found.group(1).lower().split(':')) if found else None
    from host import arp_output
    seen=parse(arp_output(host))
    # On some Macs arp started from Homebrew's Python sees no entry that the same arp started from Apple's does.
    # Only the lookup moves there: the rest of the run needs this interpreter.
    # Apple's launcher runs the Xcode or Command Line Tools copy, which reports that path.
    apple=sys.executable==APPLE_PYTHON or sys.executable.startswith(('/Applications/Xcode','/Library/Developer/CommandLineTools/'))
    if seen is None and sys.platform=='darwin' and not apple and os.path.exists(APPLE_PYTHON):
        try:
            seen=parse(subprocess.run([APPLE_PYTHON,'-I','-c','import subprocess,sys;sys.stdout.write(subprocess.run(["arp","-n",sys.argv[1]],capture_output=True,text=True).stdout)',host],
                                      capture_output=True,text=True,timeout=20).stdout)
        except (OSError,subprocess.TimeoutExpired):pass
    return seen

def require(ok, message):
    if not ok:
        raise Stop(message)

def private_dir(path):
    path = Path(path).absolute()
    s = path.lstat()
    require(stat.S_ISDIR(s.st_mode) and not path.is_symlink() and s.st_uid == os.getuid()
            and not s.st_mode & 0o077, 'State directory must be owned by you, mode 0700, and not a symlink.')
    return path

def new_state():
    base = Path.home() / '.local/state/eufy-installer'
    base.mkdir(parents=True, exist_ok=True, mode=0o700)
    private_dir(base)
    p = Path(tempfile.mkdtemp(prefix='run-', dir=base))
    save(p / 'state.json', {'schema': 1, 'phase': 'created'})
    return p

def save(path, value):
    path = Path(path)
    private_dir(path.parent)
    require(not path.is_symlink(), 'Refusing a symlink state file.')
    fd, name = tempfile.mkstemp(prefix='.write-', dir=path.parent)
    try:
        with os.fdopen(fd, 'w') as out:
            json.dump(value, out, indent=2); out.write('\n'); out.flush(); os.fsync(out.fileno())
        os.replace(name, path)
        fd = os.open(path.parent, os.O_RDONLY)
        try: os.fsync(fd)
        finally: os.close(fd)
    finally:
        Path(name).unlink(missing_ok=True)

def load(path):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(fd) as source:
        s = os.fstat(source.fileno())
        require(stat.S_ISREG(s.st_mode) and s.st_uid == os.getuid() and not s.st_mode & 0o077
                and s.st_size <= 4 * 1024 * 1024, 'Invalid private state file.')
        return json.load(source)

@contextlib.contextmanager
def lock(state):
    fd = os.open(state / 'lock', os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    try:
        try: fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError: raise Stop('Another installer is using this session.') from None
        yield
    finally: os.close(fd)

def session(state, fresh=False):
    import re, time
    s = load(state / 'session.json')
    require(s.get('schema') == 1 and re.fullmatch(r'T84[01]0P[A-Z0-9]{8,20}', s.get('station_sn', '')),
            'Unsupported camera identity.')
    # Stock 2.3.2.4 or 2.3.2.6; a recovery record names the base it came from.
    require(s.get('firmware') in ('2.3.2.4', '2.3.2.6') and s.get('recovery_base') in (None, '2.3.2.4') and
            s.get('cloud_domain') in DOMAINS, 'Unsupported firmware or cloud region.')
    for key in ('p2p_did', 'app_conn', 'account_id', 'dsk_key'):
        require(isinstance(s.get(key), str) and 0 < len(s[key]) < 4096, 'Incomplete camera session.')
    if fresh:
        require(type(s.get('dsk_expiration')) is int and s['dsk_expiration'] > time.time() + 120,
                'Camera key expired; sign in again before connecting.')
    return s

def firmware_target(state):
    """Build/verify identity; SSH migration records cannot authorize cloud/BLE."""
    if (state/'session.json').exists():
        require(not (state/'rooted-target.json').exists(),'Ambiguous firmware identity.')
        return session(state)
    import re
    s=load(state/'rooted-target.json');r=load(state/'root-update.json')
    require(s.get('schema')==1 and s.get('transport')=='pinned-ssh' and
            re.fullmatch(r'T84[01]0P[A-Z0-9]{8,20}',s.get('station_sn','')),
            'Invalid rooted-camera identity.')
    require(s.get('firmware')=='2.3.2.4' and s.get('cloud_domain') in DOMAINS,
            'Unsupported rooted-camera base or cloud region.')
    require(hashlib.sha256(s['station_sn'].encode()).hexdigest()==r.get('identity_sha256'),
            'Rooted identity does not match update target.')
    key=state/'ssh_key'
    require(key.is_file() and not key.is_symlink() and not key.stat().st_mode&0o077 and
            sha(key)==s.get('ssh_key_sha256'),'Migration SSH identity changed.')
    return s

def ipv4(value):
    try: ip = ipaddress.IPv4Address(value)
    except (ValueError, TypeError): raise Stop('Expected a private LAN IPv4 address.') from None
    require(any(ip in ipaddress.IPv4Network(n) for n in ('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16')),
            'Camera and installer must use private LAN IPv4 addresses.')
    return str(ip)

def sha(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''): h.update(block)
    return h.hexdigest()

class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs): return None

def download(url, dest, expected, size=None):
    dest = Path(dest)
    if dest.exists():
        require(sha(dest) == expected and (size is None or dest.stat().st_size == size), 'Cached download hash mismatch.')
        return dest
    u = urllib.parse.urlsplit(url)
    require(u.scheme == 'https' and u.hostname in {'cdn-eu-public.eufylife.com','ziglang.org',
            'matt.ucc.asn.au','dropbear.nl','raw.githubusercontent.com','chrony-project.org'} and not u.username and not u.password, 'Unapproved download origin.')
    temp = dest.with_suffix(dest.suffix + '.part')
    require(not temp.exists(), 'An incomplete download exists; inspect/remove the .part file and retry.')
    limit = size if size is not None else 128 * 1024 * 1024
    try:
        with urllib.request.build_opener(NoRedirect()).open(url, timeout=45) as response, temp.open('xb') as out:
            count = 0
            while block := response.read(1024 * 1024):
                count += len(block); require(count <= limit, 'Download exceeded its expected length.'); out.write(block)
            out.flush(); os.fsync(out.fileno())
        require((size is None or count == size) and sha(temp) == expected, 'Download checksum or length mismatch.')
        temp.replace(dest)
    except Exception:
        temp.unlink(missing_ok=True)
        raise
    return dest

def run(args, *, cwd=None, env=None, timeout=300, input=None, umask=-1):
    try:
        return subprocess.run([str(x) for x in args], cwd=cwd, env=env, input=input,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout, check=True, umask=umask).stdout
    except subprocess.CalledProcessError as e:
        raise Stop(f'{Path(str(args[0])).name} failed (exit {e.returncode}); raw output withheld to protect credentials.') from None
    except subprocess.TimeoutExpired:
        raise Stop(f'{Path(str(args[0])).name} timed out.') from None
