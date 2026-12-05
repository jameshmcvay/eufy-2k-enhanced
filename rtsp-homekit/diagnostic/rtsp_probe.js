'use strict';
// Receive-only, bounded playback check. URL comes from stdin; never log it.
const {spawnSync} = require('node:child_process');
function validate(text) {
    const target = process.env.EUFY_CAMERA_HOST;
    if (!target || !/^[a-zA-Z0-9.-]+$/.test(target))
        throw new Error('Set EUFY_CAMERA_HOST to the intended camera host');
    const url = new URL(text.trim());
    const authOK = (url.username && url.password) ||
        (process.env.EUFY_ALLOW_UNAUTHENTICATED_RTSP === '1' && !url.username && !url.password);
    if (url.protocol !== 'rtsp:' || url.hostname !== target ||
        (url.port && url.port !== '554') || url.pathname !== '/live0' ||
        !authOK || url.search || url.hash)
        throw new Error('Unexpected RTSP target');
    return url.href;
}
function summarize(result) {
    let streams = [];
    try { streams = JSON.parse(result.stdout || '{}').streams || []; } catch (_) {}
    const received = streams.map(s => ({codec:s.codec_name,width:s.width,height:s.height,
        packets:Number(s.nb_read_packets) || 0}));
    const stderr = result.stderr || '';
    return {exit_code:result.status,timeout:result.error?.code === 'ETIMEDOUT',
        video_received:received.some(s => s.width > 0 && s.packets > 0),streams:received,
        error: /404 Not Found|404 Stream Not Found/.test(stderr) ? 'stream-not-found' :
            /401 Unauthorized/.test(stderr) ? 'unauthorized' :
            result.status !== 0 ? 'probe-failed' : null,footage_saved:false};
}
function main(args) {
    const seconds = args.length === 1 ? Number(args[0]) : 5;
    if (args.length > 1 || !Number.isInteger(seconds) || seconds < 1 || seconds > 600)
        throw new Error('Duration must be 1..600 seconds');
    const url = validate(require('node:fs').readFileSync(0,'utf8'));
    const started = Date.now();
    const result = summarize(spawnSync('ffprobe',['-v','error','-rtsp_transport','tcp',
        '-read_intervals',`%+${seconds}`,'-count_packets','-show_entries',
        'stream=codec_name,width,height,nb_read_packets','-of','json',url],
        {timeout:(seconds+15)*1000,encoding:'utf8',maxBuffer:1024*1024}));
    result.elapsed_seconds = (Date.now()-started)/1000;
    // Camera media timestamps need not track wall time. This is packet proof,
    // not an endurance test; use rtsp_decode_watch.js for a wall-clock observation.
    result.requested_media_seconds = seconds;
    result.sustained_playback_verified = false;
    console.log(JSON.stringify(result));
    if (!result.video_received || result.exit_code !== 0) process.exitCode = 1;
}
if (require.main === module) {
    try { main(process.argv.slice(2)); }
    catch (_) { console.error('Probe refused or failed; credentials omitted.'); process.exitCode = 1; }
}
module.exports = {validate,summarize};
