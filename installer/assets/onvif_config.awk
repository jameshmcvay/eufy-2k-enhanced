# Convert the native authenticated NAS config into the private RAM ONVIF config.
# Exactly one recordinfo section and one of each required field are accepted.
# The supervisor supplies the codec selected by the running boot, not the saved
# next-boot preference. Old callers without this argument retain H264 metadata.
BEGIN {if(codec=="")codec="h264"; if(codec!="h264"&&codec!="h265")bad=1;
       if(audio_profile=="")audio_profile="lc16"; if(audio_profile!="lc16"&&audio_profile!="lc48")bad=1;
       if(frame_rate=="")frame_rate="25"; if(frame_rate!~/^(20|25)$/)bad=1
       if(resolution=="")resolution="1080p"
       if(resolution=="1080p"){width=1920;height=1080;bitrate=1000}
       else if(resolution~/^2k-(1[0-9]00|2000)$/){width=2304;height=1296;bitrate=substr(resolution,4)+0}
       else bad=1}
FNR==NR {
    sub(/\r$/, "")
    if ($0 ~ /^[ \t]*[;#]/ || $0 ~ /^[ \t]*$/) next
    if ($0 ~ /^\[/) {section=$0; if(section=="[recordinfo]")sections++; next}
    if(section!="[recordinfo]")next
    pos=index($0,"="); if(!pos)next
    key=substr($0,1,pos-1); value=substr($0,pos+1)
    gsub(/^[ \t]+|[ \t]+$/, "",key); gsub(/^[ \t]+|[ \t]+$/, "",value)
    if(key ~ /^(nas_enable|nas_auth_mode|nas_auth_user|nas_auth_passwd)$/) {if(seen[key]++)bad=1; v[key]=value}
    next
}
{
    if(!checked++) {
        if(bad||sections!=1||v["nas_enable"]!="1"||v["nas_auth_mode"]!~/^[12]$/ ||
           v["nas_auth_user"]!~/^[A-Za-z0-9_]+$/||length(v["nas_auth_user"])>16 ||
           v["nas_auth_passwd"]!~/^[A-Za-z0-9]+$/||length(v["nas_auth_passwd"])<8||length(v["nas_auth_passwd"])>16)exit 1
    }
    if($0~/^user=/){print "user=" v["nas_auth_user"];next}
    if($0~/^password=/){print "password=" v["nas_auth_passwd"];next}
    if($0~/^type=/){print "type=" toupper(codec);next}
    if($0~/^adv_enable_media2=/){print "adv_enable_media2=1";next}
    if($0~/^eufy_audio_profile=/){print "eufy_audio_profile=" audio_profile;next}
    if($0~/^framerate=/){print "framerate=" frame_rate;next}
    if($0~/^width=/){print "width=" width;next}
    if($0~/^height=/){print "height=" height;next}
    if($0~/^bitrate=/){print "bitrate=" bitrate;next}
    print
}
END {if(!checked)exit 1}
