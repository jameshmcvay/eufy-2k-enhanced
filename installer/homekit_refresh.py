"""Offline guards for an opt-in native HomeKit configuration-counter diagnostic."""
import hashlib,re,struct
from common import HERE,require
STOCK_SHA='150dde4da3638e0aad8904395bc08df3a4533bf15e411c487c930c8d6f089989'

def validate(blob):
    require(hashlib.sha256(blob).hexdigest()==STOCK_SHA,'HomeKit refresh requires the exact reviewed executable.')
    rows=[tuple(int(x,16) for x in r) for r in re.findall(r'\{(0x[0-9a-f]+),(0x[0-9a-f]+),(0x[0-9a-f]+)\}',(HERE/'assets/homekit_refresh.h').read_text())]
    require(len(rows)==50 and len({r[0] for r in rows})==50,'Unexpected HomeKit refresh guards.')
    after=[0x3c04010b,0x8c8427c8,0x8c84000c,0x0c199b07,0,0x0812f45f,0]+[0]*21
    require([a for a,_,_ in rows[:28]]==list(range(0x4bd10c,0x4bd17c,4)) and [c for _,_,c in rows[:28]]==after,'Unexpected HomeKit counter call sequence.')
    require(all(b==c for _,b,c in rows[28:]),'HomeKit surrounding guards must not change.')
    for a,b,_ in rows:require(struct.unpack_from('<I',blob,a-0x400000)[0]==b,'HomeKit refresh guard mismatch.')
    return rows
