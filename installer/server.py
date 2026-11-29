"""Local update server for the first installation."""
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import secrets
import struct
import threading
import time
import zlib
from pathlib import Path
from common import require, sha

OTA_PATH='/v2/hub/ota/get_rom_version'
REFUSED=b'{"code":-1,"msg":"Installer is not serving this request","data":null}'

def validate_request(body, serial, version="2.3.2.4"):
    try:
        def unique(pairs):
            result={}
            for key,value in pairs:
                if key in result:raise ValueError('duplicate')
                result[key]=value
            return result
        request=json.loads(body,object_pairs_hook=unique)
    except (ValueError,UnicodeError):return 'invalid_json'
    if not isinstance(request,dict):return 'invalid_object'
    if request.get('sn')!=serial:return 'target_mismatch'
    if request.get('device_type')!='T84101':return 'family_mismatch'
    if version not in ('2.3.2.4','2.3.2.6') or request.get('current_version_name')!=version:return 'version_mismatch'
    return None

def package(build,network, *, source_version="2.3.2.4"):
    require(source_version in ("2.3.2.4","2.3.2.6"), "Unreviewed source firmware.")
    offered="2.3.2.7" if source_version=="2.3.2.6" else "2.3.2.5"
    app=Path(build['image']);kernel=Path(build['kernel'])
    require(sha(app)==build['sha256'] and sha(kernel)==build['kernel_sha256'],'Build artifacts changed.')
    a=app.read_bytes();k=kernel.read_bytes()
    require(a[:4]==b'hsqs' and len(a)==build['bytes'] and len(a)<=0xe00000-512*1024,'Invalid appfs image.')
    require(len(k)>=64 and struct.unpack_from('>I',k)[0]==0x27051956,'Invalid kernel image.')
    header=bytearray(k[:64]);crc=struct.unpack_from('>I',header,4)[0];header[4:8]=bytes(4)
    require(zlib.crc32(header)==crc and struct.unpack_from('>I',k,12)[0]==len(k)-64 and zlib.crc32(k[64:])==struct.unpack_from('>I',k,24)[0],'Kernel CRC mismatch.')
    prefix='/installer/'+secrets.token_hex(16)
    files={prefix+'/appfs.img':a,prefix+'/uImage':k,prefix+'/package.ota':b'ota'}
    def info(name):
        route=prefix+'/'+name;blob=files[route]
        return {'file_path':network['server_url']+route,'file_size':len(blob),'file_md5':hashlib.md5(blob).hexdigest()}
    response={'code':0,'msg':'Succeed.','data':{'device_type':'T84101','rom_version_name':offered,'force_upgrade':True,
       'full_package':info('package.ota'),'introduction':'Owner-installed native streaming profile; vendor 2.3.2.4 base; profile initially disabled.',
       'children':[{'device_type':kind,'rom_version_name':offered,'force_upgrade':True,'full_package':info(name)}
                   for kind,name in [('T84101_uImage','uImage'),('T84101_app','appfs.img')]]}}
    return json.dumps(response,separators=(',',':')).encode(),files

class Server(ThreadingHTTPServer):
    daemon_threads=True
    allow_reuse_address=False
    def __init__(self,address,*,camera,serial,metadata=None,files=None,seconds=600,on_event=None,version="2.3.2.4"):
        require(version in ("2.3.2.4","2.3.2.6"), "Unreviewed source firmware.")
        self.version=version
        self.camera=camera;self.serial=serial;self.metadata=metadata;self.files=files or {}
        self.deadline=time.monotonic()+seconds;self.metadata_open=True;self.delivered=set()
        self.matched=threading.Event();self.complete=threading.Event();self.lock=threading.RLock()
        self.request_metadata=None;self.callback=on_event or (lambda *a,**k:None)
        super().__init__(address,Handler)
    def event(self,event,**fields):
        with self.lock:self.callback(event,**fields)

class Handler(BaseHTTPRequestHandler):
    protocol_version='HTTP/1.0'
    def log_message(self,*args):pass
    def setup(self):super().setup();self.connection.settimeout(8)
    def respond(self):
        body=REFUSED;status=503;kind='refused'
        s=self.server
        if self.client_address[0]!=s.camera or time.monotonic()>=s.deadline:
            return self.send_body(status,body,kind)
        if self.path==OTA_PATH and self.command=='POST':
            reason=None
            try:
                lengths=self.headers.get_all('Content-Length',[])
                if self.headers.get('Transfer-Encoding'):reason='unsupported_transfer_encoding'
                elif len(lengths)!=1:reason='invalid_length'
                else:
                    n=int(lengths[0])
                    if not 0<n<=8192:reason='invalid_length'
                    else:
                        request_body=self.rfile.read(n)
                        reason='incomplete_body' if len(request_body)!=n else validate_request(request_body,s.serial,s.version)
            except (ValueError,TimeoutError,OSError):reason='request_read_failed'
            if reason:
                s.event('update_request_refused',reason=reason)
                return self.send_body(status,body,kind)
            with s.lock:
                s.request_metadata={'device_type':'T84101','current_version_name':s.version,'target_matches':True}
                s.matched.set();s.event('target_update_request',**s.request_metadata)
                if s.metadata and s.metadata_open:status,body,kind=200,s.metadata,'metadata'
        elif self.command in ('GET','HEAD') and self.path in s.files:
            if s.matched.is_set():status,body,kind=200,s.files[self.path],'payload'
        self.send_body(status,body,kind)
    def send_body(self,status,body,kind):
        try:
            self.send_response(status);self.send_header('Content-Length',str(len(body)))
            self.send_header('Content-Type','application/octet-stream' if kind=='payload' else 'application/json')
            self.send_header('Connection','close');self.send_header('Cache-Control','no-store');self.end_headers()
            if self.command!='HEAD':self.wfile.write(body);self.wfile.flush()
        except (BrokenPipeError,ConnectionResetError,TimeoutError):
            self.server.event('transfer_interrupted',kind=kind);return
        if kind=='payload' and self.command=='GET':
            s=self.server
            with s.lock:
                s.delivered.add(self.path)
                if all(any(p.endswith('/'+name) for p in s.delivered) for name in ('uImage','appfs.img')):
                    s.metadata_open=False;s.complete.set()
                s.event('payload_sent',bytes=len(body),sha256=hashlib.sha256(body).hexdigest())
        elif kind=='metadata':self.server.event('metadata_sent',sha256=hashlib.sha256(body).hexdigest())
    do_GET=respond
    do_POST=respond
    do_HEAD=respond
    do_PUT=respond
    do_DELETE=respond
    do_OPTIONS=respond
