"""Build the reproducible RTSP startup-auth module; does not contact a camera."""
import argparse,hashlib,json,struct,subprocess
from pathlib import Path
from build_capture_time_module import elf_symbols,verify_layout
HERE=Path(__file__).resolve().parent
VENDORS={'e0904d2f281f32011285bc010e2e4c458be98cf1989145c093de4d9139b90a92',
         'cb7a986ef1c783dcde63cb44b43c4684bc84a5a0c95c8392e8c6cadf97909973'}
def build(zig,vendor,out):
    blob=vendor.read_bytes();digest=hashlib.sha256(blob).hexdigest()
    if digest not in VENDORS:raise ValueError('Unexpected RTSP executable')
    if struct.unpack_from('<4I',blob,0x24ab0)!=(0x27bdffc8,0xafbf0034,0xafbe0030,0x03a0f021):raise ValueError('Unexpected initialization prologue')
    if struct.unpack_from('<4I',blob,0xe4fc)!=(0x27bdfeb0,0xafbf014c,0xafbe0148,0xafb20144):raise ValueError('Unexpected local-mode prologue')
    if struct.unpack_from('<6I',blob,0x2158)!=(0x27bdfff8,0xafbe0004,0x03a0f021,0x3c020044,0x244245d0,0xac4000a8):raise ValueError('Unexpected local-AES reset')
    out.mkdir(parents=True,exist_ok=True)
    (out/'exports.map').write_text('{ global: rtsp_startup_auth_init; local: *; };\n')
    command=[str(zig),'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float',
        '-Os','-Wall','-Wextra','-Werror','-G0','-fno-builtin','-shared','-fPIC','-nostdlib','-fno-stack-protector',
        '-Wl,--build-id=none,-Bsymbolic,-z,now,--version-script='+str(out/'exports.map'),str(HERE/'rtsp_startup_auth.c'),'-o']
    hashes=[]
    for name in ('rtsp-startup-auth.so','repeat.so'):
        subprocess.run(command+[str(out/name)],check=True)
        hashes.append(hashlib.sha256((out/name).read_bytes()).hexdigest())
    if hashes[0]!=hashes[1]:raise ValueError('Nonreproducible probe')
    (out/'repeat.so').unlink()
    module=(out/'rtsp-startup-auth.so').read_bytes();imports,exports=elf_symbols(module)
    if set(exports)!={'rtsp_startup_auth_init'}:raise ValueError('Unexpected exports')
    allowed={'getenv','strcmp','readlink','memcmp','malloc','fopen','fread','fgetc','ferror','fclose','free','strlen','memchr','strchr','memcpy','mmap','mprotect','cacheflush','_exit','usleep'}
    if not imports<=allowed:raise ValueError('Unexpected imports')
    verify_layout(module,exports,'rtsp_startup_auth_init')
    report={'vendor_sha256':digest,'module_sha256':hashes[0],'bytes':len(module),'reproducible':True,
        'camera_contacted':False,'installed':False,'hardware_validated':False}
    (out/'build.json').write_text(json.dumps(report,indent=2)+'\n');return report
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('zig','vendor','out'):p.add_argument('--'+name,type=Path,required=True)
    a=p.parse_args();print(json.dumps(build(a.zig.resolve(),a.vendor.resolve(),a.out.resolve()),indent=2))
