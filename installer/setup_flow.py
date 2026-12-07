"""eufyctl setup: the recommended settings, in the order they depend on each other.

RTSP timing first (one trial boot, then kept), then plain MP4, HEVC and the 20 fps
profile, which need it; HomeKit 1080p with RTSP and SD at 2K and 2000 kbps; Talk;
Eufy's cloud off once Home has paired the camera; one restart; ONVIF once streaming is confirmed; a closing RTSP check. Each step is
the ordinary eufyctl command, with its own checks, and is skipped when already set.
"""
import json
import subprocess
import sys
import time
from common import HERE, Stop, require
import guide


def cli(config_dir, *args):
    command = [sys.executable, str(HERE / 'eufyctl.py')]
    if config_dir:
        command += ['--config-dir', str(config_dir)]
    return subprocess.run(command + [str(a) for a in args], capture_output=True, text=True, timeout=1200)


def last_line(result):
    lines = [l for l in (result.stdout + '\n' + result.stderr).splitlines() if l.strip()]
    return lines[-1] if lines else 'no output'


def read(config_dir, *args):
    result = cli(config_dir, *args, '--json')
    require(result.returncode == 0, 'Could not read ' + args[0] + ' from the camera: ' + last_line(result))
    return json.loads(result.stdout)


def trial_ready(timing):
    """What timing persist needs: a confirmed start on a verified, anchored RTSP timing trial."""
    return (timing.get('streaming_confirmed') is True and timing.get('running_mode') == 'rtsp' and
            timing.get('runtime_verified') is True and timing.get('correction_state') == 'anchored' and
            timing.get('pending_next_boot') == 'off')


def wait_for_trial(config_dir, camera, seconds=300, clock=time.monotonic, sleep=time.sleep):
    end = clock() + seconds
    while clock() < end:
        if trial_ready(read(config_dir, 'timing', camera)):
            return True
        sleep(10)
    return False


def wait_for_start(config_dir, camera, seconds=300, clock=time.monotonic, sleep=time.sleep):
    """A restart is verified when it begins; the new settings count once start-up is confirmed."""
    end = clock() + seconds
    while clock() < end:
        status = read(config_dir, 'status', camera)
        if (status['quality']['streaming_profile'].get('boot_status') == 'confirmed'
                and status['codec'].get('boot_selected') == 'h265'):
            return True
        sleep(10)
    return False


def wanted(config_dir, camera):
    """Each recommended setting and whether the camera already has it."""
    status = read(config_dir, 'status', camera)
    timing = read(config_dir, 'timing', camera)
    talk = read(config_dir, 'talk', camera)
    recording, quality = status['recording'], status['quality']
    encoder = quality.get('rtsp_sd_encoder') or []
    return {
        'timing': timing.get('configured_mode') == 'rtsp',
        'trial': trial_ready(timing),
        'plain': (recording.get('configured'), recording.get('clips_configured'), recording.get('retention_configured')) == ('plain', 'events', 'oldest'),
        'hevc': status['codec'].get('configured') == 'h265',
        'steady20': quality['streaming_profile'].get('configured') == 'steady20',
        'balanced': quality.get('configured') == 'balanced',
        '2k': len(encoder) == 4 and encoder[0] == 2304 and encoder[3] == 2000,
        'talk': talk.get('saved') == 'on',
        'onvif': status['onvif'].get('persistent') is True,
        # An image without the setting has nothing to change.
        'cloud': status.get('cloud_version') != '1' or status.get('cloud_disabled') == 'yes',
    }


def home_paired(config_dir, camera):
    """Whether Home has paired the camera (bind type bit 1), or None when unreadable."""
    result = cli(config_dir, 'pairing', camera, 'status', '--json')
    if result.returncode != 0:
        return None
    bind = (json.loads(result.stdout).get('running') or {}).get('bind_type')
    return None if bind is None else bool(bind & 2)


def cloud_held(paired, camera):
    if paired is None:
        return ("Eufy's cloud left on: could not read whether the camera is paired with Home.\n"
                '  Once it is, turn the cloud off with ./eufyctl cloud ' + camera + ' disable --apply')
    return ("Eufy's cloud left on: the camera is not paired with Home yet, and pairing through\n"
            '  the Eufy app needs it. Once paired, run ./eufyctl setup ' + camera + ' --apply again.')


