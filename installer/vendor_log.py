"""Keep the vendor processes' file logs off the SD card."""
from common import require

# The camera service writes its file log from the video and audio threads.
SD_RULES={
    'zx_log.conf':('default.DEBUG  "/media/mmcblk0p1/log/indoor.%d(%F).log",3MB * 5  ~ "/media/mmcblk0p1/log/indoor.%d(%F).#r.log"',
                   'default.DEBUG  "/tmp/log/indoor.log",300KB * 1  ~ "/tmp/log/indoor.#r.log"'),
    'stream_log.conf':('*.*     "/media/mmcblk0p1/log/pushMuxer.%d(%F).log", 3MB * 0 ~ "/media/mmcblk0p1/log/pushMuxer.%d(%F).#r.log"\n',''),
}


def redirect(tree):
    for name,(sd,ram) in SD_RULES.items():
        path=tree/name;body=path.read_text()
        require(body.count(sd)==1,'Unexpected vendor log configuration.')
        body=body.replace(sd,ram)
        require('/media/' not in body,'Vendor log configuration still names the SD card.')
        path.write_text(body)
    return sorted(SD_RULES)
