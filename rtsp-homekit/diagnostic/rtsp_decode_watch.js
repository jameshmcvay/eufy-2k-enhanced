#!/usr/bin/env node
// Decode an RTSP stream for a bounded time and report what arrived.
//
// Usage: printf '%s' "$URL" | node rtsp_decode_watch.js SECONDS
// The URL is read from stdin so credentials never appear in the process list.
// Counting starts WARMUP_MS after the first frame, to leave out the burst of
// frames FFmpeg buffered while probing the stream.
// Prints one JSON object per line; the last has event "finished". Nothing is
// saved: FFmpeg decodes every frame and writes only per-frame checksums to a
// pipe, which this script counts. Player stderr, the URL and credentials are
// never printed.
//
// Environment: EUFY_EXPECTED_FPS (default 25),
// EUFY_ALLOW_UNAUTHENTICATED_RTSP ('1' permits a URL without credentials).
'use strict';
const { spawn } = require('child_process');

const seconds = Number(process.argv[2]);
if (!Number.isInteger(seconds) || seconds < 1 || seconds > 3600) {
  console.log(JSON.stringify({ event: 'finished', passed: false, reason: 'invalid-duration' }));
  process.exit(2);
}
const expectedFps = Number(process.env.EUFY_EXPECTED_FPS || 25);
const CONNECT_TIMEOUT_MS = 10000;
// FFmpeg releases the packets it read while probing the stream in one burst.
// Counting starts this long after the first frame so the burst is excluded.
const WARMUP_MS = 3000;

function emit(row) { process.stdout.write(JSON.stringify(row) + '\n'); }

let input = '';
process.stdin.setEncoding('utf8');
process.stdin.on('data', (d) => { input += d; });
process.stdin.on('end', () => run(input.trim()));

