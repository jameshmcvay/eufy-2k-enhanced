"""Build the private pre-main residency module, without camera access."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
HERE = Path(__file__).resolve().parent
sys.path.insert(0,str(HERE.parent/'diagnostic'))
from build_capture_time_module import elf_symbols

def build(zig,out):
    out.mkdir(parents=True,exist_ok=True)
    version=out/'exports.map'
    version.write_text('{ global: eufy_audio_residency_install; eufy_audio_residency_status; local: *; };\n')
    binary=out/'audio-residency.so'
    sources=[HERE/n for n in ('audio_residency.h','audio_residency_selection.h','audio_residency_module.c')]
    command=[str(zig),'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2',
             '-msoft-float','-G0','-fno-builtin','-shared','-fPIC','-nostdlib','-Os',
             '-s','-Wall','-Wextra','-Werror',
             '-Wl,--build-id=none,-Bsymbolic,-z,now,--version-script='+str(version),
             str(sources[-1]),'-o',str(binary)]
    subprocess.run(command,check=True)
    blob=binary.read_bytes();imports,exports=elf_symbols(blob)
    assert set(exports)=={'eufy_audio_residency_install','eufy_audio_residency_status'}
    assert imports<={'readlink','strcmp','fopen','fgets','fclose','sscanf','mlock','munlock','mincore'}
    subprocess.run(command,check=True);assert binary.read_bytes()==blob
    result={'sha256':hashlib.sha256(blob).hexdigest(),'bytes':len(blob),
            'imports':sorted(imports),'exports':sorted(exports),'reproducible':True,
            'sources':{p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sources},
            'camera_changed':False,'startup_integration':False}
    (out/'build.json').write_text(json.dumps(result,indent=2)+'\n')
    return result

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('zig',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();print(json.dumps(build(a.zig,a.output),indent=2))
