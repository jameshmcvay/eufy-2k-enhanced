"""Exact vendor capture-ring correction candidate; offline only until qualified.

Keep an empty capture request pending instead of moving its cursor five slots
forward and consuming the preceding ring lap. No format, rate, ring size or
nonempty clamp behavior changes. The original module must remain available for
boot fallback; this module does not install or load anything.
"""
import hashlib
import struct

STOCK_SHA256 = '34bb9693f9b8731b6dec82fee5b79febebca63eba7f6f426993dfd5246ced837'
CANDIDATE_SHA256 = '456881c55fbe9aac3dbd8b00403c803befe492c90a294a2239a1254447d10b38'
STOCK_MD5 = '941d20f2d388e6f3f145dd98ce636a26'
CANDIDATE_MD5 = 'a4d614287c6f73ff5ea023116e05d507'
TEXT_FILE_OFFSET = 96
# text offset: (vendor word, corrected word)
WORDS = {0x89a0: (0x0225282b, 0x10450008),
         0x89a8: (0x70a41802, 0x00001821)}


def patch(blob):
    if len(blob) != 108506 or hashlib.sha256(blob).hexdigest() != STOCK_SHA256:
        raise ValueError('Audio driver correction requires the exact vendor module')
    result = bytearray(blob)
    for offset, (old, new) in WORDS.items():
        at = TEXT_FILE_OFFSET + offset
        if struct.unpack_from('<I', blob, at)[0] != old:
            raise ValueError('Audio driver instruction guard mismatch')
        struct.pack_into('<I', result, at, new)
    result = bytes(result)
    if hashlib.sha256(result).hexdigest() != CANDIDATE_SHA256:
        raise ValueError('Audio driver candidate digest mismatch')
    return result


def boot_script(template):
    values = {'STOCK_MD5': STOCK_MD5, 'CANDIDATE_MD5': CANDIDATE_MD5}
    for i, (offset, (_, word)) in enumerate(WORDS.items()):
        values['OFFSET'+str(i)] = str(TEXT_FILE_OFFSET+offset)
        values['PATCH'+str(i)] = ''.join('\\%03o' % b for b in struct.pack('<I', word))
    for name, value in values.items():
        token = '@'+name+'@'
        if template.count(token) != 1:
            raise ValueError('Unexpected audio driver boot template')
        template = template.replace(token, value)
    return template
