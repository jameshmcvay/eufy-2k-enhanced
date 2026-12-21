"""Concise read-only CLI views. Structured output remains available with --json."""
import time

def talk_needs_plain(camera,recording):
    if recording=='native':
        return ('Talk runs only with plain MP4 recording. This camera records natively, so Talk stays off whatever is saved. '
                f'Switch with: ./eufyctl recording {camera} plain --apply')
    return f'Talk runs only with plain MP4 recording, and the saved recording format could not be read: ./eufyctl recording {camera}'

def ago(seconds):
    if seconds<120:return f'{seconds} s'
    if seconds<7200:return f'{seconds//60} min'
    return f'{seconds//3600} h'


def render(command,result):
    def enabled(value):
        return 'enabled' if value is True else ('disabled' if value is False else 'unknown')
    if command=='clock':
        offset=result['offset_from_host_seconds'];service=result['local_time_service']
        low,high=offset['minimum'],offset['maximum']
        lines=[result['camera']+' — camera clock',
               f'Offset from this computer: {low:+.3f} to {high:+.3f} seconds',
               'LAN time source: '+(service.get('configured_server') or 'Not configured')]
        if result['within_five_seconds_of_host']:
            lines.append('Current clock agrees within five seconds.')
        elif high < -5 or low > 5:
            lines.append('Clock is behind this computer.' if high < -5 else 'Clock is ahead of this computer.')
            lines.append('ONVIF authentication and event timestamps may be affected.')
        else:
            lines.append('Measurement uncertainty is too large to confirm clock accuracy.')
        if service.get('daemon_reports_synchronized'):
            lines.append('LAN synchronization: reported by the time service.')
            if not service.get('within_half_second_of_source_estimate'):
                lines.append('The estimated correction is not yet within half a second.')
        else:
            lines.append('LAN synchronization: not verified.')
        if service.get('configured_server'):
            lines.append('Configured timekeeping runs only during camera-side local-only isolation.')
        else:
            lines.append('Test a LAN source: ./eufyctl clock '+result['camera']+' probe --server LAN_IP')
        return '\n'.join(lines+['Accuracy after power loss is not verified by this check.'])
    if command=='rtsp':
        lines=[result['camera']+' — RTSP '+enabled(result.get('enabled')),
               'Authentication: '+enabled(result.get('authentication')),
               'Stream URL: '+result['url']]
        if result.get('credentials_revealed') and result.get('authentication'):
            lines+=['Username: '+result['username'],'Password: '+result['password']]
        elif result.get('authentication'):
            lines+=['Show credentials: ./eufyctl rtsp '+result['camera']+' --reveal']
        return '\n'.join(lines+['Saved settings; stream playback has not been checked.'])
    if command=='motion':
        saved=result.get('saved',{});runtime=result.get('runtime',{})
        lines=[result['camera']+' — motion detection',
               'Saved: '+enabled(saved.get('enabled')),
               'Running: '+enabled(runtime.get('enabled')),
               'Basic detector running: '+enabled(runtime.get('basic_detector_enabled')),
               'Camera AI detector running: '+enabled(runtime.get('ai_detector_enabled'))]
        if not result.get('saved_matches_runtime'):lines.append('Saved and running settings differ; a normal reboot applies saved settings.')
        if result.get('unfinished_transaction'):lines.append('An unfinished settings change needs recovery: ./eufyctl motion '+result['camera']+' recover --apply')
        return '\n'.join(lines+['HomeKit recording needs camera motion detection enabled.'])
    if command=='osd':
        names={'timestamp':'Timestamp','timestamp-and-logo':'Timestamp and Eufy logo','off':'Off',None:'Unknown'}
        lines=[result['camera']+' — timestamp overlay','Saved: '+names[result.get('saved')]]
        if result.get('backup_copy')!=result.get('saved'):lines.append('Backup copy: '+names[result.get('backup_copy')])
        lines.append('Running: '+names[result.get('running')])
        if not result.get('runtime_verified'):lines.append('The running mode could not be read from this vendor program.')
        elif not result.get('saved_matches_runtime'):lines.append('Saved and running settings differ; a normal reboot applies the saved setting.')
        if result.get('unfinished_transaction'):lines.append('An unfinished settings change needs recovery: ./eufyctl osd '+result['camera']+' recover --apply')
        return '\n'.join(lines+['Pairing or removing HomeKit, and a factory reset, overwrite this setting.'])
    if command=='resolution':
        lines=[result['camera']+' — RTSP and SD resolution']
        if not result.get('supported'):lines.append('This firmware has no resolution setting; update the camera to use it.')
        saved=result['saved']
        lines.append('Saved: '+('1080p' if saved=='1080p' else 'Unreadable; start-up is refused until it is set again' if saved=='invalid'
                                else '2K (2304×1296) at %d kbps'%int(saved[3:])))
        now=result.get('running')
        lines.append('Running: '+('%d×%d at %d kbps'%(now['width'],now['height'],now['kbps']) if now else 'unknown'))
        if saved.startswith('2k') and result.get('homekit_quality')!='balanced':
            lines.append('2K needs HomeKit at 1080p, so start-up runs 1080p: ./eufyctl quality '+result['camera']+' balanced --apply')
        elif not result.get('saved_matches_runtime'):lines.append('Saved and running settings differ; a normal reboot applies the saved setting.')
        lines.append('HomeKit has its own setting: ./eufyctl quality '+result['camera']+'. 2K here needs HomeKit at 1080p.')
        return '\n'.join(lines)
    if command=='talk':
        names={'on':'On','off':'Off','invalid':'Unreadable; start-up is refused until Talk is set on or off again'}
        lines=[result['camera']+' — HomeKit Talk']
        if not result.get('supported'):lines.append('This firmware has no Talk setting; update the camera to use it.')
        lines.append('Saved: '+names[result['saved']])
        lines.append('Running: '+{'on':'On','off':'Off','unknown':'Unknown'}.get(result['running'],result['running'].capitalize()))
        counters=result.get('counters') or {}
        if counters.get('payloads'):
            lines.append(f"This boot: {counters['payloads']} audio packets from Home, {counters.get('played',0)} played, "
                         f"{counters.get('errors',0)} decoder errors.")
        if result.get('trial_armed'):lines.append('A one-boot Talk trial is armed for the next start-up.')
        if result['saved']=='on' and result.get('recording')!='plain':
            lines.append(talk_needs_plain(result['camera'],result.get('recording')))
        elif not result.get('saved_matches_runtime'):lines.append('Saved and running settings differ; a normal reboot applies the saved setting.')
        return '\n'.join(lines)
    if command=='pairing':
        names={'direct':'Direct: Home pairs with the code on the camera','eufy':"Through the Eufy app (Eufy's own check)",
               'invalid':"Unreadable, so Eufy's own check applies; set it to direct or eufy again"}
        lines=[result['camera']+' — pairing with Home']
        if not result.get('supported'):lines.append('This firmware has no pairing setting; update the camera to use it.')
        lines.append('Saved: '+names[result['saved']])
        now=result.get('running')
        lines.append('Running: '+(names[now['mode']] if now else 'unknown'))
        if now:lines.append('Camera: '+now['bound']+("; the Eufy app's HomeKit window is open" if now.get('eufy_window_open') else ''))
        if not result.get('saved_matches_runtime'):lines.append('Saved and running settings differ; a normal reboot applies the saved setting.')
        return '\n'.join(lines)
    if command=='recording':
        labels={'native':'Native Eufy recording','plain':'MP4 (unencrypted)',
                'native-and-plain':'Native Eufy recording + MP4'}
        states={'native-managed':'Managed by Eufy','unavailable':'Status unavailable',
                'starting':'Starting','running':'Running','stopping':'Stopping',
                'stopped':'Stopped','failed':'Failed','waiting':'Waiting for startup or storage',
                'stalled':'Storage worker is not responding','waiting-storage':'Waiting for writable storage',
                'inconsistent':'Needs inspection'}
        lines=[result['camera']+' — SD recording',
               'Format: '+labels[result['format']],
               'Card: '+('Mounted' if result['card_mounted'] else 'Not mounted'),
               'Recorder: '+states[result['recorder']]]
        if result.get('configured'):lines.append('Saved format: '+labels[result['configured']])
        if 'retention_configured' in result:
            retention={'off':'Stop when full','oldest':'Delete oldest managed MP4 segments'}
            lines.append('Saved MP4 retention: '+retention[result['retention_configured']])
            lines.append('Running MP4 retention: '+retention[result['retention_running']])
        if result.get('clips_supported') and (result.get('configured')=='plain' or result.get('clips_running')):
            clips={'continuous':'All the time (video/continue)','events':'Only around motion (Camera00)',None:'Not running'}
            lines.append('Saved clips: '+clips[result.get('clips_configured','continuous')])
            lines.append('Running clips: '+clips[result.get('clips_running')])
        motion=result.get('motion')
        if motion and result.get('clips_running')=='events':
            if motion['source']!='readable':lines.append('Motion: not readable by the recorder')
            elif 'last_epoch_s' in motion:
                lines.append('Last motion: %s (%s ago); %d motion frames since startup'%(
                    time.strftime('%H:%M:%S',time.localtime(motion['last_epoch_s'])),
                    ago(motion['seconds_ago']),motion['frames']))
            else:lines.append('Last motion: none since startup')
        if result.get('fallback'):lines.append('Previous recording startup failed; normal recording selected for this boot.')
        if result['temporary_trial']:lines.append('Temporary trial; the next normal boot restores native recording.')
        if result['recorder']=='failed':lines.append('Recording has stopped. Streaming may still be available.')
        if result.get('native_recording_block_verified') is False:lines.append('Native recording may still be enabled.')
        if result.get('audio_clock_steps'):
            lines.append('Audio clock steps since startup: %d (normal, about every 36 minutes).'%result['audio_clock_steps'])
        if result.get('recording_interruptions_reported'):
            lines.append('Recording interruptions reported since startup; inspect details with --json.')
        return '\n'.join(lines)
    if command=='profile':
        next_rate=result['next_boot_frame_rate']
        lines=[result['camera']+' — streaming profile',
               'Saved: '+result['configured'],
               'Boot selection: '+result['boot_selected'],
               'Startup: '+result['boot_status'],
               'Next boot: '+(str(next_rate)+' fps target' if next_rate is not None else {'startup-fallback':'startup fallback retained','streaming-disabled':'custom streaming disabled','diagnostic-override':'diagnostic override pending'}.get(result.get('next_boot_reason'),'rate undetermined'))]
        if not result['supported']:lines.append('Requires firmware with persistent profile support.')
        if result['configured']=='steady20' and not result['compatible_settings']:
            lines.append('Inactive: requires plain MP4, HEVC and saved RTSP timing.')
        if result['unconfirmed_boot']!='none':lines.append('Unconfirmed startup retained; the saved profile is not running.')
        if result['retry_available']:lines.append('Retry: ./eufyctl profile '+result['camera']+' retry --apply')
        return '\n'.join(lines)
    if command=='quality':
        def encoder(values):
            if values is None:return 'unreadable'
            width,height,fps,kbps=values
            return f'{width}×{height}, '+(f'nominal {fps} fps' if fps is not None else 'frame rate pending validation')+f', {kbps} kbps'
        def home(values):
            if values is None or result.get('homekit_bitrate')!='requested':return encoder(values)
            return encoder(values).rsplit(', ',1)[0]+', the bitrate Home asks for, up to 2000 kbps'
        lines=[result['camera']+' — video quality',
               'Saved profile: '+result['configured'],'Running profile: '+result['running'],
               'HomeKit saved profile: '+home(result['homekit_encoder']),
               'RTSP / SD next-boot profile: '+encoder(result['rtsp_sd_encoder'])]
        if result.get('running_homekit_encoder'):
            lines.append('HomeKit running selection: '+home(result['running_homekit_encoder']))
            lines.append('RTSP / SD running selection: '+encoder(result['running_rtsp_sd_encoder']))
        if result.get('streaming_profile'):
            lines.append('Saved streaming profile: '+result['streaming_profile']['configured']+'.')
        if result.get('temporary_frame_rate') and result['next_boot_frame_rate'] is not None:
            lines.append('Temporary frame rate; the next normal boot returns to '+str(result['next_boot_frame_rate'])+' fps.')
        if result['supported'] and result['configured']!=result['running']:lines.append('A normal reboot applies the saved profile.')
        if not result['supported']:lines.append('Selectable profiles are unavailable on this firmware.')
        return '\n'.join(lines+['Profile targets; actual frame pacing and playback have not been measured.'])
    if command=='timing':
        modes={'off':'Off','rtsp':'RTSP / plain MP4','video':'RTSP / plain MP4 and HomeKit'}
        corrections={'off':'Off','waiting-for-frame':'Waiting for a frame','initializing':'Starting',
                     'anchored':'Using capture timestamps','latched-off':'Disabled after a clock change',
                     'unverified':'Not verified','unknown':'Unknown'}
        lines=[result['camera']+' — capture timing',
               'Saved: '+modes.get(result.get('configured_mode','off'),'Unknown'),
               'Running: '+modes.get(result.get('running_mode'),'Unknown'),
               'Correction: '+corrections.get(result.get('correction_state'),'Unknown')]
        if result.get('running_mode')!='off':
            lines.append('Hook check: '+('Verified' if result.get('runtime_verified') else 'Not verified'))
        if result.get('pending_next_boot')!='off':
            lines.append('Next boot trial: '+modes.get(result.get('pending_next_boot'),'Unknown'))
        if result.get('persistent_boot_unconfirmed'):
            lines.append('Unconfirmed timing boot retained; persistent timing will not retry automatically.')
            lines.append('Retry a trial: ./eufyctl timing '+result['camera']+' rtsp --apply')
        if not result.get('persistent_timing_available'):
            lines.append('Retaining timing across boots requires a firmware update.')
        return '\n'.join(lines+['Playback smoothness and audio/video alignment have not been checked by this command.'])
    if command=='updater':
        saved={'yes':'disabled','no':'enabled'}.get(result.get('updater_disabled'),'unknown')
        lines=[result['camera']+' — Eufy firmware updater',
               'Saved policy: '+saved,'Running policy: '+result.get('updater_runtime','unknown')]
        if result.get('updater_pending_reboot'):lines.append('A normal reboot applies the saved policy.')
        return '\n'.join(lines)
    if command=='cloud':
        saved={'yes':'disabled','no':'enabled'}.get(result.get('cloud_disabled'),'unknown')
        lines=[result['camera']+' — Eufy cloud host names',
               'Saved policy: '+saved,'Running policy: '+result.get('cloud_runtime','unknown')]
        if result.get('cloud_version')!='1':lines.append('Changing this setting requires a firmware update.')
        if result.get('cloud_pending_reboot'):lines.append('A normal reboot applies the saved policy.')
        return '\n'.join(lines+['Covers the names built into the vendor programs; this is not a firewall.'])
    if command=='network':
        lines=[result['camera']+' — camera internet policy',
               'Saved policy: '+result.get('network_configured','unknown'),
               'Isolation state: '+result.get('network_runtime','unknown'),
               'IPv6: '+('disabled' if result.get('ipv6_disabled') is True else 'not disabled'),
               'Persistent isolation is not available; bounded trials restore access automatically.',
               'Routing rules (not an outbound traffic test):']
        return '\n'.join(lines+['  '+row for row in result.get('routing',[])])
    if command=='list':
        rows=result.get('cameras',[])
        if not rows:return 'No cameras enrolled. Start with: ./eufyctl install'
        lines=[f"{r['camera']} — {r['description']} — {r['host']}" for r in rows]
        return '\n'.join(lines+['','Saved cameras; availability has not been checked.'])
    if command=='status':
        rtsp=result.get('rtsp',{})
        boot=result.get('boot_status','unknown')
        lines=[f"{result['camera']} — {result['description']}",
               'Streaming startup: '+boot,
               'RTSP: '+('enabled' if rtsp.get('enabled') else 'disabled')+
               ('; authentication on' if rtsp.get('authentication') else '; authentication off'),
               'RTSP audio path: '+('loaded' if result.get('audio_converter_loaded')=='yes' else 'not loaded'),
               'Eufy updater: '+result.get('updater_runtime','unknown'),
               'Eufy cloud names: '+result.get('cloud_runtime','unknown'),
               'Internet policy: '+result.get('network_configured','unknown')]
        onvif=result.get('onvif')
        if onvif:
            stale=onvif.get('package_current') is False or False in (onvif.get('video_metadata_matches'),onvif.get('frame_rate_metadata_matches'))
            lines.append('ONVIF: '+(onvif.get('service','unknown') if onvif.get('persistent') else 'off')+
                         ('; package out of date, replace with: ./eufyctl onvif '+result['camera']+' refresh --apply' if stale else ''))
        if result.get('updater_pending_reboot'):lines.append('Updater setting takes effect after a reboot.')
        if result.get('cloud_pending_reboot'):lines.append('Cloud name setting takes effect after a reboot.')
        codec=result.get('codec',{})
        if codec:
            names={'h264':'H.264','h265':'HEVC (H.265)','unknown':'unknown'}
            lines.append('RTSP / MP4 boot codec: '+names.get(codec.get('boot_selected'),'unknown')+
                         '; saved: '+names.get(codec.get('configured'),'unknown'))
        quality=result.get('quality',{})
        if quality:
            sizes={'balanced':'balanced, 1080p','detail':'detail, 2304×1296'}
            lines.append('HomeKit profile: '+sizes.get(quality.get('running'),quality.get('running','unknown'))+
                         '; saved: '+sizes.get(quality.get('configured'),quality.get('configured','unknown')))
        video=result.get('resolution') or {}
        if video:
            now=video.get('running');saved=video.get('saved','unknown')
            lines.append('RTSP / SD resolution: '+('%d×%d at %d kbps'%(now['width'],now['height'],now['kbps']) if now else 'unknown')+
                         '; saved: '+('1080p' if saved=='1080p' else '2304×1296 at %s kbps'%saved[3:] if saved.startswith('2k-') else saved))
        if 'running_frame_rate' in quality:
            rate_note=''
            if quality.get('temporary_frame_rate'):
                next_rate=quality['next_boot_frame_rate']
                rate_note=('; temporary, next boot '+str(next_rate)+' fps' if next_rate is not None
                           else '; next boot rate pending validation')
            lines.append('Boot-selected frame rate: '+str(quality['running_frame_rate'])+' fps'+rate_note)
        recording=result.get('recording',{})
        if recording:
            formats={'native':'native Eufy','plain':'plain MP4','native-and-plain':'native Eufy + MP4'}
            lines.append('SD recording: '+formats.get(recording.get('format'),'unknown')+
                         '; '+recording.get('recorder','unknown')+
                         '; card '+('mounted' if recording.get('card_mounted') else 'not mounted'))
            lines.append('Saved SD format: '+formats.get(recording.get('configured'),'unknown'))
            retention={'off':'stop when full','oldest':'delete oldest managed MP4'}
            if recording.get('format')=='plain' or recording.get('configured')=='plain':
                lines.append('MP4 retention: '+retention.get(recording.get('retention_running'),'unknown')+
                             '; saved: '+retention.get(recording.get('retention_configured'),'unknown'))
            if recording.get('fallback'):lines.append('Recording startup fell back; inspect: ./eufyctl recording '+result['camera'])
            rate=recording.get('details',{}).get('capture_rate')
            if type(rate) is int and rate>0:lines.append(f'Reported microphone capture: {rate / 1000:g} kHz')
        lines+=['','Show the stream URL: ./eufyctl rtsp '+result['camera']+' --reveal --url-only',
                'This checks configuration and processes, not Home playback or measured stream quality.']
        return '\n'.join(lines)
    if command=='onvif':
        lines=[result['camera']+' — ONVIF '+result['state'],
               'Startup: '+('enabled' if result['persistent'] else 'disabled'),
               'Service: '+result['service'],
               'Device service: '+result['url'],
               'Video source token: '+result['video_source_token'],
               'Credentials: same as RTSP.',
               'Show credentials: ./eufyctl rtsp '+result['camera']+' --reveal']
        if not result['boot_hook_available']:lines.append('Update firmware to enable ONVIF startup.')
        if result['service']=='retry-backoff':
            lines.append('The service will retry automatically; startup is not yet verified.')
        if result.get('advertised_video_codec'):
            lines.append('Advertised video: '+result['advertised_video_codec'].upper())
        refresh='./eufyctl onvif '+result['camera']+' refresh'
        if result.get('package_current'):lines.append('Package: current')
        elif result.get('package_current') is False:
            lines.append('Package: older than this toolkit builds. Replace it with: '+refresh+' --apply')
        elif result['persistent']:lines.append('Package: not compared with this toolkit. Compare with: '+refresh)
        if result.get('video_metadata_matches') is False:
            lines.append('ONVIF video metadata differs from the running RTSP codec; replace the package with: '+refresh+' --apply')
        if result.get('audio_metadata_matches') is False:
            lines.append('ONVIF audio metadata differs from the running audio profile.')
        elif result.get('audio_metadata_matches') is None:
            lines.append('Audio metadata consistency is not verified.')
        if result.get('frame_rate_metadata_matches') is False:
            lines.append('ONVIF frame rate differs from the running profile; replace the package with: '+refresh+' --apply')
        return '\n'.join(lines)
    if command=='update-status':
        lines=[result['camera']+' — saved update: '+result['phase'],result['message']]
        if result.get('resume_command'):lines+=['','Command: '+result['resume_command']]
        if result.get('state'):lines+=['Private records: '+result['state']]
        return '\n'.join(lines+['','Saved records only; the camera was not contacted.'])
    if command=='install-status':
        lines=[result.get('camera',{}).get('description','Camera not selected')+' — '+result['summary'],result['next']]
        if result.get('server_restoration',{}).get('restoration_required'):
            lines.append('Original server address restoration is still pending.')
        if result['phase'] not in ('confirmed','stock_streaming'):
            lines+=['','Resume: '+result['resume_command']]
        return '\n'.join(lines+['','Saved records only; the camera was not contacted.'])
    if command=='check':
        r=result.get('rtsp') or {}
        lines=[f"{result['camera']} — RTSP check: "+('passed' if result.get('passed') is True else 'FAILED')]
        if r.get('video_codec'):
            gaps=(r.get('frame_timing') or {}).get('gaps_over_80ms')
            lines.append(f"Video: {r['video_codec'].upper()} {r.get('video_width')}×{r.get('video_height')}, "
                         f"{r.get('video_frames')} frames, gaps over 80 ms: {gaps}, stalls: {r.get('video_stall_seconds')} s")
            lines.append(f"Audio: {r.get('audio_rate')} Hz, peak {r.get('audio_peak_db')} dB, mean {r.get('audio_mean_db')} dB, stalls: {r.get('audio_stall_seconds')} s")
            lines.append(f"Errors: decoder {r.get('decoder_errors')}, timestamp {r.get('timestamp_errors')}, network {r.get('network_errors')}")
        for reason in result.get('failure_reasons') or []:
            lines.append('Problem: '+str(result.get('audio_level_problem') if reason=='audio-level' else reason))
        return '\n'.join(lines+['Nothing was saved and Home playback was not checked. Full detail: --json'])
    if command=='quality-change':
        w,h=result['homekit_encoder'][:2];name=f"HomeKit quality '{result['action']}' ({w}×{h})"
        if result.get('camera_changes'):
            text=f"Saved {name}. Apply with: ./eufyctl reboot {result['camera']} --apply"
            if result['action']=='balanced' and result.get('rtsp_resolution')=='1080p':
                text+=f"\nRTSP and SD can run 2K with this: ./eufyctl resolution {result['camera']} 2k --apply"
            return text
        return f"Select {name} for the next reboot. Add --apply to save."
    if command=='motion-change':
        cam=result['camera']
        if result['action']=='recover':
            if result.get('original_settings_restored'):return 'Interrupted motion change undone; the original settings are back.'
            if result.get('transaction_lock_cleared'):return 'Interrupted motion change cleared; the saved settings were already the originals.'
            if result.get('unfinished_transaction') is False:return 'No interrupted motion change to recover.'
            return 'Recover an interrupted motion change. Add --apply to run it.'
        state='enabled' if result['action']=='enable' else 'disabled'
        if result.get('already_saved'):return f'Motion detection is already saved as {state}.'
        if result.get('camera_changes'):
            lines=[f'Motion detection {state} and read back. It takes effect after: ./eufyctl reboot {cam} --apply']
        else:lines=[('Enable' if state=='enabled' else 'Disable')+' motion detection from the next reboot. Add --apply to save.']
        if result.get('warning'):lines.append(result['warning'])
        return '\n'.join(lines)
    if command=='osd-change':
        cam=result['camera']
        if result['action']=='recover':
            if result.get('original_settings_restored'):return 'Interrupted overlay change undone; the original settings are back.'
            if result.get('transaction_lock_cleared'):return 'Interrupted overlay change cleared; the saved settings were already the originals.'
            return 'Recover an interrupted overlay change. Add --apply to run it.'
        state={'timestamp':'on','timestamp-and-logo':'on with the Eufy logo','off':'off'}[result['overlay']]
        if result.get('already_saved'):return f'The timestamp overlay is already saved as {state}.'
        if result.get('camera_changes'):return f'Timestamp overlay saved as {state} and read back. It takes effect after: ./eufyctl reboot {cam} --apply'
        return f'Turn the timestamp overlay {state} from the next reboot. Add --apply to save.'
    if command=='resolution-change':
        cam=result['camera'];label='1080p' if result['resolution']=='1080p' else '2K (2304×1296) at %d kbps'%result['kbps']
        if result.get('already_saved'):return f'RTSP and SD are already saved at {label}.'
        if result.get('camera_changes'):
            text=(f'RTSP and SD saved at {label} and read back. It takes effect after: ./eufyctl reboot {cam} --apply\n'
                  f'With ONVIF on, run ./eufyctl onvif {cam} refresh --apply once so it advertises the new size.')
            if result['resolution']=='1080p' and result.get('homekit_quality')=='balanced':
                text+=f'\nHomeKit can run 2K with this: ./eufyctl quality {cam} detail --apply'
            return text
        return f'Run RTSP and SD recording at {label} from the next reboot. Add --apply to save.'
    if command=='talk-change':
        cam=result['camera'];state=result['talk']
        if result.get('needs_plain_recording'):
            warning=talk_needs_plain(cam,result.get('recording'))
            if result.get('already_saved'):return 'HomeKit Talk is already saved as on.\n'+warning
            if result.get('camera_changes'):return 'HomeKit Talk saved as on and read back.\n'+warning
            return 'Save HomeKit Talk as on. Add --apply to save.\n'+warning
        if result.get('already_saved'):return f'HomeKit Talk is already saved as {state}.'
        if result.get('camera_changes'):
            return (f'HomeKit Talk saved as {state} and read back. It takes effect after: ./eufyctl reboot {cam} --apply\n'
                    'Home is told about the change at that start-up; reopen the Home app if Talk does not '+('appear.' if state=='on' else 'go.'))
        return f'Turn HomeKit Talk {state} from the next reboot. Add --apply to save.'
    if command=='pairing-change':
        cam=result['camera'];direct=result['pairing']=='direct'
        label='direct' if direct else 'through the Eufy app'
        if result.get('already_saved'):
            if result.get('reboot_required'):
                return f'Pairing with Home is saved as {label}, but the camera still runs the other mode. It takes effect after: ./eufyctl reboot {cam} --apply'
            if result.get('runtime_verified') is False:
                return f'Pairing with Home is saved as {label}. What the camera runs could not be read; check again with: ./eufyctl pairing {cam}'
            return f'Pairing with Home is already saved as {label}, and running.'
        if result.get('camera_changes'):
            return (f'Pairing with Home saved as {label} and read back. It takes effect after: ./eufyctl reboot {cam} --apply'+
                    ('\nA camera Home has already paired is not affected; this matters only when adding it to Home.' if direct else ''))
        return (f'Let Home pair with the code on the camera, without the Eufy app, from the next reboot. Add --apply to save.' if direct
                else "Restore Eufy's own check on pairing from the next reboot. Add --apply to save.")
    if command=='onvif-change':
        cam=result['camera'];action=result['action'];done=result.get('camera_changes')
        if action=='prepare':return f"ONVIF package built at {result['package']}. The camera was not contacted."
        if action=='trial':
            if done:return f"ONVIF ran for {result['seconds']} s at {result['url']} and has stopped. No settings or firmware changed."
            return f"Run ONVIF for {result['seconds']} s at {result['url']}. Add --apply to start."
        if action=='enable':
            return (f'ONVIF installed and started. Check it with: ./eufyctl onvif {cam}' if done
                    else 'Install ONVIF and start it at every boot. Add --apply to do it.')
        if action=='disable':
            return 'ONVIF stopped and its package removed.' if done else 'Stop ONVIF and remove its package. Add --apply to do it.'
    if command=='footage-list':
        clips=result['clips']
        lines=[f"{result['camera']} — clips on the SD card, {result['since'][:16]} to {result['until'][:16]} (camera time)"]
        if not clips:return '\n'.join(lines+['No clips in that range.'])
        lines.append(f"{'Start':<20} {'Length':>8} {'Size':>9}  {'Folder':<11} Name")
        for c in clips:
            length='recording' if c['recording'] else 'restart' if c.get('cut_by_restart') else clock(c['length_s'])
            lines.append(f"{c['start']:<20} {length:>8} {megabytes(c['size']):>9}  {c['folder']:<11} {c['name']}")
        total=sum(c['size'] for c in clips)
        lines.append(f"{len(clips)} clips, {megabytes(total)}. To download them, add get to the same command.")
        if any(c.get('cut_by_restart') for c in clips):
            lines.append('"restart": cut short by a camera restart; get shows its real length.')
        return '\n'.join(lines)
    if command=='footage-get':
        clips=result['clips']
        lines=[f"{result['camera']} — downloads in {result['output']}"]
        for c in clips:
            length=clock(c.get('duration_s')) if c.get('duration_s') else ''
            lines.append(f"{c['status']:<20} {c['name']}  {length}  {megabytes(c['size'])}")
        saved=sum(c['status']=='saved' for c in clips);there=sum(c['status']=='already downloaded' for c in clips)
        lines.append(f'{saved} saved, {there} already downloaded, {len(clips)-saved-there} not saved.')
        if result['still_recording']:lines.append('Still being written, so skipped: '+', '.join(result['still_recording']))
        if not clips and not result['still_recording']:lines.append('No clips in that range.')
        return '\n'.join(lines+['Nothing on the camera was changed.'])
    raise ValueError('Unsupported human-readable view')


