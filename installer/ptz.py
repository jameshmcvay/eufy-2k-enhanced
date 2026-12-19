"""Optional pan and tilt for Apple Home, kept on internal flash. Never writes firmware.

The package holds a module for the vendor program, which moves the lens through the
vendor's own motor functions, and a small HomeKit service with buttons and saved
positions. The service has its own pairing; the camera's own HomeKit is not touched.
"""
import hashlib
import io
import json
from pathlib import Path
import re
import secrets
import shutil
import sys
import tarfile
import tempfile
from common import HERE,ROOT,Stop,require,progress,save,load

PACKAGE='/data/eufy-ptz'
KEPT='/data/eufy-ptz-state'
RUNTIME='/tmp/eufy-ptz'
DIRECTIONS=('left','right','up','down')
STEP={'left':(-1,0),'right':(1,0),'up':(0,1),'down':(0,-1)}
MAX_POSITIONS=8
SOURCE=ROOT/'rtsp-homekit/ptz'
DEFAULTS={'name':'Camera lens','left':'Lens left','right':'Lens right','up':'Lens up','down':'Lens down','step_x':'110','step_y':'110'}
DEGREE=11 # Motor steps, nearly the same on both axes: 3900 across are about 355 degrees.
RESULTS={'parked':'The lens is parked because the camera is off. Turn it on in Home, or in the Eufy app if it is off there, and try again.',
         'busy':'The Eufy app or a camera tour is moving the lens. Try again in a moment.',
         'failed':'The motor did not answer.','invalid':'The camera refused the request.'}


# ------------------------------------------------------------------ package

def builder():
    if str(SOURCE) not in sys.path:sys.path.insert(0,str(SOURCE))
    import build_ptz
    return build_ptz


def cached():
    """The built package if it still matches this toolkit's sources, else None."""
    from build import cache_dir
    try:
        folder=Path(load(cache_dir()/'ptz-package.json')['output']);record=json.loads((folder/'build.json').read_text());b=builder()
        require(record['schema']==1 and record['native_app_sha256']==b.APP_SHA,'Stale package.')
        require(record['sources']=={n:hashlib.sha256((SOURCE/n).read_bytes()).hexdigest() for n in b.SOURCES},'Stale package.')
        for name in ('ptz-control.so','ptzd'):
            require(hashlib.sha256((folder/name).read_bytes()).hexdigest()==record['files'][name]['sha256'],'Damaged package.')
        return folder
    except (Stop,ValueError,KeyError,OSError):return None


def prepare(target,ssh):
    from build import cache_dir,SOURCES,extract_archive
    from common import download
    found=cached()
    if found:return found
    cache=cache_dir();b=builder();archive=next(n for n in SOURCES if n.startswith('zig-'));url,size,digest=SOURCES[archive]
    with progress('Reading the camera program the module is checked against'):
        native=ssh(target,'cat /system/bin/home_security',timeout=180,binary=True)
    require(hashlib.sha256(native).hexdigest()==b.APP_SHA,'Pan and tilt needs the vendor program of firmware 2.3.2.6. Update the camera first. Nothing changed.')
    download(url,cache/archive,digest,size)
    folder=Path(tempfile.mkdtemp(prefix='ptz-',dir=cache));work=Path(tempfile.mkdtemp(prefix='ptz-zig-',dir=cache))
    try:
        extract_archive(cache/archive,work);(work/'home_security').write_bytes(native)
        with progress('Building pan and tilt'):b.build(next(p for p in work.glob('zig-*/zig*') if p.name in ('zig','zig.exe')),work/'home_security',folder)
    finally:shutil.rmtree(work,ignore_errors=True)
    shutil.rmtree(folder/'cache',ignore_errors=True)
    save(cache/'ptz-package.json',{'output':str(folder)})
    return folder


