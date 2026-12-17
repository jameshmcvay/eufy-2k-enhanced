"""Build the optional pan and tilt package: the module for the vendor program and the HomeKit service."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

HERE=Path(__file__).resolve().parent
sys.path[:0]=[str(HERE.parent/'research'),str(HERE.parent/'diagnostic')]
from audio_rate_audit import checked,mapped,APP_SHA
from build_capture_time_module import elf_symbols,verify_layout

SITE=0x5aff24
# First words of every vendor function the module calls, and the one it is started from up to the return.
REGIONS=((0x5afe88,180),(0x472b68,64),(0x5aeb5c,64),(0x5ac0f0,64),(0x5ac4cc,64),(0x5ad0ec,64),(0x5ad7e0,64),(0x5afdd0,184),(0x52d638,64),(0x62d0e0,140),(0x61be10,384),
         (0x48499c,200),(0x4ae158,1292),(0x4ae664,888),(0x4ae9dc,368))
IMPORTS={'strcmp','sscanf','fopen','fgets','fclose','readlink','mprotect','cacheflush','write','_exit','socket','bind',
         'close','unlink','chmod','recvfrom','sendto','poll','pthread_mutex_lock','pthread_mutex_unlock','memset','memcpy'}
TARGET=['-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float']
SOURCES=('ptz_protocol.h','ptz_move.h','ptz_module.c','ptzd.zig','hap_crypto.zig','mdns.zig','build_ptz.py')


def guards(app):
    native=checked(app,APP_SHA);lines=['/* Generated from the reviewed vendor program. */'];entries=[]
    for i,(address,size) in enumerate(REGIONS):
        words=struct.unpack('<%dI'%(size//4),mapped(native,address,size))
        lines.append('static const uint32_t ptz_words_%d[]={%s};'%(i,','.join(map(hex,words))))
        entries.append('{%#x,%d,ptz_words_%d}'%(address,size//4,i))
    lines.append('static const struct capture_guard ptz_guards[]={'+','.join(entries)+'};')
    lines.append('#define PTZ_GUARDS_COUNT %du'%len(REGIONS))
    lines.append('#define PTZ_SITE_WORDS {'+','.join(map(hex,struct.unpack('<4I',mapped(native,SITE,16))))+'}')
    return '\n'.join(lines)+'\n'


def twice(command,output):
    """Build two times and keep the result only if both are identical."""
    again=output.with_name(output.name+'.repeat')
    for path in (output,again):subprocess.run([str(x) for x in command(path)],check=True,capture_output=True)
    if output.read_bytes()!=again.read_bytes():raise ValueError('Build was not reproducible: '+output.name)
    again.unlink()


def build_module(zig,app,output):
    output.mkdir(parents=True,exist_ok=True)
    (output/'ptz_guards.h').write_text(guards(app))
    exports=output/'ptz.exports';exports.write_text('{ global: ptz_init; local: *; };\n')
    module=output/'ptz-control.so'
    twice(lambda path:[zig,'cc',*TARGET,'-G0','-fno-builtin','-fno-unwind-tables','-fno-asynchronous-unwind-tables','-fno-stack-protector',
        '-I',output,'-shared','-fPIC','-nostdlib','-s','-Oz','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections',
        '-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script='+str(exports),HERE/'ptz_module.c','-o',path],module)
    imports,found=elf_symbols(module.read_bytes())
    if not imports<=IMPORTS or set(found)!={'ptz_init'}:raise ValueError('Unexpected module ABI: '+' '.join(sorted(imports-IMPORTS)+sorted(found)))
    verify_layout(module.read_bytes(),found,'ptz_init')
    return module


def build_service(zig,output):
    output.mkdir(parents=True,exist_ok=True)
    service=output/'ptzd'
    # A fixed cache folder: Zig would otherwise write one next to the sources.
    twice(lambda path:[zig,'build-exe',HERE/'ptzd.zig','-target','mipsel-linux.3.10...6.14-musleabi','-mcpu=mips32r2+soft_float',
        '-O','ReleaseSmall','-fstrip','-fsingle-threaded','-fno-unwind-tables','-static','--cache-dir',output/'cache','-femit-bin='+str(path)],service)
    return service


def build(zig,app,output):
    output=Path(output).absolute()
    files=[build_module(zig,app,output),build_service(zig,output)]
    record={'schema':1,'native_app_sha256':APP_SHA,
            'files':{p.name:{'sha256':hashlib.sha256(p.read_bytes()).hexdigest(),'bytes':p.stat().st_size} for p in files},
            'sources':{name:hashlib.sha256((HERE/name).read_bytes()).hexdigest() for name in SOURCES}}
    (output/'build.json').write_text(json.dumps(record,indent=2)+'\n')
    return record


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('zig',type=Path);p.add_argument('app',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();print(json.dumps(build(a.zig,a.app,a.output),indent=2))