def clock(seconds):
    if seconds is None:return '?'
    seconds=int(round(seconds));return f'{seconds//60}:{seconds%60:02d}'


def megabytes(size):
    return f'{size/1e6:.1f} MB'

def transfer_progress(event,fields):
    """Only meaningful, fixed milestones; detailed events stay in private logs."""
    messages={
        'command_dispatched':'Camera update check requested…',
        'target_update_request':'The selected camera contacted the update server.',
        'metadata_sent':'Firmware metadata sent.',
        'transfer_interrupted':'A transfer was interrupted; waiting for the camera to reconnect.',
        'update_request_refused':'An update request did not match the selected camera/version and was refused.',
        'key-expired':'The camera connection key has expired.',
    }
    import os
    guided=os.environ.get('EUFY_GUIDE')=='1'
    if guided:messages.update({'command_dispatched':'· The camera is checking for an update…',
                               'target_update_request':'✓ The camera asked this Mac for an update.',
                               'metadata_sent':'· Sending the firmware to the camera…'})
    if event=='payload_sent':
        size=fields.get('bytes')
        if type(size) is int and 0<size<=32*1024*1024:
            return (f'· Sent {size/(1024*1024):.2f} MiB.' if guided else f'Transferred {size/(1024*1024):.2f} MiB.')
        return 'Firmware file transferred.'
    return messages.get(event)
