"""Explicit stages for one selected camera; never replay an uncertain flash."""
import hashlib
import json
import os
from pathlib import Path
import queue
import re
import socket
import signal
import subprocess
import threading
import time
import uuid
from common import HERE, Stop, require, load, save, run, sha, session, ipv4, camera_label
from server import Server, package
import device

def binding(state):
    s=session(state);n=load(state/'network.json')
    return hashlib.sha256(json.dumps({'serial':s['station_sn'],'network':n},sort_keys=True).encode()).hexdigest()

def configured(state):
    s=session(state);n=load(state/'network.json')
    ipv4(n['camera_ip']);ipv4(n['host_ip'])
    require(n['camera_ip']!=n['host_ip'] and type(n['port']) is int and 1024<=n['port']<=65535,'Invalid listener configuration.')
    require(n['server_url']==f"http://{n['host_ip']}:{n['port']}",'Server address mismatch.')
    require(n['target_id_sha256']==hashlib.sha256(s['station_sn'].encode()).hexdigest(),'Network configuration belongs to another camera.')
    return s,n

def configure(a,state):
    s=session(state)
    require(not (state/'install-attempt.json').exists(),'Installation has already been attempted. Do not change target settings in this session.')
    old=load(state/'network.json') if (state/'network.json').exists() else {}
    camera=ipv4(a.camera_ip or old.get('camera_ip') or s['cloud_ip'])
    host=ipv4(a.host_ip or old.get('host_ip'))
    require(camera!=host and 1024<=a.port<=65535,'Invalid camera/listener addresses.')
    with socket.socket() as sock:
        try:sock.bind((host,a.port))
        except OSError:raise Stop('Listener address is not local or its port is busy.') from None
    bt=re.sub(r'[:-]','',s.get('bt_mac',''))
    expected='Cam_'+bt[-4:].lower() if re.fullmatch(r'[0-9a-fA-F]{12}',bt) else None
    name=a.ble_name or old.get('ble_name') or expected
    require(name is None or re.fullmatch(r'Cam_[0-9a-fA-F]{4}',name),'Invalid BLE advertisement name.')
    require(not expected or not name or expected.lower()==name.lower(),'BLE name differs from the selected camera Bluetooth MAC.')
    address=a.ble_uuid or old.get('ble_uuid')
    if address:
        try:address=str(uuid.UUID(address)).upper()
        except ValueError:raise Stop('Invalid Bluetooth UUID.') from None
    n={'schema':1,'camera_ip':camera,'host_ip':host,'port':a.port,'server_url':f'http://{host}:{a.port}',
       'ble_uuid':address,'ble_name':name,'ble_name_source':'cloud_bt_mac' if expected else 'owner_selected',
       'target_id_sha256':hashlib.sha256(s['station_sn'].encode()).hexdigest()}
    save(state/'network.json',n)
    print('Local addresses saved. '+('Bluetooth identity matched to your selected camera.' if expected else
          'Bluetooth identity will be checked before the connection test.'))

def helper(state,kind):
    folder=state/'helpers';folder.mkdir(exist_ok=True,mode=0o700)
    source=HERE/'assets'/f'ble_{kind}.swift';plist=HERE/'assets'/f'ble_{kind}.plist'
    binary=folder/f'ble_{kind}'
    digest=hashlib.sha256(source.read_bytes()+plist.read_bytes()).hexdigest()
    receipt=folder/f'{kind}.json'
    if binary.exists() and receipt.exists():
        r=load(receipt)
        if r['source']==digest and r['binary']==sha(binary):return binary
    run(['xcrun','swiftc','-swift-version','5','-module-cache-path',folder/'module-cache',source,'-o',binary,
         '-Xlinker','-sectcreate','-Xlinker','__TEXT','-Xlinker','__info_plist','-Xlinker',plist],timeout=180)
    save(receipt,{'source':digest,'binary':sha(binary)})
    return binary