STEPS = [
    ('plain', 'Plain MP4 recording, motion clips only, oldest deleted first',
     ('recording', '{camera}', 'plain', '--clips', 'events', '--retention', 'oldest')),
    ('hevc', 'HEVC for RTSP and SD', ('codec', '{camera}', 'h265')),
    ('steady20', 'The tested 20 fps profile', ('profile', '{camera}', 'steady20')),
    ('balanced', 'HomeKit at 1080p', ('quality', '{camera}', 'balanced')),
    ('2k', 'RTSP and SD at 2K (2304×1296), 2000 kbps', ('resolution', '{camera}', '2k', '--bitrate', '2000')),
    ('talk', 'Talk in the Home app', ('talk', '{camera}', 'on')),
    ('cloud', "Eufy's cloud lookups off", ('cloud', '{camera}', 'disable')),
]


def apply(config_dir, camera, words, label):
    result = cli(config_dir, *[w.format(camera=camera) for w in words], '--apply')
    require(result.returncode == 0, label + ' was refused: ' + last_line(result))
    (guide.status if guide.quiet() else guide.done)(label + (' ✓' if guide.quiet() else ''))


def restart(config_dir, camera, why):
    guide.step(why)
    result = cli(config_dir, 'reboot', camera, '--apply')
    require('"new_boot_verified": true' in result.stdout,
            'The restart could not be confirmed. Check ./eufyctl status ' + camera + ' before going on.')


def setup(args):
    config_dir, camera = getattr(args, 'config_dir', None), args.camera
    have = wanted(config_dir, camera)
    paired = home_paired(config_dir, camera)
    held = None
    if not have['cloud'] and not paired:
        # Turning the cloud off first would stop the Eufy app from pairing the camera with Home.
        have['cloud'], held = True, cloud_held(paired, camera)
    # An unpaired camera runs Eufy's own streaming, so the profile's steps cannot confirm.
    require(paired is not False or all(have[key] for key in have if key not in ('cloud', 'trial')),
            'This camera is not paired with Home yet, and the recommended settings need it.\n'
            '  Add it in the Home app first, through the Eufy app or with direct pairing\n'
            '  (./eufyctl pairing ' + camera + ' direct --apply, and the reboot it asks for, then\n'
            '  add it in Home with the code on the camera). Then run ./eufyctl setup ' + camera + ' --apply\n'
            '  again. Nothing was changed.')
    todo = ['RTSP timing kept for every start'] if not have['timing'] else []
    todo += [label for key, label, _ in STEPS if not have[key]]
    todo += ['ONVIF for recorder apps'] if not have['onvif'] else []
    if not todo:
        guide.done('Everything recommended is already set.')
    else:
        if not (guide.active() and args.apply):
            # The installer has already said what these are.
            guide.note('Recommended settings for ' + camera + ':\n' + '\n'.join('  · ' + t for t in todo))
        if args.apply:
            finish(config_dir, camera, have)
        else:
            guide.note('\nAdd --apply to set them. It takes a few minutes and restarts the camera once or twice.')
    if held:
        guide.note(held)


def finish(config_dir, camera, have):
    if not have['timing']:
        if not have['trial']:
            apply(config_dir, camera, ('timing', '{camera}', 'rtsp'), 'RTSP timing trial saved for the next start')
            restart(config_dir, camera, 'Restarting once to try the timing…')
        guide.step('Waiting for the timing trial to settle…')
        require(wait_for_trial(config_dir, camera), 'The timing trial did not settle; nothing else was changed.')
        apply(config_dir, camera, ('timing', '{camera}', 'persist'), 'RTSP timing kept for every start')
    changed = False
    for key, label, words in STEPS:
        if not have[key]:
            apply(config_dir, camera, words, label)
            changed = True
    if changed:
        restart(config_dir, camera, 'Restarting to start with the new settings…')
        require(wait_for_start(config_dir, camera),
                'The camera did not start with the new settings; check ./eufyctl status ' + camera + '.')
        (guide.status if guide.quiet() else guide.done)('Started with the new settings.')
    if not have['onvif']:
        apply(config_dir, camera, ('onvif', '{camera}', 'enable'), 'ONVIF on for recorder apps')
    result = cli(config_dir, 'check', camera, '--seconds', '30')
    require(result.returncode == 0 and 'passed' in result.stdout, 'The closing RTSP check did not pass: ' + last_line(result))
    guide.done('Recommended settings on; RTSP video and sound checked.' if guide.quiet() else 'RTSP video and sound checked.')