def bundle(folder):
    files={name:(folder/name).read_bytes() for name in ('ptz-control.so','ptzd')}
    files.update({'prepare.sh':(HERE/'assets/ptz_prepare.sh').read_bytes(),'service.sh':(HERE/'assets/ptz_service.sh').read_bytes()})
    files['manifest.md5']=''.join(hashlib.md5(d).hexdigest()+'  '+n+'\n' for n,d in sorted(files.items())).encode()
    data=io.BytesIO()
    with tarfile.open(fileobj=data,mode='w') as t:
        for name,content in files.items():
            info=tarfile.TarInfo(name);info.size=len(content);info.mode=0o600 if name=='manifest.md5' else 0o700
            t.addfile(info,io.BytesIO(content))
    return data.getvalue(),sum(map(len,files.values())),hashlib.md5(files['manifest.md5']).hexdigest()


# ------------------------------------------------------------------ settings

def new_code():
    """Eight random digits, without the codes HomeKit forbids."""
    while True:
        d=''.join(secrets.choice('0123456789') for _ in range(8))
        if len(set(d))>1 and d not in ('12345678','87654321'):return f'{d[:3]}-{d[3:5]}-{d[5:]}'


def new_settings():
    return {**DEFAULTS,'code':new_code(),'setup_id':''.join(secrets.choice('0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ') for _ in range(4)),'positions':[]}


def label(text):
    text=text.strip()
    require(0<len(text)<=40 and len(text.encode())<=58 and text.isprintable(),'A name in Home has 1 to 40 printable characters.')
    return text


def parse(text):
    value={**DEFAULTS,'positions':[]}
    for line in text.splitlines():
        key,found,item=line.partition('=')
        if not found:continue
        if key=='preset':
            number,x,y,name=item.split(',',3);value['positions'].append({'id':int(number),'x':int(x),'y':int(y),'name':name})
        else:value[key]=item
    require(re.fullmatch(r'\d{3}-\d\d-\d{3}',value.get('code','')) and re.fullmatch(r'[0-9A-Z]{4}',value.get('setup_id','')),'Unexpected pan and tilt settings on the camera; nothing changed.')
    return value


def format_settings(value):
    return (''.join(f'{k}={value[k]}\n' for k in ('name','code','setup_id',*DIRECTIONS,'step_x','step_y'))+
            ''.join('preset={id},{x},{y},{name}\n'.format(**p) for p in value['positions'])).encode()


def write_settings(target,ssh,value):
    # The service reads its settings when it starts; its supervisor starts it again.
    ssh(target,f'''set -eu
umask 077
test -d {KEPT} && test ! -L {KEPT}
cat > {KEPT}/config.new
mv {KEPT}/config.new {KEPT}/config
sync
pid=$(cat {RUNTIME}/service/pid 2>/dev/null || :)
case "$pid" in ''|*[!0-9]*) ;; *) if grep -q ptzd "/proc/$pid/cmdline" 2>/dev/null; then kill "$pid"; fi;; esac
''',input=format_settings(value))


# ------------------------------------------------------------------ camera

def status(target,ssh):
    text=ssh(target,f'''flag() {{ if test -e "$2"; then echo "$1=yes"; else echo "$1=no"; fi; }}
if grep -q /data/eufy-ptz/ /system/streaming-v1/boot.sh 2>/dev/null; then echo firmware=yes; else echo firmware=no; fi
flag installed {PACKAGE}/enabled
flag module {RUNTIME}/ptz-control.so
flag service {RUNTIME}/service/pid
flag park {KEPT}/park
echo "failed=$(cat {PACKAGE}/pending 2>/dev/null || echo 0)"
package=$(md5sum {PACKAGE}/manifest.md5 2>/dev/null || :)
echo "package=${{package%% *}}"
if test -s {KEPT}/pairings; then echo paired=yes; else echo paired=no; fi
echo "lens=$(test ! -x {PACKAGE}/ptzd || {PACKAGE}/ptzd control status)"
echo settings
cat {KEPT}/config 2>/dev/null || :
''')
    head,_,config=text.partition('\nsettings\n')
    raw=dict(line.split('=',1) for line in head.splitlines() if '=' in line)
    try:lens=json.loads(raw.get('lens') or '{}')
    except ValueError:lens={}
    value={'model':target['model'],'supported':target['model']=='T8410P','firmware_ready':raw.get('firmware')=='yes','installed':raw.get('installed')=='yes',
           'running':raw.get('service')=='yes' and lens.get('result') in ('ok','parked','busy'),'parked':lens.get('result')=='parked','waiting_for_reboot':raw.get('installed')=='yes' and raw.get('module')!='yes',
           'failed_starts':int(raw['failed']) if raw.get('failed','').isdigit() else 0,'paired':raw.get('paired')=='yes','package_id':raw.get('package') or None,'park':raw.get('park')=='yes',
           'lens':lens if lens.get('result')=='ok' else None}
    if config.strip():
        settings=parse(config);value.update(name=settings['name'],degrees=[round(int(settings[k])/DEGREE) for k in ('step_x','step_y')],buttons={d:settings[d] for d in DIRECTIONS},positions=settings['positions'])
        if not value['paired']:value['setup_code']=settings['code']
    return value


