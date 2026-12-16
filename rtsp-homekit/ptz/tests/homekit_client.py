"""Pair with a running ptzd as a HomeKit controller and check what Apple Home relies on.

Needs aiohomekit, and a ptzd with a simulated motor: this presses buttons.
With --pcap, also checks the service's mDNS packets captured in the emulator.
"""
import argparse
import asyncio
import json
import struct
import sys
import time
from types import SimpleNamespace
from aiohomekit.controller.ip.connection import HomeKitConnection
from aiohomekit.controller.ip.pairing import IpPairing
from aiohomekit.exceptions import AuthenticationError
from aiohomekit.protocol import perform_pair_setup_part1, perform_pair_setup_part2

failed=False
def check(name,ok,detail=''):
    global failed;failed|=not ok;print(('ok   ' if ok else 'FAIL ')+name+(f' {detail}' if not ok else ''),flush=True)


class Cache:
    def get_map(self,_):return None
    def async_create_or_update_map(self,*a,**k):return {}


async def machine(connection,state,path='/pair-setup'):
    request,expected=state.send(None)
    while True:
        try:request,expected=state.send(await connection.post_tlv(path,body=request,expected=expected))
        except StopIteration as done:return done.value


async def setup(host,port,code):
    connection=HomeKitConnection(None,[host],port);await connection.ensure_connection()
    try:
        start=time.monotonic();salt,key=await machine(connection,perform_pair_setup_part1(False));took=time.monotonic()-start
        data=await machine(connection,perform_pair_setup_part2(code,'11111111-2222-3333-4444-555555555555',salt,key))
    finally:await connection.close()
    return {**data,'AccessoryIP':host,'AccessoryIPs':[host],'AccessoryPort':port,'Connection':'IP'},took


async def raw(host,port,data,pause=0):
    r,w=await asyncio.open_connection(host,port);w.write(data);await w.drain()
    out=b''
    try:
        while part:=await asyncio.wait_for(r.read(4096),pause or 3):out+=part
        return out
    except asyncio.TimeoutError:return out or b'(open)'
    except ConnectionError:return b''
    finally:w.close()


def pairing(data,events=None):
    p=IpPairing(SimpleNamespace(pairings={},_char_cache=Cache(),transport_type=None,aliases={}),data)
    if events is not None:p.dispatcher_connect(events.append)
    return p


