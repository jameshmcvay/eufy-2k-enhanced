"""Local installation checkpoints, not a claim that a camera is reachable."""
import hashlib
import json
import shlex
import time
from pathlib import Path
from common import load, session, camera_label, sha


PHASES={
    'created':('Preparation',''),
    'firmware_dispatch_pending':('Update outcome not verified','Resume verification of the recorded attempt; never replay the flash automatically.'),
    'files_transferred_reboot_unverified':('Files transferred; startup not verified','Resume to verify firmware and startup. Do not repeat the flash.'),
    'installed_stock':('Firmware installed; streaming setup pending','Resume to configure streaming. Pair the camera with Apple Home when prompted.'),
    'streaming_trial_prepared':('Streaming setup interrupted','Resume streaming setup from its saved checkpoint; firmware will not be resent.'),
    'trial_reboot_requested':('Streaming startup check pending','Resume to verify the streaming boot and finish setup.'),
    'awaiting_playback':('Streaming checks passed','Resume to finish streaming confirmation and the selected playback checks.'),
    'streaming_confirmation_prepared':('Streaming confirmation interrupted','Resume to finish confirmation from the saved checkpoint.'),
    'normal_reboot_test_requested':('Final startup check pending','Resume to verify the normal boot and complete installation.'),
    'confirmed':('Installation complete','Use enrolled-camera configuration commands. No new installation is needed.'),
    'stock_streaming':('Stock streaming selected','SSH recovery is retained. Resume installation only if you want to enable custom streaming again.'),
}

def describe(state,config_dir=None):
    state=Path(state)
    command=['./eufyctl']
    if config_dir is not None and Path(config_dir).absolute()!=Path.home()/'.config/eufyctl':
        command+=['--config-dir',str(Path(config_dir).absolute())]
    command+=['install','--state',str(state.absolute())]
    result={'phase':load(state/'state.json').get('phase','unknown'),
            'camera_contacted':False,'reachability_checked':False,'resume_command':shlex.join(command)}
    result['summary']=PHASES.get(result['phase'],('Unknown checkpoint',''))[0]
    if not (state/'session.json').exists():
        return {**result,'next':'Sign in and select the intended camera.'}
    target=session(state)
    result['camera']={'model':target['station_sn'][:6],'description':camera_label(target)}
    result['cloud_login_refresh_needed']=target.get('dsk_expiration',0)<time.time()+600
    network=load(state/'network.json') if (state/'network.json').exists() else None
    if network:result['camera']['host']=network['camera_ip']
    build=load(state/'build.json') if (state/'build.json').exists() else None
    candidate_ok=False
    if build:
        from build_sources import current
        sources_current=current(build)
        image=Path(build['image'])
        candidate_ok=(build.get('control_version')==2 and build.get('recovery_version')==1 and
                      build.get('persistent_isolation_available') is False and
                      build.get('target_id_sha256')==hashlib.sha256(target['station_sn'].encode()).hexdigest() and
                      network is not None and build.get('server_url')==network.get('server_url') and
                      build.get('restore_domain')==target['cloud_domain'] and
                      build.get('reproducible') is True and build.get('reextraction_verified') is True and
                      build.get('profile_enabled_by_default') is False and
                      sources_current and image.is_file() and sha(image)==build['sha256'])
        result['candidate']={'built':True,'recovery_checks_pass':candidate_ok,
                             'sources_current':sources_current,
                             'release_validation_complete':False,'sha256':build['sha256']}
    else:result['candidate']={'built':False,'recovery_checks_pass':False}
    domain=load(state/'domain.json') if (state/'domain.json').exists() else {}
    result['server_restoration']={k:domain.get(k,False) for k in
                                 ('restoration_required','restoration_acknowledged','persistence_verified')}
    fresh_probe=False
    if (state/'probe.json').exists() and network:
        probe=load(state/'probe.json')
        binding=hashlib.sha256(json.dumps({'serial':target['station_sn'],'network':network},sort_keys=True).encode()).hexdigest()
        fresh_probe=(probe.get('binding')==binding and probe.get('time',0)>time.time()-3600 and
                     probe.get('firmware_served') is False)
        result['probe']={'observed':True,'fresh_for_current_target':fresh_probe,
                         'firmware_served':probe.get('firmware_served')}
    else:result['probe']={'observed':False,'fresh_for_current_target':False}
    attempted=(state/'install-attempt.json').exists()
    result['flash_attempt_recorded']=attempted
    if attempted:
        result['next']='Resume verification of the recorded attempt; never replay the flash automatically.'
        if result['phase'] in PHASES and PHASES[result['phase']][1]:
            result['next']=PHASES[result['phase']][1]
    elif result['phase']=='confirmed':result['next']=PHASES['confirmed'][1]
    elif domain.get('restoration_required'):
        result['next']='Restore the original server address before any further probe or installation.'
    elif result['cloud_login_refresh_needed']:
        result['next']='Refresh the owner login before camera operations; offline builds remain available.'
    elif not network:result['next']='Configure local addresses for the selected camera.'
    elif not candidate_ok:result['next']='Build the current recovery candidate offline.'
    elif not fresh_probe:result['next']='Run a fresh no-firmware probe for this camera and restore its server address.'
    else:result['next']='Resume the attended installer for physical readiness checks and camera confirmation.'
    return result