def control(target,ssh,*words):
    text=ssh(target,f'{PACKAGE}/ptzd control '+' '.join(str(w) for w in words)+' || :').strip()
    try:value=json.loads(text)
    except ValueError:raise Stop('Pan and tilt is not installed. Turn it on with: ptz CAMERA enable --apply') from None
    require(value['result']!='unavailable','Pan and tilt is not running. It starts with the next reboot after it was enabled; see: ptz CAMERA status')
    require(value['result']=='ok',RESULTS.get(value['result'],'Unexpected answer from the camera.'))
    return value


def settings_of(target,ssh):
    text=ssh(target,f'cat {KEPT}/config 2>/dev/null || :')
    require(text.strip(),'Pan and tilt is not installed. Turn it on with: ptz CAMERA enable --apply')
    return parse(text)


def enable(target,ssh,apply):
    current=status(target,ssh)
    require(current['supported'],'Only the Pan & Tilt model (T8410P) has a motor. Nothing changed.')
    require(current['firmware_ready'],'This camera runs an image without the pan and tilt start hook. Update it first with: update CAMERA')
    plan={'camera_changes':False,'firmware_written':False,'reboot_required':True,'replaces_package':current['installed']}
    if not apply:return plan
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'An update is pending; nothing changed.')
    data,size,digest=bundle(prepare(target,ssh));need=(size+1023)//1024+768
    require(size<2*1024*1024,'The package is larger than expected.')
    # The old package goes away only once the new one is complete and checked.
    answer=ssh(target,f'''set -eu
umask 077
test ! -L {PACKAGE} && test ! -L {KEPT}
awk '$2=="/data" && $3=="jffs2" && $4~/(^|,)rw(,|$)/ {{ok=1}} END{{exit !ok}}' /proc/mounts
free=$(/bin/busybox df -k /data | awk 'END {{print $4}}')
case "$free" in ''|*[!0-9]*) exit 1;; esac
if test "$free" -lt {need}; then echo "space:$free"; exit 0; fi
stage=$(mktemp -d /data/.eufy-ptz.XXXXXX)
trap 'rm -rf "$stage"' EXIT
/bin/busybox tar -xf - -C "$stage"
(cd "$stage" && md5sum -c manifest.md5 >/dev/null)
: > "$stage/enabled"
mkdir -p {KEPT}
sync
rm -rf {PACKAGE}
mv "$stage" {PACKAGE}
sync
echo installed
''',input=data,timeout=90).strip()
    require(not answer.startswith('space:'),f'Not enough internal storage: {answer[6:]} KiB available, {need} KiB needed including a 768 KiB reserve. Nothing changed.')
    require(answer=='installed','Unexpected answer during installation; inspect with: ptz CAMERA status')
    text=ssh(target,f'cat {KEPT}/config 2>/dev/null || :')
    value=parse(text) if text.strip() else new_settings()
    if not text.strip():write_settings(target,ssh,value)
    return {**plan,'camera_changes':True,'package_id':digest,'setup_code':value['code'],'paired':current['paired']}


def disable(target,ssh,apply,forget):
    plan={'camera_changes':False,'firmware_written':False,'reboot_required':False,'settings_removed':forget}
    if not apply:return plan
    ssh(target,f'''set -eu
test ! -L {PACKAGE} && test ! -L {KEPT}
rm -f {PACKAGE}/enabled
n=0
while test -d {RUNTIME}/service && test "$n" -lt 80; do sleep 1; n=$((n+1)); done
test ! -d {RUNTIME}/service
rm -rf {PACKAGE}{' '+KEPT if forget else ''}
sync
''',timeout=100)
    return {**plan,'camera_changes':True}