def run_ble(args,label,restore):
    """Show the physical prompt only after the native scanner is listening."""
    process=subprocess.Popen([str(x) for x in args],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
    output=[];events=queue.Queue()
    def reader():
        for line in process.stdout:events.put(line)
        events.put(None)
    threading.Thread(target=reader,daemon=True).start()
    deadline=time.monotonic()+85;prompted=False
    try:
        while True:
            remaining=deadline-time.monotonic()
            if remaining<=0:raise subprocess.TimeoutExpired(args,85)
            try:line=events.get(timeout=min(1,remaining))
            except queue.Empty:continue
            if line is None:break
            output.append(line)
            require(sum(map(len,output))<=65536,'Unexpected Bluetooth helper output; restoration remains unverified.')
            try:event=json.loads(line)
            except ValueError:continue
            if isinstance(event,dict) and event.get('event')=='scanning' and not prompted:
                prompted=True
                from guide import say,PAD
                say('Bluetooth is listening. NOW press SYNC on '+label+' for about two seconds, then release.'+
                    (' Restoring the original server address.' if restore else ''),
                    PAD+('▸ Press SYNC again now, to set the camera back to Eufy\'s server.' if restore else
                         '▸ Press SYNC on the camera now, for about two seconds.'))
        return subprocess.CompletedProcess(args,process.wait(timeout=5),stdout=b''.join(output),stderr=b'')
    finally:
        if process.poll() is None:
            process.terminate()
            try:process.wait(timeout=15)
            except subprocess.TimeoutExpired:process.kill();process.wait()
        process.stdout.close()

def ble(state,restore=False):
    s,n=configured(state)
    require(n['ble_name'] and (n.get('ble_uuid') or n.get('ble_name_source')=='cloud_bt_mac'),
            'The selected camera needs a Bluetooth identity from the account or explicit discovery.')
    binary=helper(state,'domain')
    args=[binary,'--expected-name',n['ble_name'],'--restore-url',s['cloud_domain'],'--execute']
    if n.get('ble_uuid'):args+=['--address',n['ble_uuid']]
    if restore:args+=['--restore-only']
    else:args+=['--temporary-url',n['server_url'],'--leave-redirected']
    previous_domain=load(state/'domain.json') if (state/'domain.json').exists() else None
    # Journal before the first possible write, including interruption/failure.
    save(state/'domain.json',{'restoration_required':True,'original':s['cloud_domain'],'temporary':n['server_url'],
          'source':'authenticated account region; camera persistence independently checked after SSH bootstrap'})
    # Preserve a bounded, sanitized receipt even when the helper fails. The
    # generic runner intentionally hides stdout, which otherwise loses the
    # distinction between discovery failure and an uncertain persistent write.
    try:
        completed=run_ble(args,camera_label(s),restore)
    except subprocess.TimeoutExpired:
        save(state/('ble-restore.json' if restore else 'ble-redirect.json'),{'event':'helper_timeout','success':False})
        raise Stop('Bluetooth helper timed out; domain restoration remains required.') from None
    fields={'event','redirect_attempted','redirect_reply_received','restore_reply_received',
            'restore_gatt_write_confirmed','domain_persistence_verified','manual_restoration_required'}
    rows=[]
    for line in completed.stdout.decode(errors='replace').splitlines():
        try:row=json.loads(line)
        except ValueError:continue
        if not isinstance(row,dict):continue
        if row.get('event')=='camera_selected' and row.get('name','').lower()==n['ble_name'].lower():
            try:address=str(uuid.UUID(row.get('uuid',''))).upper()
            except (ValueError,TypeError,AttributeError):continue
            require(not n.get('ble_uuid') or n['ble_uuid']==address,'Bluetooth identity changed during the exchange.')
            n['ble_uuid']=address;save(state/'network.json',n)
        safe={k:v for k,v in row.items() if k in fields and
              (type(v) is bool or (k=='event' and isinstance(v,str) and re.fullmatch(r'[a-z_]{1,80}',v)))}
        if safe:rows.append(safe)
    result=rows[-1] if rows else {}
    save(state/('ble-restore.json' if restore else 'ble-redirect.json'),
         {'success':completed.returncode==0,'exit_code':completed.returncode,'events':rows[-30:],
          'previous_domain':previous_domain})
    # Only the helper's explicit pre-write discovery timeout can preserve a
    # previously acknowledged restoration. Unknown failures remain gated.
    if (not restore and completed.returncode==3 and result.get('event')=='discovery_timeout'
            and result.get('redirect_attempted') is False and result.get('manual_restoration_required') is False
            and not any(row.get('event')=='domain_write_requested' for row in rows)
            and (previous_domain is None or previous_domain.get('restoration_required') is False)):
        save(state/'domain.json',previous_domain if previous_domain is not None else
             {'restoration_required':False,'restoration_acknowledged':False,'persistence_verified':False,
              'original':s['cloud_domain'],'reason':'discovery_timeout_before_any_write'})
        raise Stop('Bluetooth did not find the camera. No server address was changed and no restoration is needed for this attempt. Resume this session and press SYNC only when Bluetooth says it is listening.')
    require(completed.returncode==0,'Bluetooth exchange failed: '+result.get('event','no_valid_receipt')+'. Domain restoration remains required.')
    if restore:
        require(result.get('event')=='restore_exchange_completed_verify_network' and result.get('restore_reply_received') is True and result.get('restore_gatt_write_confirmed') is True,'BLE restoration was not acknowledged; press SYNC briefly and run restore-domain.')
        save(state/'domain.json',{'restoration_required':False,'restoration_acknowledged':True,'persistence_verified':False,'original':s['cloud_domain']})
    else:require(result.get('event')=='left_redirected_restore_after_reboot_test' and result.get('redirect_reply_received') is True,'BLE redirection was not acknowledged; restore-domain before retrying.')

def discover(state):
    """Select the advertised name bound to cloud Bluetooth metadata, never RSSI."""
    target,network=configured(state)
    require(network.get('ble_name_source')=='cloud_bt_mac' and network.get('ble_name'),
            'This account did not provide a Bluetooth identity. Use scan and configure --ble-name/--ble-uuid for the intended camera.')
    binary=helper(state,'scan')
    completed=run_ble([binary,'--timeout','60','--expected-name',network['ble_name']],camera_label(target),False)
    candidates=[]
    for line in completed.stdout.splitlines():
        try:row=json.loads(line)
        except ValueError:continue
        if not isinstance(row,dict) or row.get('name','').lower()!=network['ble_name'].lower():continue
        if '8c858000-0302-41c5-b46e-cf057c562025' not in [str(x).lower() for x in row.get('services',[])]:continue
        try:address=str(uuid.UUID(row.get('camera_candidate',''))).upper()
        except (ValueError,TypeError,AttributeError):continue
        candidates.append(address)
    require(completed.returncode==0 and len(set(candidates))==1,
            'The selected camera was not discovered. Its server address was not changed. Resume this session to try discovery again.')
    network['ble_uuid']=candidates[0]
    save(state/'network.json',network)
    print('Found '+camera_label(target)+'.',flush=True)

class ProbeBluetooth:
    """Keep one BLE connection for a no-firmware probe and its restoration."""
    def __init__(self,state):
        self.state=state;self.target,self.network=configured(state)
        require(self.network.get('ble_name') and (self.network.get('ble_uuid') or self.network.get('ble_name_source')=='cloud_bt_mac'),
                'The selected camera needs a verified Bluetooth identity.')
        binary=helper(state,'domain')
        args=[str(binary),'--expected-name',self.network['ble_name'],'--restore-url',self.target['cloud_domain'],
              '--temporary-url',self.network['server_url'],'--host-controlled','--execute']
        if self.network.get('ble_uuid'):args+=['--address',self.network['ble_uuid']]
        self.previous=load(state/'domain.json') if (state/'domain.json').exists() else None
        save(state/'domain.json',{'restoration_required':True,'original':self.target['cloud_domain'],'temporary':self.network['server_url']})
        self.events=queue.Queue();self.receipts=[];self.prompted=False;self.wrote=False
        try:self.process=subprocess.Popen(args,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True)
        except OSError:
            save(state/'domain.json',self.previous or {'restoration_required':False,'persistence_verified':False,
                 'original':self.target['cloud_domain'],'reason':'helper_not_started'})
            raise Stop('Bluetooth helper could not start. No server address was changed.') from None
        def reader():
            for line in self.process.stdout:
                if len(line)>65536:continue
                try:row=json.loads(line)
                except ValueError:continue
                if isinstance(row,dict):self.events.put(row)
            self.events.put({'event':'process_exit'})
        self.reader=threading.Thread(target=reader,daemon=True);self.reader.start()
    def receive(self,timeout=1):
        try:row=self.events.get(timeout=timeout)
        except queue.Empty:return {}
        name=row.get('event')
        if name=='scanning' and not self.prompted:
            self.prompted=True
            from guide import say,PAD
            say('Bluetooth is listening. NOW press SYNC on '+camera_label(self.target)+' for about two seconds, then release.',
                PAD+'▸ Press SYNC on the camera now, for about two seconds.')
        if name=='camera_selected' and row.get('name','').lower()==self.network['ble_name'].lower():
            try:address=str(uuid.UUID(row.get('uuid',''))).upper()
            except (ValueError,TypeError,AttributeError):raise Stop('Invalid Bluetooth identity receipt.') from None
            require(not self.network.get('ble_uuid') or self.network['ble_uuid']==address,'Bluetooth identity changed during the probe.')
            self.network['ble_uuid']=address;save(self.state/'network.json',self.network)
        if name=='domain_write_requested':self.wrote=True
        fields={'redirect_attempted','redirect_reply_received','redirect_gatt_write_confirmed','restore_reply_received',
                'restore_gatt_write_confirmed','manual_restoration_required','domain_persistence_verified'}
        safe={k:v for k,v in row.items() if k in fields and type(v) is bool}
        if isinstance(name,str) and re.fullmatch('[a-z_]{1,80}',name):safe['event']=name
        if safe:
            self.receipts.append(safe)
            save(self.state/'ble-probe.json',{'events':self.receipts[-60:]})
        if (name=='restore_exchange_completed_verify_network' and row.get('restore_reply_received') is True
                and row.get('restore_gatt_write_confirmed') is True):
            save(self.state/'domain.json',{'restoration_required':False,'restoration_acknowledged':True,
                 'persistence_verified':False,'original':self.target['cloud_domain']})
        elif (not self.wrote and row.get('redirect_attempted') is False and row.get('manual_restoration_required') is False
                and not (self.previous or {}).get('restoration_required',False)):
            save(self.state/'domain.json',self.previous or {'restoration_required':False,'persistence_verified':False,
                 'original':self.target['cloud_domain'],'reason':'helper_stopped_before_write'})
        return safe
    def redirect(self):
        deadline=time.monotonic()+75
        while time.monotonic()<deadline:
            row=self.receive()
            if row.get('event')=='redirect_ready' and row.get('redirect_reply_received') is True and row.get('redirect_gatt_write_confirmed') is True:
                return
            if row.get('event') in ('process_exit','discovery_timeout','restore_exchange_completed_verify_network'):
                break
        raise Stop('The camera did not acknowledge the probe connection. Its restoration receipt is being checked.')
    def restore(self):
        if not load(self.state/'domain.json').get('restoration_required'):return
        from guide import say
        say('Restoring the original server address over the same Bluetooth connection…','· Setting the camera back to Eufy\'s update server…')
        # A camera that already let go of Bluetooth cannot answer; do not wait for it.
        if self.process.poll() is not None:
            from guide import active
            raise Stop('The camera was not set back to Eufy\'s update server yet.' if active() else
                       'Server restoration is unverified. Resume this installation session to restore it before retrying.')
        try:self.process.stdin.write('restore\n');self.process.stdin.flush()
        except (BrokenPipeError,OSError):pass
        deadline=time.monotonic()+15
        while time.monotonic()<deadline:
            row=self.receive()
            if not load(self.state/'domain.json').get('restoration_required'):
                print('Original server address acknowledged.',flush=True);return
            if row.get('event')=='process_exit':break
        from guide import active
        raise Stop('The camera was not set back to Eufy\'s update server yet.' if active() else
                   'Server restoration is unverified. Resume this installation session to restore it before retrying.')
    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:self.process.wait(timeout=15)
            except subprocess.TimeoutExpired:self.process.kill();self.process.wait()
        self.reader.join(timeout=1)
        while not self.events.empty():self.receive(timeout=0)
        self.process.stdin.close();self.process.stdout.close()

class Connection:
    def __init__(self,state):
        s,n=configured(state);session(state,fresh=True)
        self.process=subprocess.Popen(['node',str(HERE/'p2p.js'),str(state/'session.json'),n['camera_ip'],'update'],
             stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True)
        self.events=queue.Queue()
        def reader():
            for line in self.process.stdout:
                try:self.events.put(json.loads(line))
                except ValueError:pass
            self.events.put({'event':'process_exit'})
        threading.Thread(target=reader,daemon=True).start()
    def connect(self):
        deadline=time.monotonic()+50
        while time.monotonic()<deadline:
            try:r=self.events.get(timeout=1)
            except queue.Empty:continue
            if r.get('event')=='connected' and r.get('target_matches') is True:return
            if r.get('event') in ('process_exit','unexpected-peer','connection_timeout','local_or_connection_error'):break
        raise Stop('Could not verify the selected local P2P connection. No update command sent.')
    def send(self):
        require(self.process.poll() is None,'P2P connection closed before update dispatch.')
        self.process.stdin.write('send\n');self.process.stdin.flush()
    def poll_result(self):
        """Drain only reviewed command status; never expose raw SDK events."""
        result=[]
        while True:
            try:r=self.events.get_nowait()
            except queue.Empty:break
            if r.get('event')=='command_result' and type(r.get('return_code')) is int:
                result.append({'event':'command_result','return_code':r['return_code']})
            elif r.get('event') in ('command_dispatched','result_unconfirmed','key-expired',
                    'connection_closed','local_or_connection_error','process_exit'):
                result.append({'event':r['event']})
        return result
    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:self.process.wait(timeout=3)
            except subprocess.TimeoutExpired:self.process.kill();self.process.wait()

def transfer(state,install):
    s,n=configured(state);session(state,fresh=True)
    from guide import active
    if not active():print(('INSTALL PREFLIGHT: ' if install else 'NO-FIRMWARE PROBE: ')+camera_label(s)+' at '+n['camera_ip'],flush=True)
    require(n['ble_name'] and (n.get('ble_uuid') or n.get('ble_name_source')=='cloud_bt_mac'),
            'The account did not supply a Bluetooth identity; discover the selected camera first.')
    pending=load(state/'domain.json') if (state/'domain.json').exists() else {}
    require(not pending.get('restoration_required'),'An earlier redirect is unresolved. Use restore-domain first.')
    metadata,files=None,{}
    if install:
        require(not (state/'install-attempt.json').exists(),'An update was already attempted. Verify its outcome; never blindly replay it.')
        probe=load(state/'probe.json');require(probe['binding']==binding(state) and probe['time']>time.time()-3600,'Run a fresh no-firmware probe for this exact target/configuration.')
        build=load(state/'build.json')
        from build_sources import current
        if s.get('recovery_base') == '2.3.2.4' and s.get('firmware') == '2.3.2.6':
            # Exact previously installed/readback-verified fixed-camera image.
            # Recovery deliberately does not rebuild from current sources.
            require(s['station_sn'].startswith('T8400P') and
                    build.get('sha256')=='94b83ce48307a527a3b9f75ac97ce67052cc5d6a981ba1905fd7f002b7802702',
                    'Recovery requires the reviewed unchanged fixed-camera image.')
        else:
            require(current(build),'Firmware sources changed since this build. Rebuild offline before installation; no camera commands sent.')
        require(build.get('control_version')==2 and build.get('recovery_version')==1 and
                build.get('persistent_isolation_available') is False,
                'This image predates the reboot-lockout recovery fixes. Rebuild offline before installation; no camera commands sent.')
        require(build['target_id_sha256']==hashlib.sha256(s['station_sn'].encode()).hexdigest() and build['server_url']==n['server_url'] and build['restore_domain']==s['cloud_domain'],'Image was built for another target or network configuration.')
        require(build['reproducible'] and build['reextraction_verified'] and not build['profile_enabled_by_default'],'Unvalidated image.')
        metadata,files=package(build,n,source_version=s['firmware'])
    events=[]
    def event(name,**fields):
        events.append({'event':name,'time':time.time(),**fields})
        save(state/('install-events.json' if install else 'probe-events.json'),events[-100:])
        from display import transfer_progress
        message=transfer_progress(name,fields)
        if message:print(message,flush=True)
    server=Server((n['host_ip'],n['port']),camera=n['camera_ip'],serial=s['station_sn'],metadata=metadata,files=files,on_event=event,version=s['firmware'])
    thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
    client=None;probe_ble=None;redirect_attempted=False;dispatch_attempted=False
    previous_handler=signal.getsignal(signal.SIGINT)
    def interrupt(signum,frame):
        if install and dispatch_attempted:
            print('Update may be writing flash. Keeping the server running until transfer/verification finishes; leave camera power connected.',flush=True)
        else:raise KeyboardInterrupt
    signal.signal(signal.SIGINT,interrupt)
    try:
        client=Connection(state);client.connect()
        from guide import say
        say('Local connection ready. Using the selected camera Bluetooth connection…','· Listening for the camera over Bluetooth…')
        redirect_attempted=True
        if install:ble(state)
        else:
            probe_ble=ProbeBluetooth(state);probe_ble.redirect()
        if install:
            save(state/'install-attempt.json',{'binding':binding(state),'time':time.time(),'image_sha256':build['sha256'],'outcome':'not_yet_verified'})
            save(state/'state.json',{'schema':1,'phase':'firmware_dispatch_pending'})
        dispatch_attempted=True;client.send()
        deadline=time.monotonic()+(600 if install else 75)
        while time.monotonic()<deadline:
            for result in client.poll_result():
                event(result.pop('event'),**result)
                if result.get('return_code',0)!=0:
                    raise Stop('The camera rejected the update request (code '+str(result['return_code'])+'). Inspect this session before retrying.')
            if install and server.complete.wait(timeout=1):break
            if not install and server.matched.wait(timeout=1):break
        require(server.matched.is_set(),'No matching updater request observed. Keep power connected; restore the domain before retrying.')
        if install:
            require(server.complete.is_set(),'Firmware transfer not confirmed. Keep power connected; do not repeat the update. Use verify when SSH returns.')
            save(state/'state.json',{'schema':1,'phase':'files_transferred_reboot_unverified'})
            from guide import say
            say('Both files transferred. Waiting for the camera to finish flashing; keep power connected.',
                '· The camera is installing. Keep it powered; this takes a few minutes…')
            deadline=time.monotonic()+300
            while time.monotonic()<deadline:
                try:device.identity(state);break
                except (Stop,OSError):time.sleep(3)
            else:raise Stop('SSH has not returned. Leave power connected; transfer success is not installation confirmation.')
            result=device.verify(state)
            save(state/'domain.json',{'restoration_required':False,'persistence_verified':True,'original':s['cloud_domain']})
            save(state/'state.json',{'schema':1,'phase':'installed_stock','boot_id':result['boot_id']})
        else:
            save(state/'probe.json',{'binding':binding(state),'time':time.time(),'request':server.request_metadata,'firmware_served':False})
            from guide import say
            say('Exact camera/version/update family observed. Probe served no firmware.','✓ It is the right camera and version, and nothing was installed.')
    finally:
        restoration_error=None
        if client:client.close()
        # Probe interruption is always recoverable by requesting restoration.
        # Once flash dispatch is attempted, never interrupt the updater with
        # another camera command; the personalized image restores the domain.
        if probe_ble:
            try:probe_ble.restore()
            except Stop as error:
                restoration_error=error
                from guide import say
                say(str(error),'· The camera let go of Bluetooth before it was set back to Eufy\'s update server.')
            finally:probe_ble.close()
        elif redirect_attempted and (not install or not dispatch_attempted) and (not (state/'domain.json').exists() or load(state/'domain.json').get('restoration_required',True)):
            try:ble(state,restore=True)
            except Exception:print('Cloud restoration remains unverified. Press SYNC briefly and run restore-domain.',flush=True)
        server.shutdown();server.server_close();thread.join(timeout=3)
        signal.signal(signal.SIGINT,previous_handler)
        # The wizard restores straight after the check, so only a direct probe stops here.
        from guide import active
        if restoration_error and load(state/'domain.json').get('restoration_required') and not active():raise restoration_error

def dispatch(a,state):
    from guide import active
    if not active():print('Selected camera: '+camera_label(session(state)),flush=True)
    if a.command=='configure':configure(a,state);return
    if a.command=='discover':discover(state);return
    if a.command=='scan':
        binary=helper(state,'scan')
        result=run([binary,'--timeout','30'],timeout=40).decode()
        candidates=[json.loads(line) for line in result.splitlines() if line.startswith('{')]
        save(state/'bluetooth-scan.json',candidates)
        for row in candidates:
            if 'camera_candidate' in row:print(json.dumps(row))
        print('Select the UUID whose Cam_xxxx name matches this camera Bluetooth MAC; never choose by signal strength alone.')
        return
    if a.command=='verify':device.verify(state);return
    if a.command=='rtsp':device.rtsp_check(state);return
    if not a.execute:
        print(json.dumps({'stage':a.command,'execute':False,'camera_changes':False,'next':'Add --execute only when ready for this stage.'}));return
    if a.command=='probe':transfer(state,False)
    elif a.command=='install':transfer(state,True)
    elif a.command=='restore-domain':ble(state,True)
    elif a.command=='trial':device.trial(state,seconds=30 if getattr(a,'automated',False) else 90)
    elif a.command=='confirm':
        require(a.playback_confirmed or getattr(a,'automated',False),'Choose automated streaming checks or confirm Home playback.')
        device.confirm(state,playback_verified=a.playback_confirmed,seconds=30 if getattr(a,'automated',False) else 90)
    elif a.command=='rollback':device.rollback(state)
    else:raise Stop('Unknown stage.')
