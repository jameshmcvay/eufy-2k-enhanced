"""Pinned upstream patches for our two AAC-LC metadata profiles."""
from common import HERE,require
import shutil

def patch_audio(source):
    def change(name,old,new,count=1):
        p=source/name;s=p.read_text();require(s.count(old)==count,'ONVIF audio patch mismatch: '+name)
        p.write_text(s.replace(old,new))
    change('conf.c','#include \"conf.h\"','#include \"conf.h\"\nextern int eufy_template_audio48;')
    change('onvif_simple_server.h','    int adv_enable_media2;','    int eufy_audio48;\n    int adv_enable_media2;')
    change('conf.c','    service_ctx.adv_enable_media2 = 0;','    eufy_template_audio48 = service_ctx.eufy_audio48 = 0;\n    service_ctx.adv_enable_media2 = 0;',2)
    change('conf.c','        } else if (strcasecmp(param, "adv_enable_media2") == 0) {',
           '''        } else if (strcasecmp(param, "eufy_audio_profile") == 0) {
            if (!strcmp(value,"lc48")) eufy_template_audio48=service_ctx.eufy_audio48=1;
            else if (!strcmp(value,"lc16")) eufy_template_audio48=service_ctx.eufy_audio48=0;
            else return -1;
        } else if (strcasecmp(param, "adv_enable_media2") == 0) {''')
    for name in ('media_service.c','media2_service.c'):
        change(name,'snprintf(bitrate, sizeof(bitrate), "%d", 50);','snprintf(bitrate, sizeof(bitrate), "%d", service_ctx.eufy_audio48 ? 128 : 32);',3)
        change(name,'snprintf(samplerate, sizeof(samplerate), "%d", 16);','snprintf(samplerate, sizeof(samplerate), "%d", service_ctx.eufy_audio48 ? 48 : 16);',3)
    for directory,count in (('media_service_files',6),('media2_service_files',4)):
        rates=bitrates=0
        for p in (source/directory).glob('*.xml'):
            s=p.read_text();rates+=s.count('<tt:SampleRate>16</tt:SampleRate>');bitrates+=s.count('<tt:Bitrate>50</tt:Bitrate>')
            p.write_text(s.replace('<tt:SampleRate>16</tt:SampleRate>','<tt:SampleRate>%EUFY_AUDIO_RATE%</tt:SampleRate>').replace('<tt:Bitrate>50</tt:Bitrate>','<tt:Bitrate>%EUFY_AUDIO_BITRATE%</tt:Bitrate>'))
        require(rates==count and bitrates==count,'ONVIF audio template inventory mismatch')
    change('utils.c','long cat(char *out, char *filename, int num, ...)', '#include "eufy_onvif_audio_metadata.h"\nint eufy_template_audio48;\n\nlong cat(char *out, char *filename, int num, ...)')
    change('utils.c','    while (fgets(line, sizeof(line), file)) {\n        va_start(valist, num);',
           '''    while (fgets(line, sizeof(line), file)) {
        if (eufy_audio_template(line, sizeof(line), eufy_template_audio48)) { fclose(file); return -1; }
        va_start(valist, num);''')
    shutil.copyfile(HERE/'assets/onvif_audio_metadata.h',source/'eufy_onvif_audio_metadata.h')