def unpair(target,ssh,apply):
    value=settings_of(target,ssh)
    if not apply:return {'camera_changes':False}
    value.update(code=new_code())
    ssh(target,f'set -eu; test ! -L {KEPT}; rm -f {KEPT}/identity {KEPT}/pairings; sync')
    write_settings(target,ssh,value)
    return {'camera_changes':True,'setup_code':value['code']}


def park(target,ssh,words,apply):
    require(len(words)==1 and words[0] in ('on','off'),'Say whether the lens parks while the camera is off in Home: park on, or park off.')
    settings_of(target,ssh)
    # The module looks for this file every few seconds.
    if apply:ssh(target,f'set -eu; test -d {KEPT}; test ! -L {KEPT}; '+(f'umask 077; : > {KEPT}/park' if words[0]=='on' else f'rm -f {KEPT}/park')+'; sync')
    return {'camera_changes':apply,'park':words[0]=='on'}


def names(target,ssh,words,apply):
    require(len(words)==4,'Give four names, in this order: left, right, up, down.')
    value=settings_of(target,ssh);value.update(zip(DIRECTIONS,map(label,words)))
    if apply:write_settings(target,ssh,value)
    return {'camera_changes':apply,'buttons':{d:value[d] for d in DIRECTIONS}}


def degrees(word):
    require(word.isdigit() and 1<=int(word)<=90,'Give whole degrees, 1 to 90.')
    return int(word)*DEGREE


def step(target,ssh,words,apply):
    require(1<=len(words)<=2,'Give the degrees per tap for left and right, and if you like for up and down: step 10, or step 10 5.')
    value=settings_of(target,ssh);value.update(zip(('step_x','step_y'),(str(degrees(w)) for w in words)))
    if apply:write_settings(target,ssh,value)
    return {'camera_changes':apply,'degrees':[round(int(value[k])/DEGREE) for k in ('step_x','step_y')]}


def position(target,ssh,action,words,apply):
    require(len(words)==1,'Give one position name; put names with spaces in quotes.')
    name=label(words[0]);value=settings_of(target,ssh);items=value['positions']
    old=next((p for p in items if p['name'].casefold()==name.casefold()),None)
    if action=='goto':
        require(old,'No saved position has that name.')
        return control(target,ssh,'to',old['x'],old['y'])
    if action=='remove':
        require(old,'No saved position has that name.');items.remove(old)
    else:
        lens=control(target,ssh,'status');require(not lens['moving'],'Wait until the lens has stopped.')
        if old:old.update(x=lens['x'],y=lens['y'])
        else:
            require(len(items)<MAX_POSITIONS,f'At most {MAX_POSITIONS} positions can be saved. Remove one first.')
            # Home remembers tiles by number, so a removed position's number is used last.
            used={p['id'] for p in items};last=max(used,default=0)
            number=next(n for n in [*range(last+1,201),*range(1,last+1)] if n not in used)
            items.append({'id':number,'x':lens['x'],'y':lens['y'],'name':name})
    if apply:write_settings(target,ssh,value)
    return {'camera_changes':apply,'name':name,'positions':items}


def configure(target,action,ssh,words=(),steps=1,apply=False,forget=False):
    require(action in ('names','save','remove','goto','park','step',*STEP) or not words,'This action takes no names.')
    require(target['model']=='T8410P' or action=='status','Only the Pan & Tilt model (T8410P) has a motor. Nothing changed.')
    if action=='status':return status(target,ssh)
    if action=='enable':return enable(target,ssh,apply)
    if action=='disable':return disable(target,ssh,apply,forget)
    if action=='unpair':return unpair(target,ssh,apply)
    if action=='park':return park(target,ssh,words,apply)
    if action=='step':return step(target,ssh,words,apply)
    if action=='names':return names(target,ssh,words,apply)
    if action in ('save','remove','goto'):return position(target,ssh,action,words,apply)
    if action=='stop':return control(target,ssh,'stop')
    require(1<=steps<=12,'Use 1 to 12 steps.');value=settings_of(target,ssh);x,y=STEP[action]
    if words:
        require(len(words)==1 and steps==1,'Give one number of degrees, or --steps.');far=degrees(words[0])
        return control(target,ssh,'by',x*far,y*far)
    return control(target,ssh,'by',x*steps*int(value['step_x']),y*steps*int(value['step_y']))


