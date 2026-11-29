"""Guarded one-boot JPEG experiment; normal startup keeps stock snapshots."""
import hashlib
import struct
from streaming_profile import STOCK_SHA

WORDS=((0x60aa24,0x240501b0,0x24050438),(0x60aa54,0x24070300,0x24070780),
       (0x610c44,0x3c020001,0x3c020004),(0x610c48,0x34449000,0x34440000),
       (0x61240c,0x3c030001,0x3c030004),(0x612410,0x34659000,0x34650000))

def header(blob):
    if hashlib.sha256(blob).hexdigest()!=STOCK_SHA:raise ValueError('Unexpected JPEG executable')
    off=struct.unpack_from('<I',blob,28)[0];size,n=struct.unpack_from('<HH',blob,42)
    segments=[struct.unpack_from('<8I',blob,off+i*size) for i in range(n)]
    for at,expected,_ in WORDS:
        found=[struct.unpack_from('<I',blob,pos+at-va)[0]
               for kind,pos,va,_,count,*_ in segments if kind==1 and va<=at and at+4<=va+count]
        if found!=[expected]:raise ValueError('JPEG instruction differs')
    return _render()

def _render():
    return ('/* Generated exact native-size JPEG trial. Normal selection is stock. */\n'
            '#define JPEG_NATIVE_NWORDS 6u\n'
            'static int jpeg_native_requested;\n'
            'static const struct patch_word jpeg_native_words[]={\n'+
            ''.join(' {0x%x,0x%x,0x%x},\n'%w for w in WORDS)+'};\n'+
            'static int jpeg_native_matches(int descriptor) {\n'
            ' for(unsigned i=0;i<JPEG_NATIVE_NWORDS;i++){\n'
            '  uint32_t value,expected=jpeg_native_requested?jpeg_native_words[i].after:jpeg_native_words[i].before;\n'
            '  if(pread(descriptor,&value,4,jpeg_native_words[i].address)!=4||value!=expected)return 0;\n'
            ' }\n return 1;\n}\n')
