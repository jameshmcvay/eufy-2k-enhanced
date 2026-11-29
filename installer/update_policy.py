"""Guard the exact vendor update-entry patch set during offline builds."""
import hashlib
from pathlib import Path
import re
import struct
from common import HERE, require
STOCK_SHA='150dde4da3638e0aad8904395bc08df3a4533bf15e411c487c930c8d6f089989'
ENTRIES={0x52441c:-1,0x525854:-1,0x52562c:-1,0x526700:0,0x526c04:0,0x526f30:0}

def validate(blob):
    require(hashlib.sha256(blob).hexdigest()==STOCK_SHA,'Updater policy requires the exact vendor 2.3.2.4 executable.')
    rows=[tuple(int(x,16) for x in r) for r in re.findall(r'\{(0x[0-9a-f]+),(0x[0-9a-f]+),(0x[0-9a-f]+)\}',(HERE/'assets/updater_guard.h').read_text())]
    require(len(rows)==12 and len({r[0] for r in rows})==12,'Unexpected updater policy.')
    actual={a:(before,after) for a,before,after in rows}
    for address,result in ENTRIES.items():
        require(actual[address][1]==0x03e00008 and actual[address+4][1]==(0x24020000|(result&0xffff)),'Invalid updater entry return.')
    for a,b,_ in rows:require(struct.unpack_from('<I',blob,a-0x400000)[0]==b,'Updater instruction guard mismatch.')
    return rows


def install_assets(package):
    import shutil
    for source,dest in [('local_network.sh','network.sh'),('owner_updater.sh','updater.sh'),('pushMuxer','pushMuxer'),('rtsp-watch.sh','rtsp-watch.sh'),('local_clock.sh','clock.sh')]:
        shutil.copyfile(HERE/'assets'/source,package/dest);(package/dest).chmod(0o755)
    (package/'control-version').write_text('2\n');(package/'control-version').chmod(0o644)
    (package/'recovery-version').write_text('1\n');(package/'recovery-version').chmod(0o644)
    (package/'network-boot-version').write_text('1\n');(package/'network-boot-version').chmod(0o644)


def boot_guard(body):
    require(body.startswith('#!/bin/sh\n'),'Unexpected init script header.')
    gate='''# Only an explicitly armed one-boot trial applies isolation here.
# Bound early startup independently of shell traps. The helper starts its own
# rollback timer before changing networking and consumes the request first.
# Failure must not suppress vendor Wi-Fi startup or the SYNC-button handler.
/bin/busybox timeout -t 20 -s KILL /system/streaming-v1/network.sh boot >> /tmp/eufy-network-boot.log 2>&1 || echo 'Network boot trial failed; continuing recovery startup.' >> /tmp/eufy-network-boot.log
'''
    require(body.count('/system/bin/upgrade &')==1,'Unexpected updater startup layout.')
    body=body.replace('/system/bin/upgrade &','/system/streaming-v1/updater.sh >> /tmp/eufy-updater-policy.log 2>&1 &')
    return body.replace('#!/bin/sh\n','#!/bin/sh\n'+gate,1)