# ------------------------------------------------------------------ text

def render(result,camera,action,apply):
    me='./eufyctl ptz '+camera
    if action=='status':
        if not result['supported']:return 'This model has no motor; pan and tilt needs the T8410P.'
        if not result['installed']:
            return 'Pan and tilt in Home: off\n'+('Turn it on with: '+me+' enable --apply' if result['firmware_ready'] else 'This image has no pan and tilt support yet. Update the camera first.')
        if result['waiting_for_reboot']:
            lines=['Pan and tilt in Home: turned off by itself, because the camera did not finish starting twice with it.\nTry again with: '+me+' enable --apply' if result['failed_starts']>=2
                   else 'Pan and tilt in Home: installed, starts with the next reboot: ./eufyctl reboot '+camera+' --apply']
        else:lines=['Pan and tilt in Home: '+('running' if result['running'] else 'not running yet; check again in a minute')]
        if result['parked']:lines.append('Lens: parked, because the camera is off')
        if result['lens']:lines.append(f"Lens: {result['lens']['x']} across, {result['lens']['y']} up"+(', moving' if result['lens']['moving'] else ''))
        if result.get('buttons'):lines.append('Buttons: '+', '.join(result['buttons'].values()))
        if result.get('degrees'):lines.append('One tap: {} degrees left or right, {} up or down'.format(*result['degrees']))
        if result.get('positions') is not None:lines.append('Positions: '+(', '.join(p['name'] for p in result['positions']) or 'none; save the current one with: '+me+' save "Door" --apply'))
        lines.append('While the camera is off in Home: the lens '+('parks' if result.get('park') else 'stays where it is; park it with: '+me+' park on --apply'))
        lines.append('Added to Home' if result['paired'] else 'Not added to Home yet. Setup code: '+result.get('setup_code','unknown'))
        return '\n'.join(lines)
    if action in ('left','right','up','down','goto'):return 'Moving.' if result['moving'] else 'The lens is already there, or at its limit.'
    if action=='stop':return 'Stopped.'
    if not result['camera_changes']:
        return {'enable':'Install the pan and tilt package on internal flash; it starts with the next reboot. No firmware write',
                'disable':'Remove the pan and tilt package'+(' with its Home pairing and saved positions' if result.get('settings_removed') else '; the Home pairing and saved positions are kept'),
                'unpair':'Forget the Home pairing of the buttons and make a new setup code. Remove the bridge in Home first',
                'names':'Rename the buttons','step':'Make one tap {} degrees left or right and {} up or down'.format(*result.get('degrees',(0,0))),'park':'Change whether the lens parks while the camera is off in Home','save':'Save the current lens position','remove':'Remove the saved position'}[action]+'. Add --apply to do it.'
    if action=='enable':
        return ('Pan and tilt installed. Start it with: ./eufyctl reboot '+camera+' --apply'
                +('' if result['paired'] else '\nThen in Home: Add Accessory, More options, choose the bridge and enter '+result['setup_code']+'.\n'
                'Put the buttons in the same room as the camera to have them beside the live picture.'))
    if action=='unpair':return 'Pairing removed. New setup code: '+result['setup_code']
    return {'disable':'Pan and tilt removed. The lens keeps its position; the vendor program drops the module at the next reboot.',
            'names':'Buttons renamed; Home shows it within a minute unless you renamed them there.','save':'Position saved. It appears in Home as its own button within a minute.',
            'park':'The lens now parks while the camera is off in Home and comes back afterwards.\nOnly the lens: RTSP and SD recording carry on, with sound.' if result.get('park') else 'The lens now stays where it is while the camera is off in Home.',
            'step':'One tap now moves the lens {} degrees left or right and {} up or down, within a minute.'.format(*result.get('degrees',(0,0))),
            'remove':'Position removed.'}[action]
