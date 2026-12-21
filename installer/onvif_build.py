"""Build an experimental, opt-in ONVIF package; never contact a camera.

This package is deliberately separate from appfs until memory, authentication,
recorder compatibility and bounded service supervision pass on actual hardware.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tarfile
import urllib.request
from common import HERE, ROOT, Stop, require

REV='d0ca1a78fefeb47aeb0207b68ac0f56adf92bc13'
SOURCES=(
 ('onvif.tar.gz','https://codeload.github.com/roleoroleo/onvif_simple_server/tar.gz/'+REV,
  141249,'88c8b28ca2bbd2c46e752021cad830dd9567de9631dc94852c896e38466fb62f','onvif_simple_server-'+REV),
 ('libtomcrypt.tar.gz','https://codeload.github.com/libtom/libtomcrypt/tar.gz/refs/tags/v1.18.2',
  2304218,'d870fad1e31cb787c85161a8894abb9d7283c2a654a9d3d4c6d45a1eba59952c','libtomcrypt-1.18.2'),
 ('json-c.tar.gz','https://codeload.github.com/json-c/json-c/tar.gz/refs/tags/json-c-0.18-20240915',
  401874,'3112c1f25d39eca661fe3fc663431e130cc6e2f900c081738317fba49d29e298','json-c-json-c-0.18-20240915'),
)

def patch(source):
    def change(name,old,new,count=1):
        p=source/name;s=p.read_text();require(s.count(old)==count,'ONVIF patch source mismatch: '+name)
        p.write_text(s.replace(old,new))
    change('utils.c','#include <zlib.h>','#ifdef USE_ZLIB\n#include <zlib.h>\n#endif')
    # Upstream truncates valid near-capacity strings, uses a variable stack
    # buffer and falls off a non-void function. Bind this replacement to the
    # exact pinned function rather than accepting an arbitrary future body.
    utility=source/'utils.c';body=utility.read_text()
    begin=body.index('int html_escape(char *url, int max_len)')
    end=body.index('\n/**\n * Hashes a given sequence',begin)
    require(hashlib.sha256(body[begin:end].encode()).hexdigest()==
            '34235432e2b2e71cfa284a4d7713533ec398f87ee196dfcc097d67da53098362',
            'ONVIF XML escape source mismatch')
    utility.write_text(body[:begin]+'''#include "eufy_onvif_xml_escape.h"
int html_escape(char *url, int max_len) {
    return max_len > 0 ? eufy_xml_escape(url,(size_t)max_len) : -1;
}
'''+body[end:])
    shutil.copyfile(HERE/'assets/onvif_xml_escape.h',source/'eufy_onvif_xml_escape.h')
    # Sequence the pointer increment before using it in the DTD parser.
    change('ezxml/ezxml.c',"            while (*(n = ++s + strspn(s, EZXML_WS)) && *n != '>') {",
           "            while (1) {\n                ++s; n = s + strspn(s, EZXML_WS);\n                if (!*n || *n == '>') break;")
    change('utils.c','base64_decode(input, input_size, output, output_size);',
           'if (base64_strict_decode(input, input_size, output, output_size) != CRYPT_OK) *output_size = 0;')
    change('utils.c','#define SHMOBJ_PATH "/onvif_subscription"','#define SHMOBJ_PATH "/eufy_onvif_subscription"')
    change('utils.c','#define MEM_LOCK_FILE "/sub_mem_lock"','#define MEM_LOCK_FILE "/eufy_onvif_lock"')
    change('onvif_notify_server.c','#define DEFAULT_LOG_FILE "/var/log/onvif_notify_server.log"','#define DEFAULT_LOG_FILE "/dev/null"')
    change('onvif_notify_server.c','#define INOTIFY_DIR "/tmp/onvif_notify_server"','#define INOTIFY_DIR (getenv("EUFY_ONVIF_RUNTIME") ? getenv("EUFY_ONVIF_RUNTIME") : "/nonexistent-eufy-onvif-runtime")')
    change('utils.c','        fprintf(stdout, "Status: 500 Internal Server Error\\r\\n");','        fprintf(stdout, "HTTP/1.1 500 Internal Server Error\\r\\n");')
    change('utils.c','    fprintf(stdout, "Content-type: application/soap+xml\\r\\n");','    if (!g_last_response_was_soap_fault) fprintf(stdout, "HTTP/1.1 200 OK\\r\\n");\n    fprintf(stdout, "Content-type: application/soap+xml\\r\\n");')
    change('wsd_simple_server.c','#define DEFAULT_LOG_FILE     "/var/log/wsd_simple_server.log"','#define DEFAULT_LOG_FILE     "/dev/null"')
    change('wsd_simple_server.c','        if (v6_ok) {','        if (0 && v6_ok) {')
    change('wsd_simple_server.c','        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));','        if (!if_name || setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, if_name, strlen(if_name)+1)) exit(EXIT_FAILURE);\n        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));')
    change('wsd_simple_server.c','            mreq4.imr_interface.s_addr = INADDR_ANY;','            inet_pton(AF_INET, address, &mreq4.imr_interface);\n            if (setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &mreq4.imr_interface, sizeof(mreq4.imr_interface))) exit(EXIT_FAILURE);')
    # Do not unlink a semaphore while other CGI processes still hold it.
    change('utils.c','        sem_unlink(MEM_LOCK_FILE);','        /* The service supervisor owns semaphore cleanup. */')
    # Bound parser suffix comparisons and malformed-document traversal.
    change('ezxml_wrapper.c','    xml = root_xml->child;', '    if (!root_xml) return NULL;\n    xml = root_xml->child;',2)
    change('ezxml_wrapper.c','    if (go_to_parent) return NULL;', '    if (!xml || go_to_parent) return NULL;',4)
    change('ezxml_wrapper.c','if (strcmp(first_node, &(xml->name)[len - 5]) == 0)',
           'if (len >= 5 && strcmp(first_node, &(xml->name)[len - 5]) == 0)')
    for a,b,n in [('px->name','first_node',2),('xml->name','name_copy',2)]:
        change('ezxml_wrapper.c',f'if (strcmp({b}, &({a})[strlen({a}) - strlen({b})]) == 0)',
               f'if (strlen({a}) >= strlen({b}) && strcmp({b}, &({a})[strlen({a}) - strlen({b})]) == 0)',n)
    change('onvif_simple_server.c','#define DEFAULT_LOG_FILE "/var/log/onvif_simple_server.log"','#define DEFAULT_LOG_FILE "/dev/null"')
    change('onvif_simple_server.c','    rotate_log();','    /* Never persist request/credential diagnostics. */')
    change('onvif_simple_server.c','    username_token_t security;','    username_token_t security = {0};')
    change('onvif_simple_server.c','int main(int argc, char ** argv)',
           '#include "eufy_onvif_guard.h"\n\nint main(int argc, char **argv)')
    change('onvif_simple_server.c','    // Warning: init_xml changes the input string',
           '''    if (input_size >= sizeof(input_buffer) || memchr(input, 0, input_size) ||
            strstr(input, "<!") || !service_ctx.user || !service_ctx.password) return 2;
    // Warning: init_xml changes the input string''')
    # Home Assistant checks the SOAP reason case-sensitively before falling
    # back to the serial number. Keep the method blocked and both fault codes.
    change('onvif_simple_server.c','    log_debug("Method: %s", method);',
           '''    if (!eufy_method_allowed(prog_name, method)) {
        if (method && !strcmp(prog_name, "device_service") && !strcmp(method, "GetNetworkInterfaces")) {
            send_fault(prog_name, "Receiver", "ter:ActionNotSupported", "ter:NotSupported",
                       "Optional action not implemented", "The requested action is not implemented by the device.");
        } else {
            send_action_not_supported_fault(prog_name);
        }
        close_xml(); fclose(fLog); return 0;
    }
    log_debug("Method: %s", method);''')
    change('onvif_simple_server.c','                    b64_decode((unsigned char *) security.nonce, strlen(security.nonce), nonce, &nonce_size);',
           '''                    b64_decode((unsigned char *) security.nonce, strlen(security.nonce), nonce, &nonce_size);
                    if (nonce_size < 16 || nonce_size > 64) auth_error = 3;''')
    change('onvif_simple_server.c','    if ((strcasecmp("device_service", prog_name) == 0) &&',
           '''    if (!auth_error && security.enable && !eufy_nonce_fresh(security.created, security.nonce)) auth_error = 10;
    if ((strcasecmp("device_service", prog_name) == 0) &&''')
    change('onvif_simple_server.c',' || (strcasecmp("GetUsers", method) == 0)','')
    # Media1 has no HEVC encoding enum. The upstream helper silently labels it
    # H264; refuse that service on our single HEVC profile instead. Media2 and
    # events remain available, through the same authentication checks.
    change('onvif_simple_server.c','    if (auth_error == 0) {\n\n',
           '''    if (auth_error == 0) {
        if (!strcmp(prog_name, "media_service") && service_ctx.profiles_num == 1 &&
                service_ctx.profiles[0].type == H265) {
            send_action_not_supported_fault(prog_name);
            close_xml(); fclose(fLog); return 0;
        }

''')
    shutil.copyfile(HERE/'assets/onvif_guard.h',source/'eufy_onvif_guard.h')
    from onvif_events import patch_events
    patch_events(source)
    from onvif_subscription import patch_subscription
    patch_subscription(source)
    from onvif_media import patch_audio
    patch_audio(source)

def local_sources():
    names=['installer/onvif_build.py','installer/onvif_events.py','installer/onvif_media.py','installer/assets/onvif_audio_metadata.h','installer/assets/onvif_xml_escape.h','installer/assets/onvif_queue.h','installer/assets/onvif_service.sh','installer/assets/onvif_config.awk','installer/assets/onvif_guard.h','installer/assets/onvif_http.c',
           'installer/assets/onvif_trial.c','rtsp-homekit/diagnostic/motion_event_source.c']
    names += ['installer/onvif_subscription.py','installer/assets/onvif_subscription.h']
    return {name:hashlib.sha256((ROOT/name).read_bytes()).hexdigest() for name in names}

def build(output,cache,zig):
    output=output.resolve();cache=cache.resolve();zig=zig.resolve()
    require(zig.is_file(),'Pinned Zig 0.14.1 is required.')
    require(subprocess.check_output([str(zig),'version'],text=True).strip()=='0.14.1','Use the installer’s Zig 0.14.1 toolchain.')
    require(not output.exists(),'Choose a new output directory; existing builds are preserved.')
    output.mkdir(parents=True,mode=0o700);cache.mkdir(parents=True,exist_ok=True,mode=0o700)
    work=output/'work';work.mkdir();env={**os.environ,'SOURCE_DATE_EPOCH':'1784813578'}
    def run(args,**kw):subprocess.run(list(map(str,args)),check=True,env=env,**kw)
    for name,url,size,digest,_ in SOURCES:
        path=cache/name
        if not path.exists():
            tmp=cache/(name+'.download');urllib.request.urlretrieve(url,tmp)
            require(tmp.stat().st_size==size and hashlib.sha256(tmp.read_bytes()).hexdigest()==digest,'ONVIF source download checksum mismatch.')
            tmp.replace(path)
        require(path.stat().st_size==size and hashlib.sha256(path.read_bytes()).hexdigest()==digest,'ONVIF source cache checksum mismatch.')
        with tarfile.open(path) as t:t.extractall(work,filter='data')
    source=work/SOURCES[0][4];tom=work/SOURCES[1][4];js=work/SOURCES[2][4]
    patch(source)
    cc=[str(zig),'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float']
    for name,cmd in [('cc',cc),('ar',[str(zig),'ar']),('ranlib',[str(zig),'ranlib'])]:
        p=work/name;p.write_text('#!/bin/sh\nexec '+shlex.join(cmd)+' "$@"\n');p.chmod(0o700)
    jb=work/'json-build';ji=work/'json-install'
    flags=['-Oz','-ffunction-sections','-fdata-sections','-ffile-prefix-map='+str(work)+'=.']
    run(['cmake','-S',js,'-B',jb,'-DCMAKE_POLICY_VERSION_MINIMUM=3.5','-DCMAKE_SYSTEM_NAME=Linux',
         '-DCMAKE_SYSTEM_PROCESSOR=mips','-DCMAKE_C_COMPILER='+str(work/'cc'),'-DCMAKE_AR='+str(work/'ar'),
         '-DCMAKE_RANLIB='+str(work/'ranlib'),'-DCMAKE_C_FLAGS='+shlex.join(flags),'-DCMAKE_BUILD_TYPE=MinSizeRel',
         '-DBUILD_APPS=OFF','-DBUILD_SHARED_LIBS=OFF','-DBUILD_TESTING=OFF','-DDISABLE_WERROR=ON',
         '-DDISABLE_BSYMBOLIC=ON','-DENABLE_THREADING=OFF','-DCMAKE_INSTALL_PREFIX='+str(ji)])
    run(['cmake','--build',jb,'-j4']);run(['cmake','--install',jb])
    package=output/'package';package.mkdir()
    inc=['-I'+str(tom/'src/headers'),'-I'+str(ji/'include'),'-DLTC_NOTHING','-DLTC_SHA1','-DLTC_BASE64','-DLTC_NO_TEST','-DARGTYPE=4','-D_GNU_SOURCE']
    crypto=[tom/x for x in ('src/hashes/sha1.c','src/misc/base64/base64_encode.c','src/misc/base64/base64_decode.c')]
    common=['conf.c','utils.c','log.c','ezxml_wrapper.c','ezxml/ezxml.c']
    for name,files in [('onvif_simple_server',['onvif_simple_server.c','device_service.c','media_service.c','media2_service.c','ptz_service.c','events_service.c','deviceio_service.c','fault.c',*common]),
                       ('onvif_notify_server',['onvif_notify_server.c',*common]),
                       ('wsd_simple_server',['wsd_simple_server.c','utils.c','log.c','ezxml_wrapper.c','ezxml/ezxml.c'])]:
        run([*cc,*flags,'-static','-s','-Wl,--gc-sections','-Wl,--build-id=none',*inc,
             *[source/f for f in files],*crypto,ji/'lib/libjson-c.a','-pthread','-lm','-o',package/name],cwd=source)
    run([*cc,'-Oz','-static','-s','-Wl,--build-id=none',ROOT/'rtsp-homekit/diagnostic/motion_event_source.c','-o',package/'motion-event-source'])
    run([*cc,'-Oz','-static','-s','-Wl,--build-id=none',HERE/'assets/onvif_http.c','-o',package/'onvif-http'])
    run([*cc,'-Oz','-static','-s','-Wl,--build-id=none',HERE/'assets/onvif_trial.c','-o',package/'onvif-trial'])
    for directory in source.glob('*_files'):shutil.copytree(directory,package/directory.name)
    for src,name in [(source/'LICENSE','ONVIF-COPYING'),(tom/'LICENSE','LIBTOMCRYPT-LICENSE'),(js/'COPYING','JSON-C-COPYING')]:shutil.copyfile(src,package/name)
    files={str(p.relative_to(package)):hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(package.rglob('*')) if p.is_file()}
    report={'schema':1,'experimental':True,'installed':False,'network_listener_started':False,
            'upstream_revision':REV,'local_sources':local_sources(),'total_file_bytes':sum(p.stat().st_size for p in package.rglob('*') if p.is_file()),
            'files':files,'sources':[{'url':url,'sha256':digest} for _,url,_,digest,_ in SOURCES]}
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k not in ('files','sources')},indent=2))
    return report

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--cache',type=Path,default=ROOT/'rtsp-homekit/diagnostic/work/onvif-build')
    p.add_argument('--zig',type=Path,required=True);a=p.parse_args()
    try:build(a.output,a.cache,a.zig)
    except (Stop,subprocess.CalledProcessError) as e:p.exit(1,str(e)+'\n')
