'use strict';
// Decode both streams to numeric frame records; discard checksums and never
// write media or print raw FFmpeg diagnostics (which can contain credentials).
const fs=require('node:fs');
const {spawn}=require('node:child_process');
// Windows has no SIGINT for other programs: kill() would end FFmpeg before its last results.
const WINDOWS=process.platform==='win32';
const {performance}=require('node:perf_hooks');
const {validate}=require('./rtsp_probe');
const {FrameCrc}=require('./rtsp_framecrc');
function videoDimensions(line){
  const m=/Stream #\d+:\d+[^\r\n]*Video: (?:h264|hevc)[^\r\n]*?\b(\d{2,5})x(\d{2,5})\b/.exec(line);
  return m?{width:Number(m[1]),height:Number(m[2])}:null;
}
function windowExitAccepted(reason,code,signal){
  // FFmpeg handles our SIGINT by exiting with 255. A hung decoder killed by
  // the fallback timer must not pass just because it previously made frames.
  return reason==='wall-window-ended'&&signal===null&&(code===0||code===255);
}
class ObservationClock {
  constructor(monotonicMs,wallMs){
    if(!Number.isFinite(monotonicMs)||!Number.isFinite(wallMs))throw Error('invalid host clocks');
    this.firstMono=this.previousMono=monotonicMs;this.firstWall=wallMs;
    this.maxPause=0;this.maxDivergence=0;this.valid=true;
  }
  sample(monotonicMs,wallMs){
    if(!Number.isFinite(monotonicMs)||!Number.isFinite(wallMs)||monotonicMs<this.previousMono){this.valid=false;return false;}
    this.maxPause=Math.max(this.maxPause,monotonicMs-this.previousMono);
    this.maxDivergence=Math.max(this.maxDivergence,Math.abs((wallMs-this.firstWall)-(monotonicMs-this.firstMono)));
    this.previousMono=monotonicMs;
    // A delayed event loop or host suspension invalidates client-observed
    // continuity even if queued media is delivered immediately after wake.
    if(this.maxPause>5000||this.maxDivergence>5000)this.valid=false;
    return this.valid;
  }
  summary(){return {continuous_observation:this.valid,
    maximum_callback_pause_ms:Math.round(this.maxPause),maximum_clock_divergence_ms:Math.round(this.maxDivergence),
    tolerance_ms:5000,scope:'Host callback scheduling and paired clocks; interruption is not proof of camera failure, and this does not measure rendered playback.'};}
}
function networkErrorKinds(line){
  return [
    ['connection-refused', /Connection refused/i],
    ['connection-timeout', /Connection timed out|Operation timed out/i],
    ['stream-not-found', /404 (?:Stream )?Not Found/i],
    ['unauthorized', /401 Unauthorized/i],
  ].filter(([,pattern])=>pattern.test(line)).map(([kind])=>kind);
}
function decoderErrorKinds(line){
  return [
    ['decode-failure', /Error while decoding|Error submitting|Invalid data found|Prediction is not allowed|Reserved bit set|Number of bands|decode_slice_header error|corrupt decoded frame|Error while opening decoder|The cu_qp_delta -?\d+ is outside the valid range/i],
    ['missing-reference', /Could not find ref with POC|Missing reference picture|reference picture missing|co located POCs unavailable|mmco: unref short failure/i],
    ['concealed-damage', /concealing \d+ DC|concealing \d+.*errors|corrupt input packet|Invalid NAL unit|Error parsing NAL unit|PPS id out of range|SPS unavailable|non-existing PPS|Skipping invalid undecodable NALU/i],
  ].filter(([,pattern])=>pattern.test(line)).map(([kind])=>kind);
}
// Level tags catch FFmpeg errors outside our named decoder cases. Keep only
// categories/counters: raw stderr can contain the authenticated input URL.
// A new client first receives buffered video in one burst, and the decoder
// flushes its delayed frames at the end; the rate is counted between the two.
class SteadyRate {
  constructor(skipMs=5000){this.skip=skipMs;this.first=this.last=null;this.frames=0;}
  add(ms){if(this.first===null)this.first=ms;else if(ms>=this.first+this.skip)this.frames++;this.last=ms;}
  summary(){const span=this.first===null?0:Math.max(0,this.last-this.first-this.skip);
    return {steady_video_frames:this.frames,steady_seconds:Math.round(span)/1000};}
}
// FFmpeg's volumedetect reports the decoded level once, as the stream closes.
class AudioLevel {
  constructor(){this.mean=this.peak=null;}
  add(line){const m=/\[Parsed_volumedetect_\d+ @ [^\]]*\][^\r\n]*\b(mean|max)_volume: (-?\d+(?:\.\d+)?) dB/.exec(line);
    if(m)this[m[1]==='max'?'peak':'mean']=Number(m[2]);}
  summary(){return {audio_mean_db:this.mean,audio_peak_db:this.peak};}
}
class DecodeDiagnostics {
  constructor(){this.decoderErrors=0;this.ffmpegErrors=0;this.timestampErrors=0;this.networkErrors=0;
    this.decoderErrorCounts={};this.networkErrorCounts={};this.rtspMethodFailures={};}
  add(line){
    if(/\[(?:error|fatal|panic)\]/i.test(line))this.ffmpegErrors++;
    const decoded=decoderErrorKinds(line);
    if(decoded.length){this.decoderErrors++;for(const kind of decoded)this.decoderErrorCounts[kind]=(this.decoderErrorCounts[kind]||0)+1;}
    if(/non monotonically increasing|non-monotonous DTS/i.test(line))this.timestampErrors++;
    const network=networkErrorKinds(line);
    if(network.length){this.networkErrors++;for(const kind of network)this.networkErrorCounts[kind]=(this.networkErrorCounts[kind]||0)+1;}
    // Retain the failing protocol phase, not FFmpeg's raw line or input URL.
    // A DESCRIBE readiness failure differs from rejection during SETUP/PLAY.
    const method=/\bmethod (OPTIONS|DESCRIBE|SETUP|PLAY|PAUSE|TEARDOWN) failed:\s*([45][0-9]{2})(?:\s|$)/.exec(line);
    if(method){const key=method[1]+':'+method[2];this.rtspMethodFailures[key]=(this.rtspMethodFailures[key]||0)+1;}
  }
  summary(){return {decoder_errors:this.decoderErrors,decoder_error_counts:{...this.decoderErrorCounts},
    ffmpeg_errors:this.ffmpegErrors,timestamp_errors:this.timestampErrors,
    network_errors:this.networkErrors,network_error_counts:{...this.networkErrorCounts},
    rtsp_method_failures:{...this.rtspMethodFailures}};}
  failed(){return !!(this.decoderErrors||this.ffmpegErrors||this.timestampErrors||this.networkErrors||Object.keys(this.rtspMethodFailures).length);}
}
function frameTimestamp(line){
  if(!/\[Parsed_showinfo_/.test(line))return null;
  const m=/\bn:\s*\d+\s+pts:\s*-?\d+\s+pts_time:\s*(-?[\d.]+(?:e[+-]?\d+)?)/i.exec(line);
  const value=m?Number(m[1]):NaN;
  return Number.isFinite(value)?value:null;
}
function packetTimestamp(line){
  if(!/\bdemuxer -> .*\btype:video\b/.test(line))return null;
  const m=/\bpkt_pts_time:\s*(-?[\d.]+(?:e[+-]?\d+)?)(?:\s|$)/i.exec(line);
  const value=m?Number(m[1]):NaN;
  return Number.isFinite(value)?value:null;
}
class FrameTiming {
  constructor(expectedFps=25){
    if(![20,25].includes(expectedFps))throw Error('expected frame rate must be 20 or 25');
    this.expectedFps=expectedFps;
    this.previous=null;this.deltas=[];this.nonIncreasing=0;this.largestGaps=[];
  }
  add(pts,observedMs=null){
    if(this.previous!==null){const delta=(pts-this.previous)*1000;
      if(delta<=0)this.nonIncreasing++;else this.deltas.push(delta);
      if(delta>60.001){
        this.largestGaps.push({previous_pts_seconds:this.previous,pts_seconds:pts,
          gap_ms:Math.round(delta*1000)/1000,
          observed_elapsed_seconds:Number.isFinite(observedMs)?Math.round(observedMs)/1000:null});
        this.largestGaps.sort((a,b)=>b.gap_ms-a.gap_ms);
        this.largestGaps.length=Math.min(this.largestGaps.length,12);
      }}
    this.previous=pts;
  }
  summary(){
    const d=[...this.deltas].sort((a,b)=>a-b),n=d.length;
    const quantile=p=>n?Math.round(d[Math.min(n-1,Math.ceil(n*p)-1)]*1000)/1000:null;
    const expected=d.filter(x=>Math.abs(x-40)<=2.001).length;
    const targetInterval=1000/this.expectedFps;
    const target=d.filter(x=>Math.abs(x-targetInterval)<=2.001).length;
    const tolerated=d.filter(x=>Math.abs(x-targetInterval)<=6.001).length;
    const over200=d.filter(x=>x>200.001).length;
    const allowance=Math.ceil(5*n*targetInterval/3600000);
    return {scope:'decoded media timestamps; not network arrival jitter',intervals:n,
      non_increasing:this.nonIncreasing,p50_ms:quantile(.5),p95_ms:quantile(.95),p99_ms:quantile(.99),
      max_ms:quantile(1),min_ms:quantile(1/(n||1)),gaps_over_80ms:d.filter(x=>x>80.001).length,
      largest_gaps:this.largestGaps.map(gap=>({...gap})),
      gap_observation_scope:'host receipt of timing records; not network arrival or rendered latency',
      near_25fps_fraction:n?expected/n:null,
      near_25fps_intervals:expected,off_25fps_intervals:n-expected,
      cadence_criterion:'at least 250 intervals, all within 40±2 ms, no repeated/backward timestamps',
      steady_25fps:n>=250&&!this.nonIncreasing&&expected===n,
      expected_fps:this.expectedFps,target_interval_ms:targetInterval,
      near_target_fraction:n?target/n:null,
      near_target_intervals:target,off_target_intervals:n-target,
      target_cadence_criterion:`at least 250 intervals, all within ${targetInterval}±2 ms, no repeated/backward timestamps`,
      steady_target_fps:n>=250&&!this.nonIncreasing&&target===n,
      // Tolerates 6 ms deviations and rare single dropped frames; long gaps and timestamp faults still fail.
      intervals_over_200ms:over200,off_target_allowance:allowance,
      minor_deviation_intervals:tolerated-target,bounded_off_target_intervals:n-tolerated,
      bounded_cadence_criterion:`at least 250 intervals, none over 200 ms, at most five per hour (rounded up) outside ${targetInterval}±6 ms, no repeated/backward timestamps`,
      bounded_target_fps:n>=250&&!this.nonIncreasing&&!over200&&n-tolerated<=allowance};
  }
}
// Compare audio PTS with the duration of the preceding frame/packet. This can
// expose delivery-clock discontinuities that successful decoding would hide.
// Continuous PTS alone cannot establish physical capture continuity or lip-sync.
class AudioTiming {
  constructor(){this.rate=null;this.first=null;this.end=null;this.samples=0;this.records=0;
    this.gaps=0;this.overlaps=0;this.largeGaps=0;this.largeOverlaps=0;this.maxGap=0;this.maxOverlap=0;this.events=[];}
  add(pts,samples,rate,observedMs=null){
    if(!Number.isFinite(pts)||!Number.isSafeInteger(samples)||samples<=0||
       !Number.isSafeInteger(rate)||rate<=0||(this.rate!==null&&this.rate!==rate))throw Error('invalid audio clock');
    this.rate=rate;
    if(this.end!==null){
      const delta=pts-this.end;
      // Allow one sample of rational conversion/rounding, never an audio frame.
      if(Math.abs(delta)>1/rate+1e-9){
        if(delta>0){this.gaps++;if(delta>.001+1e-9)this.largeGaps++;this.maxGap=Math.max(this.maxGap,delta);}
        else {this.overlaps++;if(-delta>.001+1e-9)this.largeOverlaps++;this.maxOverlap=Math.max(this.maxOverlap,-delta);}
        this.events.push({pts_seconds:pts,delta_ms:Math.round(delta*1e6)/1000,
          observed_elapsed_seconds:Number.isFinite(observedMs)?Math.round(observedMs)/1000:null});
        this.events.sort((a,b)=>Math.abs(b.delta_ms)-Math.abs(a.delta_ms));this.events.length=Math.min(this.events.length,12);
      }
    }else this.first=pts;
    this.end=pts+samples/rate;this.samples+=samples;this.records++;
  }
  summary(){return {scope:'audio media PTS versus sample durations; not physical capture continuity or A/V synchronization',
    records:this.records,sample_rate:this.rate,samples:this.samples,
    forward_gaps:this.gaps,overlaps:this.overlaps,comparison_tolerance:'one sample',
    gaps_over_1ms:this.largeGaps,overlaps_over_1ms:this.largeOverlaps,
    quantization_note:'Sub-millisecond PTS differences can result from camera millisecond timestamp rounding; counted separately, never rewritten.',
    max_gap_ms:Math.round(this.maxGap*1e6)/1000,
    max_overlap_ms:Math.round(this.maxOverlap*1e6)/1000,
    pts_span_minus_samples_ms:this.records?Math.round((this.end-this.first-this.samples/this.rate)*1e6)/1000:null,
    largest_discontinuities:this.events.map(e=>({...e}))};}
}
function frameObservation(pts,elapsedMs,monotonicUs){
  if(!Number.isFinite(pts)||!Number.isFinite(elapsedMs)||elapsedMs<0||
      !Number.isSafeInteger(monotonicUs)||monotonicUs<0)throw Error('invalid frame observation');
  return {event:'decoded_video',pts_seconds:pts,observed_elapsed_seconds:elapsedMs/1000,
    host_monotonic_us:monotonicUs};
}
async function main(){
  const seconds=Number(process.argv[2]);
  if(process.argv.length!==3||!Number.isInteger(seconds)||seconds<30||seconds>3600)throw Error('duration');
  const url=validate(fs.readFileSync(0,'utf8'));
  const started=performance.now(),hostClock=new ObservationClock(started,Date.now());let video=0,audio=0,samples=0,lastVideo=0,lastAudio=0,lastReport=0;
  let pendingOut='',pendingPackets='',pendingAudioPackets='',pendingErr='',reason=null,timingErrors=0,killTimer;
  const diagnostics=new DecodeDiagnostics();const level=new AudioLevel();
  const expectedFps=Number(process.env.EUFY_EXPECTED_FPS??'25');
  let dimensions=null,videoCodec=null,audioRate=null;const timing=new FrameTiming(expectedFps);const steady=new SteadyRate();
  // Explicit bench mode: retain numeric compressed timestamps only, never raw logs.
  // Packet PTS may have a different origin from decoded/filter PTS.
  const packets=process.env.EUFY_PACKET_TIMING==='1'?new FrameTiming(expectedFps):null;
  // Optional host-only bench trace. Numeric timing only: no pixels/checksums,
  // source URL or raw decoder diagnostics. Receipt time is not capture time.
  const frameEvents=process.env.EUFY_FRAME_EVENTS==='1';
  const decodedRecords=new FrameCrc(),packetRecords=new FrameCrc(),audioPacketRecords=new FrameCrc();
  const decodedAudio=new AudioTiming(),packetAudio=new AudioTiming();
  const child=spawn('ffmpeg',['-hide_banner',...(WINDOWS?[]:['-nostdin']),'-loglevel','repeat+level+info','-xerror','-rtsp_transport','tcp','-i',url,
    '-map','0:v:0','-map','0:a:0','-c:v','wrapped_avframe','-enc_time_base:v','1:90000','-fps_mode:v','passthrough',
    '-c:a','pcm_s16le','-af','volumedetect','-f','framecrc','pipe:1',
    ...(packets?['-map','0:v:0','-c:v','copy','-f','framecrc','pipe:3',
      '-map','0:a:0','-c:a','copy','-f','framecrc','pipe:4']:[]),'-nostats'],
    {stdio:[WINDOWS?'pipe':'ignore','pipe','pipe',...(packets?['pipe','pipe']:[])]});
  const elapsed=()=>performance.now()-started;
  function state(){return {elapsed_seconds:Math.round(elapsed())/1000,video_frames:video,...steady.summary(),audio_frames:audio,
    audio_samples:samples,video_stall_seconds:finalStallSeconds(stoppedStall,elapsed(),lastVideo),
    audio_stall_seconds:Math.round((elapsed()-lastAudio)/1000),...diagnostics.summary(),
    diagnostic_policy:'FFmpeg error levels and named decode damage fail validation; strict decoding enabled',
    timing_record_errors:timingErrors,video_width:dimensions?.width,
    video_height:dimensions?.height,video_codec:videoCodec,audio_rate:audioRate,...level.summary(),
    timing_observation:'dedicated framecrc muxer pipes; checksums discarded',frame_timing:timing.summary(),audio_timing:decodedAudio.summary(),
    ...(packets?{audio_packet_timing:packetAudio.summary(),packet_timing:{...packets.summary(),scope:'compressed stream-copy packet PTS; muxer may rebase origin; not RTP sequence continuity or network arrival jitter'}}:{}),
    host_observation:hostClock.summary(),footage_saved:false};}
  // Frames the decoder flushes after the stop request must not hide a stall before it.
  let stoppedStall=null;
  function stop(why){if(reason)return;reason=why;stoppedStall=elapsed()-lastVideo;
    if(WINDOWS)child.stdin.end('q');else child.kill('SIGINT');killTimer=setTimeout(()=>child.kill('SIGKILL'),3000);}
  child.stdin?.on('error',()=>{}); // Already ended by itself.
  child.stdout.on('data',chunk=>{
    pendingOut+=chunk;let lines=pendingOut.split('\n');pendingOut=lines.pop();
    try{for(const line of lines){const r=decodedRecords.parse(line);if(!r)continue;
      if(r.stream===0){video++;lastVideo=elapsed();timing.add(r.ptsSeconds,lastVideo);if(!reason)steady.add(lastVideo);
        if(frameEvents)console.log(JSON.stringify(frameObservation(r.ptsSeconds,lastVideo,
          Number(process.hrtime.bigint()/1000n))));}
      else {if(r.samples===null)throw Error('missing decoded audio format');audio++;samples+=r.samples;lastAudio=elapsed();decodedAudio.add(r.ptsSeconds,r.samples,decodedRecords.rates.get(r.stream),lastAudio);}
    }}catch{timingErrors++;stop('invalid-decoded-timing');}
    if(pendingOut.length>65536)stop('oversized-timing');
  });
  if(packets)child.stdio[3].on('data',chunk=>{
    pendingPackets+=chunk;const lines=pendingPackets.split('\n');pendingPackets=lines.pop();
    try{for(const line of lines){const r=packetRecords.parse(line);if(r){if(r.stream!==0)throw Error('unexpected packet stream');packets.add(r.ptsSeconds,elapsed());}}}
    catch{timingErrors++;stop('invalid-packet-timing');}
    if(pendingPackets.length>65536)stop('oversized-packet-timing');
  });
  if(packets)child.stdio[4].on('data',chunk=>{
    pendingAudioPackets+=chunk;const lines=pendingAudioPackets.split('\n');pendingAudioPackets=lines.pop();
    try{for(const line of lines){const r=audioPacketRecords.parse(line);if(r){
      if(r.stream!==0||r.samples===null)throw Error('unexpected audio packet stream');
      packetAudio.add(r.ptsSeconds,r.samples,audioPacketRecords.rates.get(r.stream),elapsed());
    }}}catch{timingErrors++;stop('invalid-audio-packet-timing');}
    if(pendingAudioPackets.length>65536)stop('oversized-audio-timing');
  });
  child.stderr.on('data',chunk=>{
    pendingErr+=chunk;let lines=pendingErr.split('\n');pendingErr=lines.pop();
    for(const line of lines){
      const found=videoDimensions(line);if(found){dimensions=found;videoCodec=/Video: (h264|hevc)\b/.exec(line)[1];}
      const audioFormat=/Stream #\d+:\d+[^\r\n]*Audio: aac[^\r\n]*?\b(\d+) Hz/.exec(line);
      if(audioFormat)audioRate=Number(audioFormat[1]);
      level.add(line);
      diagnostics.add(line);
    }
    if(pendingErr.length>65536)stop('oversized-diagnostic');
  });
  const timer=setInterval(()=>{
    if(!hostClock.sample(performance.now(),Date.now())){stop('host-observation-interrupted');return;}
    const ms=elapsed();
    if(ms-lastReport>=30000){lastReport=ms;console.log(JSON.stringify({event:'heartbeat',...state()}));}
    if(ms-lastVideo>=30000||ms-lastAudio>=30000)stop('stream-stalled');
    else if(ms>=seconds*1000)stop('wall-window-ended');
  },250);
  child.on('error',()=>stop('player-launch-failed'));
  child.on('close',(code,signal)=>{
    clearInterval(timer);clearTimeout(killTimer);
    if(!hostClock.sample(performance.now(),Date.now()))reason='host-observation-interrupted';
    // A final unterminated diagnostic must not disappear at process exit.
    if(pendingErr.trim())diagnostics.add(pendingErr);
    level.add(pendingErr);
    const complete=reason==='wall-window-ended'&&video>0&&audio>0&&!pendingOut.trim()&&!pendingPackets.trim()&&!pendingAudioPackets.trim()&&(!packets||packetAudio.records>0)&&elapsed()-lastVideo<30000&&elapsed()-lastAudio<30000;
    const acceptedExit=windowExitAccepted(reason,code,signal);
    const pass=complete&&acceptedExit&&!diagnostics.failed()&&!timingErrors&&hostClock.valid;
    console.log(JSON.stringify({event:'finished',...state(),reason:reason||'early-process-exit',completed_window:complete,decoder_exit_accepted:acceptedExit,passed:pass,exit_code:code,signal}));
    if(!pass)process.exitCode=1;
  });
}
// Seconds without video: as measured at the stop request once there is one, else up to now.
function finalStallSeconds(atStopMs,nowMs,lastVideoMs){return Math.round((atStopMs??(nowMs-lastVideoMs))/1000);}
module.exports={finalStallSeconds,videoDimensions,frameTimestamp,packetTimestamp,FrameTiming,AudioTiming,networkErrorKinds,decoderErrorKinds,DecodeDiagnostics,windowExitAccepted,ObservationClock,frameObservation,SteadyRate,AudioLevel};
if(require.main===module)main().catch(()=>{console.error('Decode watcher refused or failed; credentials omitted.');process.exitCode=1;});