async def main(a):
    host,port=a.host,a.port
    r=await raw(host,port,b'GET /accessories HTTP/1.1\r\nHost: x\r\n\r\n',2)
    check('nothing is readable before pairing',r.startswith(b'HTTP/1.1 470'),r)
    for name,data in (('oversized request',b'A'*9000),('bad length',b'POST /pair-setup HTTP/1.1\r\nContent-Length: 99999999999999\r\n\r\n'),
                      ('truncated pairing data',b'POST /pair-setup HTTP/1.1\r\nContent-Length: 3\r\n\r\n\x06\x05\x01'),
                      ('pair-verify out of order',b'POST /pair-verify HTTP/1.1\r\nContent-Length: 3\r\n\r\n\x06\x01\x03')):
        r=await raw(host,port,data,2);check('survives '+name,r==b'' or b'\x07\x01' in r,r)
    try:await setup(host,port,'111-22-333');check('a wrong code is refused',False)
    except AuthenticationError:check('a wrong code is refused',True)
    data,took=await setup(host,port,a.code);check('pairs with the setup code',data['AccessoryPairingID'].count(':')==5);print(f'     first pairing reply after {took:.2f} s (emulated)')
    try:await setup(host,port,a.code);check('a second pairing is refused',False)
    except Exception as e:check('a second pairing is refused','navailable' in type(e).__name__,repr(e))

    events=[];p=pairing(data);listener=pairing(data,events)
    tree=await p.list_accessories_and_characteristics()
    names={x['aid']:next(c['value'] for s in x['services'] for c in s['characteristics'] if c['type'].upper().lstrip('0').startswith('23') or c['iid']==5) for x in tree}
    print('     accessories:',json.dumps(names,ensure_ascii=False))
    check('bridge, four directions, saved positions',list(names)==[1,2,3,4,5,11,12] and names[12]=='Fenster "Süd"',names)
    state=await p.get_characteristics([(2,9),(1,5)]);check('reads values',state[(2,9)]['value'] is False,state)
    bad=await p.get_characteristics([(2,9),(99,1)]);check('unknown accessory gets its own error',bad[(99,1)].get('status')==-70409 and bad[(2,9)].get('value') is False,bad)

    await listener.list_accessories_and_characteristics();await listener.subscribe([(i,9) for i in (2,3,11)]);await p.subscribe([(2,9)])
    result=await p.put_characteristics([(2,9,True)]);check('press is accepted',result=={},result)
    check('button shows as on',(await p.get_characteristics([(2,9)]))[(2,9)]['value'] is True)
    await asyncio.sleep(2);seen=[e[(2,9)]['value'] for e in events if (2,9) in e]
    check('other devices see it go on and off again',seen==[True,False],events)
    check('button is off again',(await p.get_characteristics([(2,9)]))[(2,9)]['value'] is False)
    # Home shows the button as on for a moment, so its second tap says "off"; it must still move the lens.
    result=[await p.put_characteristics([(4,9,v)]) for v in (True,False,True)];check('quick taps are all accepted',result==[{},{},{}],result)
    result=await p.put_characteristics([(11,9,True),(3,9,True)]);check('scene with several buttons',result=={},result)
    result=await p.put_characteristics([(1,5,'x')]);check('read-only values stay',result and result[(1,5)]['status']==-70404,result)

    many=[pairing(data) for _ in range(8)]
    try:
        for q in many:await asyncio.wait_for(q.get_characteristics([(2,9)]),15)
        check('ten devices at once',True)
    except Exception as e:check('ten devices at once',False,repr(e))
    for q in many:await q.close()
    start=time.monotonic();await p.get_characteristics([(2,9)]);check('answers quickly',time.monotonic()-start<1,time.monotonic()-start)

    await p.add_pairing('99999999-2222-3333-4444-555555555555','ab'*32,'User')
    check('lists added users',len(await p.list_pairings())==2)
    if a.keep:
        json.dump(data,open(a.keep,'w'))
    else:
        await p.remove_pairing(data['iOSPairingId'])
        await p.close();await listener.close();await asyncio.sleep(.5)
        data,_=await setup(host,port,a.code);check('removing the owner opens it for pairing again',True)
        q=pairing(data);await q.remove_pairing(data['iOSPairingId']);await q.close()
    await p.close();await listener.close()


def packets(path):
    from zeroconf._protocol.incoming import DNSIncoming
    data=open(path,'rb').read();at=24
    while at+16<=len(data):
        n=struct.unpack_from('<I',data,at+8)[0];frame=data[at+16:at+16+n];at+=16+n
        if len(frame)>42 and frame[12:14]==b'\x08\x00' and frame[23]==17:
            h=14+(frame[14]&15)*4;source,target=struct.unpack_from('>HH',frame,h)
            if source==5353:yield DNSIncoming(frame[h+8:])


if __name__=='__main__':
    q=argparse.ArgumentParser(description=__doc__);q.add_argument('host');q.add_argument('port',type=int);q.add_argument('code')
    q.add_argument('--keep',help='Stay paired and save the test key here');q.add_argument('--pcap');a=q.parse_args()
    asyncio.run(main(a))
    if a.pcap:
        seen=[m for m in packets(a.pcap) if any(r.name=='_hap._tcp.local.' for r in m.answers())]
        check('announced on the network',bool(seen));kinds={type(r).__name__ for m in seen for r in m.answers()}
        check('complete records',{'DNSPointer','DNSService','DNSText','DNSAddress'}<=kinds and all(m.valid for m in seen),kinds)
        texts=[r.text for m in seen for r in m.answers() if type(r).__name__=='DNSText'];flags=[b'sf=1' in t for t in texts]
        check('pairing state is announced',True in flags and False in flags,flags);print('    ',texts[-1])
    sys.exit(failed)
