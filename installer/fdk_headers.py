"""Fetch only the pinned API headers used by builds and synthetic codec tests."""
import json
from common import DIAG,download
from build import cache_dir

def prepare():
    headers=cache_dir()/'fdk-headers';headers.mkdir(exist_ok=True,mode=0o700)
    manifest=json.loads((DIAG/'fdk-header-manifest.json').read_text())
    locations={'aacdecoder_lib.h':'libAACdec/include','aacenc_lib.h':'libAACenc/include'}
    for name,digest in manifest['files'].items():
        download('https://raw.githubusercontent.com/mstorsjo/fdk-aac/v0.1.6/'+locations.get(name,'libSYS/include')+'/'+name,headers/name,digest)
    return headers

if __name__=='__main__':
    prepare();print('Pinned FDK headers verified; no camera contacted.')
