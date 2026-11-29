"""Scope vendor Digest challenges to a session; preserve credential verification.

Vendor DWARF: zx_session_ctx is 0x9a4 bytes. Its auth member at 0x8e8
contains username/password followed by unused nonce[64] and realm[32].
The request parser writes username/password and parses client nonce/realm into
stack locals. Issued challenges therefore use session+0x92c/+0x96c, never
client-controlled request buffers. No allocation, ABI or code size changes.
"""
import hashlib
import struct
from common import require
STOCK_SHA='e0904d2f281f32011285bc010e2e4c458be98cf1989145c093de4d9139b90a92'
WORDS=(
    (0x004256cc,0x8fc2002c,0x8fc20270),
    (0x004256d0,0x24420088,0x2442096c),
    (0x00425820,0x8fc2002c,0x8fc20270),
    (0x00425824,0x24420048,0x2442092c),
    (0x00426538,0x8fc4002c,0x8fc40028),
    (0x00426540,0x00000000,0x248408e4),
    (0x00426570,0x8fc2002c,0x8fc20028),
    (0x00426574,0x24420088,0x2442096c),
    (0x004265a4,0x8fc20030,0x8fc20028),
    (0x004265a8,0x24420084,0x2442096c),
    (0x004265ac,0x8fc40030,0x8fc40028),
    (0x004265b0,0x24840044,0x2484092c),
)

def patch(blob):
    require(hashlib.sha256(blob).hexdigest()==STOCK_SHA,'RTSP authentication patch requires exact vendor 2.3.2.4 pushMuxer.')
    result=bytearray(blob)
    for address,before,after in WORDS:
        offset=address-0x400000
        require(struct.unpack_from('<I',blob,offset)[0]==before,'RTSP authentication instruction mismatch.')
        struct.pack_into('<I',result,offset,after)
    return bytes(result)