function run(url) {
  let parsed;
  try { parsed = new URL(url); } catch { parsed = null; }
  if (!parsed || parsed.protocol !== 'rtsp:') {
    emit({ event: 'finished', passed: false, reason: 'invalid-url' });
    process.exit(2);
  }
  if (!parsed.username && process.env.EUFY_ALLOW_UNAUTHENTICATED_RTSP !== '1') {
    emit({ event: 'finished', passed: false, reason: 'credentials-required' });
    process.exit(2);
  }

  const ffmpeg = spawn('ffmpeg', [
    '-hide_banner', '-nostdin', '-nostats', '-loglevel', 'info',
    '-rtsp_transport', 'tcp', '-analyzeduration', '1000000', '-probesize', '1000000', '-i', url,
    '-map', '0:v:0', '-map', '0:a:0?',
    '-flush_packets', '1', '-f', 'framecrc', '-',
  ], { stdio: ['ignore', 'pipe', 'pipe'] });

  const info = { video_codec: null, video_width: null, video_height: null, audio_codec: null, audio_rate: null };
  const tb = {};
  let videoFrames = 0, audioFrames = 0, decodeErrors = 0, warmupFrames = 0;
  let firstFrameAt = null, startAt = null, stopAt = null, finished = false, timer = null;
  const videoPts = [];

  let errBuf = '';
  ffmpeg.stderr.setEncoding('utf8');
  ffmpeg.stderr.on('data', (chunk) => {
    errBuf += chunk;
    let i;
    while ((i = errBuf.indexOf('\n')) >= 0) {
      const line = errBuf.slice(0, i); errBuf = errBuf.slice(i + 1);
      let m;
      if ((m = line.match(/Stream #0:\d+.*?: Video: (\w+)/)) && !info.video_codec) {
        info.video_codec = m[1];
        const s = line.match(/, (\d{2,5})x(\d{2,5})[ ,]/);
        if (s) { info.video_width = Number(s[1]); info.video_height = Number(s[2]); }
      } else if ((m = line.match(/Stream #0:\d+.*?: Audio: (\w+)/)) && !info.audio_codec) {
        info.audio_codec = m[1];
        const r = line.match(/, (\d+) Hz/);
        if (r) info.audio_rate = Number(r[1]);
      } else if (firstFrameAt !== null && /error|corrupt|concealing|non-existing|missing picture/i.test(line)) {
        decodeErrors += 1;
      }
    }
  });

  let outBuf = '';
  ffmpeg.stdout.setEncoding('utf8');
  ffmpeg.stdout.on('data', (chunk) => {
    outBuf += chunk;
    let i;
    while ((i = outBuf.indexOf('\n')) >= 0) {
      const line = outBuf.slice(0, i); outBuf = outBuf.slice(i + 1);
      if (finished) continue;
      let m;
      if ((m = line.match(/^#tb (\d+): (\d+)\/(\d+)/))) { tb[m[1]] = Number(m[2]) / Number(m[3]); continue; }
      if (line.startsWith('#')) continue;
      const f = line.split(',').map((x) => x.trim());
      if (f.length < 5) continue;
      if (f[0] === '0') {
        if (firstFrameAt === null) {
          firstFrameAt = Date.now();
          startAt = firstFrameAt + WARMUP_MS;
          stopAt = startAt + seconds * 1000;
          emit({ event: 'first-frame' });
          timer = setTimeout(stop, WARMUP_MS + seconds * 1000 + 50);
        }
        const now = Date.now();
        if (now < startAt) warmupFrames += 1;
        else if (now <= stopAt) { videoFrames += 1; videoPts.push(Number(f[1])); }
      } else if (f[0] === '1' && startAt !== null && Date.now() >= startAt && Date.now() <= stopAt) {
        audioFrames += 1;
      }
    }
  });

  const connectTimer = setTimeout(() => { if (firstFrameAt === null) stop('no-video-within-connect-timeout'); }, CONNECT_TIMEOUT_MS);

  function stop(reason) {
    if (finished) return;
    finished = true;
    clearTimeout(connectTimer); if (timer) clearTimeout(timer);
    const elapsed = startAt === null || Date.now() < startAt ? 0 : (Math.min(Date.now(), stopAt) - startAt) / 1000;
    ffmpeg.kill('SIGINT');
    setTimeout(() => ffmpeg.kill('SIGKILL'), 3000).unref();
    report(typeof reason === 'string' ? reason : null, elapsed);
  }

  ffmpeg.on('exit', () => { if (!finished) stop('player-exited-early'); });
  ffmpeg.on('error', () => { if (!finished) stop('player-unavailable'); });

  function report(reason, elapsed) {
    const unit = tb['0'] || null;
    const intervals = [];
    if (unit) for (let k = 1; k < videoPts.length; k++) intervals.push((videoPts[k] - videoPts[k - 1]) * unit * 1000);
    const target = 1000 / expectedFps;
    const within = intervals.filter((ms) => Math.abs(ms - target) <= target * 0.25).length;
    const maxGap = intervals.length ? Math.max(...intervals) : null;
    const deliveredFps = elapsed > 0 ? videoFrames / elapsed : 0;
    const frameTiming = {
      expected_fps: expectedFps,
      delivered_fps: Number(deliveredFps.toFixed(3)),
      intervals: intervals.length,
      within_25pct_of_target: within,
      max_interval_ms: maxGap === null ? null : Number(maxGap.toFixed(1)),
      // Steady: at least 98% of frame intervals within 25% of the target.
      steady_target_fps: intervals.length > 0 && within / intervals.length >= 0.98,
      // Bounded: no interval longer than one second.
      bounded_target_fps: maxGap !== null && maxGap <= 1000,
    };
    const passed = reason === null && videoFrames > 0 && audioFrames > 0 && decodeErrors === 0 &&
      info.video_width !== null && info.video_height !== null && elapsed >= seconds;
    emit({
      event: 'finished', passed, reason: passed ? null : (reason || 'decode-check-failed'),
      video_codec: info.video_codec, video_width: info.video_width, video_height: info.video_height,
      video_frames: videoFrames, audio_codec: info.audio_codec, audio_rate: info.audio_rate,
      audio_frames: audioFrames, decode_errors: decodeErrors, warmup_frames_excluded: warmupFrames,
      elapsed_seconds: Number(elapsed.toFixed(3)), frame_timing: frameTiming,
    });
    process.exitCode = passed ? 0 : 1;
  }
}
