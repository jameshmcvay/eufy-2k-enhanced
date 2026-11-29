# Optional ONVIF service

The toolkit can temporarily expose the existing RTSP stream and HomeKit motion
state through ONVIF. This is an experimental, camera-side service, not an ONVIF
certification. Both tested models have passed persistent startup and normal-reboot
protocol checks; physical recorder acceptance is documented separately.
No Mac video relay is involved.
The service uses the existing detector; it does not decode video or run another
image classifier. HomeKit must remain initialized for this motion source.

## Current development state

Both cameras run the current optional package: `76c721e8…` on Fixed/Bedroom
since November 15 and `c5bd1eb9…` on Pan/Tilt since November 22. The two
identities differ only because the package records the camera model. Both
advertise HEVC over Media2 with 48 kHz AAC at 20 fps, matching the running
stream. On November 22 a LAN check on each camera refused missing, wrong and
stale credentials, returned the 1080p HEVC profile and the `/live0` stream
path, and delivered the initial motion state through a pull-point
subscription.

Pan/Tilt had kept its October package through three firmware updates, and
advertised H.264 at 25 fps while streaming HEVC at 20. A firmware update does
not touch the package in `/data`, and only `eufyctl onvif` reported the
difference. The toolkit now compares the installed package with the one it
builds, shows a stale one in `eufyctl status`, and replaces it at the end of
every verified firmware update (see below).

The newer package exposes Media2 at `/onvif/media2_service` and reads
video encoding from the running boot, including H.264 fallback. It does not
advertise a saved next-boot codec as though it were already active. With HEVC,
legacy Media1 requests receive an unsupported-action fault rather than an
incorrect H.264 profile; Media2 and events remain available. H.264 retains
legacy Media1 access. Media2 uses the same WS-Security authentication and
read-only method restrictions.

This candidate has passed host tests, reproducible cross-compilation and
isolated camera-side protocol tests for H.264/16 kHz, H.264/48 kHz and
HEVC/48 kHz. Authentication, replay rejection, event snapshots and queue
reconnect/overflow checks passed. Fixed deployment has passed; final-image
qualification on both models and current recorder acceptance remain pending.
Audio profile/configuration/option responses now select 16 kHz/32 kbps or
48 kHz/128 kbps from the active AAC-LC profile. The pinned upstream templates
and option generators were corrected together. Hardware SOAP responses for both audio profiles passed; this does not establish
physical sound quality or recorder interoperability.
Prior H.264 interoperability results below do not prove HEVC discovery or
Media2 interoperability in Kestrel. The corrected-clock LAN check confirms
authentication, metadata and initial-state subscriptions; the subsequent
HTTP-listener recovery check is described below. Sustained physical motion
remains a separate acceptance requirement.

The camera's system time matters for authentication. Older Fixed checks rejected
Mac-time requests when its clock was nearly three hours behind, while requests
adjusted to camera time succeeded. After correcting the actual system clock,
normal Mac-time requests succeed; missing/wrong credentials and stale timestamps
remain rejected. Manual correction does not qualify automatic local timekeeping
after a reboot. Do not weaken the authentication freshness window to mask a wrong
clock.

November 15 also reproduced subscription URL reuse on the previous Fixed
package: a stale pull consumed a new subscriber's initial snapshot. The source
fix gives each allocation a fresh 128-bit token and validates it on every
operation and after long-poll lock reacquisition. Clients must use the returned
subscription URL as opaque, rather than construct or retain a numeric slot URL.
Authentication is unchanged. Actual-handler race tests and reproducible MIPS
compilation pass. The corrected optional package `76c721e82749…` is now installed
on Fixed: all four stale operations fail and the new subscriber receives its
initial state. After one controlled HTTP-listener termination, supervision
restored service within 10.75 seconds; old URLs failed and a new subscription
received current state. Concurrent RTSP video/audio decoded throughout both
60-second deployment/recovery checks without reported errors. The camera image,
boot and streaming process were unchanged.
Physical sustained-motion/clear, Kestrel acceptance and final-image qualification
remain pending.

## Use

The camera must already be enrolled in `eufyctl`, with working SSH,
authenticated RTSP and motion enabled. The initial optional build needs CMake
in addition to the installer toolchain (`brew install cmake`).

```sh
./eufyctl motion pan
./eufyctl onvif pan prepare
./eufyctl rtsp pan --reveal
./eufyctl onvif pan trial --seconds 300 --apply
```

The recorder uses the same username/password as RTSP. The service URL is
`http://CAMERA_IP:8899/onvif/device_service`; WS-Discovery is also provided on
the selected camera interface. The terminal remains attached during the trial.
The service stops automatically after the requested 10–600 seconds. Ctrl-C
ends the session; the camera-side timer also bounds it if the Mac disconnects.
Another terminal can run `eufyctl onvif pan` or retrieve RTSP credentials while
the trial runs. A trial without `--apply` only shows the plan.

The service does not save settings, alter flash, reboot, change pairing or
replace the RTSP server. Its private package/configuration lives in RAM and is
removed after the trial. It is not armed for the next boot. A stale-state report
is a refusal to guess about an interrupted session, not proof of a running
service; inspect the camera before retrying.

## Optional persistence (new firmware required)

The owner reported the fixed-camera Kestrel trial worked. This is the first
interoperability result, not proof of every disconnect/overflow/endurance case.
The fixed camera passed the SSH update, persistent enablement and normal-reboot
acceptance; the owner confirmed Kestrel motion and Home video/sound afterward.
ONVIF initially took about 129 seconds from boot. The revised confirmation
gate was observed running at about 122 seconds on another normal reboot;
initial streaming checks still dominate, so substantial startup reduction
remains open. The revision prevents later progress states from tearing down
a previously confirmed instance.

After installing and confirming a firmware candidate with `onvif-version=1`:

```sh
./eufyctl onvif fixed                 # boot_hook_available must be true
./eufyctl onvif fixed enable          # plan only
./eufyctl onvif fixed enable --apply
./eufyctl onvif fixed                 # inspect listener and service state
./eufyctl onvif fixed disable --apply
```

Enable uploads a verified optional package to internal `/data/eufy-onvif`,
verifies its manifest, publishes it atomically and starts the installed hook.
It never writes a firmware partition or reboots. Default firmware startup has
ONVIF off. No SD card or Mac is needed after enablement. The command checks free
space for the package plus a 768 KiB reserve. Replacement requires disabling
first; it will not overwrite a running/unknown package or an interrupted stage.
Disable removes the enable marker, waits for owned processes to stop, and
removes the optional package. It leaves the firmware hook and native streams.

### Keeping the package current

```sh
./eufyctl onvif pan refresh           # compare only
./eufyctl onvif pan refresh --apply   # replace a stale package
```

Refresh builds the package this toolkit would install and compares its
identity with the one on the camera. A current package, or a camera with
ONVIF disabled, is left alone. A stale one is replaced by a disable followed
by an enable, after the toolkit has checked everything enable needs: motion
detection on, authenticated RTSP, confirmed streaming and no pending trial.
If one of those fails, the installed package stays. If the new package then
fails to install, ONVIF is off and the command says so.

`eufyctl update` runs the same refresh after it has verified the new
firmware. A failed refresh is reported and does not fail the update.
`eufyctl onvif CAMERA` and `eufyctl status CAMERA` both show whether the
package is current. They compare against a package already prepared on this
Mac and say so when there is none to compare with.

The small firmware hook verifies the optional package before executing it.
The service waits for confirmed streaming and a private `wlan0` IPv4 address,
then binds discovery/HTTP to that interface/address. Once confirmed, routine
streaming-check progress states keep the service running for that same vendor
PID and process start time. Failure/unknown states invalidate that confirmation;
a replacement process must be confirmed again. Address or vendor-process
changes stop the old instance before restarting. Failures back off to at most
one restart per minute after the initial attempts; stale runtime/IPC is refused
rather than deleted while ownership is uncertain. A hard interruption can leave
stale RAM state requiring inspection or a normal reboot.

When replacing an older package, connections left by its HTTP listener can
temporarily occupy the port. Allow those connections to expire and the supervisor
to retry; this migration can take roughly two minutes. The revised listener uses
address reuse for subsequent restarts and announces readiness only after it has
bound its socket. `retry-backoff` means startup is not yet verified, even if the
advertised codec settings are correct.

Credentials are regenerated in private RAM from native authenticated RTSP
settings; there is no second saved password copy. Ambiguous, disabled or unsafe
native settings prevent startup. A saved credential change stops ONVIF until a
normal reboot, consistent with the toolkit's RTSP setting semantics. Detection
must be enabled and HomeKit initialized. The event source stops the service
when it becomes unavailable. Memory/address-space and descriptor limits apply
only to the optional service, with core dumps disabled. The supervisor requests
termination when its owning wrapper dies; child processes also have parent-death
signals. No vendor process is killed.

Validation so far: parser ambiguity/auth-disable/rotation fixtures; wrapper
address-change, credential-change shutdown and cleanup fixtures; long-running
native mode tested through a temporary loopback listener with an independent
35-second timeout. A later ordinary reboot passed with Kestrel reconnection and Home playback
confirmed by the owner. This does not substitute for cold-power-loss, long-run
resource or Wi-Fi recovery checks on the installed candidate.

## Implemented scope

- IPv4 WS-Discovery, device/service information, one 1080p RTSP profile and its
  existing `/live0` URI. The newer package reports the running H.264 or HEVC codec,
  AAC audio mode and 20/25 fps selection; HEVC requires Media2. The advertised
  frame rate is nominal, not a claim of uniform frame intervals.
- Pull-point subscriptions, initial state, motion state changes, renewal,
  unsubscribe and synchronization requests. Each subscriber has a bounded
  64-entry queue, preserving sampled transitions between pulls. No push callbacks to arbitrary URLs.
- UsernameToken digest authentication with bounded timestamp freshness and a
  fixed-size replay cache. Discovery/capability/time queries are public as
  needed for client setup. RTSP retains its own native authentication.
- A method allowlist excludes reboot, factory reset, users, encoder setters,
  PTZ and other camera controls. No snapshot endpoint or talkback is advertised
  as implemented. Unsupported requests receive faults.
- A private-interface HTTP listener with a 16 KiB request limit and at most two
  request workers. Discovery is bound to the selected interface; IPv6 is not
  enabled in this candidate. Begin with one recorder.
- A supervisor stops the whole trial if a component exits, and removes its
  own IPC and runtime state. Camera streaming processes are never killed.

## Evidence and remaining limits

The exact camera binaries passed a loopback-only test on the recovered Pan/Tilt:
UDP discovery, capability/profile/stream queries, event properties and pull-point
subscriptions. Missing/wrong/stale authentication and replayed requests were
rejected. A factory-reset request was rejected by the allowlist. Separate
synthetic marker tests delivered `false → true → false` events. The guarded
native source separately read the real HomeKit motion property; the integrated
supervisor also started it and returned its initial state through ONVIF.

The 25-second supervised trial expired and removed its runtime directory and
namespaced shared memory/semaphore. The camera boot and main/RTSP process
identities stayed unchanged. Idle resident sizes in that test were 84 KiB for
the supervisor, 68 KiB for HTTP, 236 KiB for notifications, 148 KiB for discovery
and 52 KiB for the motion source: 588 KiB combined. This excludes request-time
peaks, RAM-backed package storage and shared-memory/cache costs. The package's
regular files total about 1.29 MB; the camera already uses swap.

The original trial did not qualify LAN multicast discovery, sustained
motion-triggered recording, concurrent media load or long-term memory behavior.
Later persistence and owner recorder checks are described above; they do not
close final-image qualification for those cases. Do not describe this as a
finished or conformant Profile S/T implementation. Native frame pacing remains
uneven independently of this addition.

## Delivery contract for Kestrel

Use WS-Security UsernameToken PasswordDigest with a fresh 16–64-byte random
nonce per request, including retries. The digest is Base64(SHA1(raw nonce +
UTF-8 Created + UTF-8 password)); Created must be UTC and within five minutes
of the camera. Use the returned subscription endpoint. Begin with a 60-second
subscription, renew before returned expiry, and keep one `PullMessages` request
outstanding (`Timeout=PT5S`, `MessageLimit=16`, client deadline about ten seconds).

Topic is `tns1:VideoSource/MotionAlarm`, source `Source=VideoSourceToken`, data
`State=true|false`. Snapshots have `PropertyOperation="Initialized"`; transitions
have `Changed`. UTC timestamps have second precision and reflect observation,
not sensor exposure time. Preserve response order even if the camera clock moves;
record client receive times separately. No repeated true heartbeat is required
while motion remains active. Successful empty pulls establish service response,
not inactivity. The adapter samples the vendor HomeKit motion property every
100 ms; shorter pulses may be missed. Vendor hold/retrigger semantics still need
physical testing. These are not Apple person classifications.

If a subscriber exceeds 64 queued entries, loss is sticky: subsequent pulls
return a SOAP Receiver / `ter:ActionFailed` fault whose reason begins
`EventBufferOverflow`. SetSynchronizationPoint cannot clear it. Unsubscribe and
create a new subscription; its snapshot establishes current state but cannot
recover the lost interval. Queues are independent for up to eight subscriptions.
This is a local extension conveyed as a standard SOAP fault, not an ONVIF
certification claim or a standardized overflow topic.

Treat any failed/ambiguous pull, fault, missed deadline or expired subscription
as **unknown** detection, and preserve footage. A successful response consumes
its batch before network delivery; there is no application acknowledgement or
replay. If delivery fails, reconnect with a fresh subscription. There are no
sequence numbers and no persistent event history. Even a new inactive snapshot
must not erase the earlier unknown interval.

Startup waits for the watcher and the first valid, enabled detector sample.
The service stops on source failure or disabled detection. Kernel inotify
notification loss is fatal; polling fallback is refused because it can coalesce
transitions. These checks cover explicit failures, not proof that a wedged vendor
detector is healthy merely because its last state remains readable.

The queue, split batches, independent clients, overflow faults and reconnect
snapshots passed native loopback synthetic-event tests on the fixed camera.
The integrated real-source trial also passed on the fixed camera, with about
616–620 KiB combined idle process RSS (request peaks and package/shared-memory
storage excluded). Persistent listeners were installed later, as described above.
Remaining acceptance includes physical motion with RTSP open and Kestrel
subscribed, sustained motion/clear and deliberate event disconnection on the
final images.

## Sources and reproducibility

The builder pins [onvif_simple_server](https://github.com/roleoroleo/onvif_simple_server)
to commit `d0ca1a78fefeb47aeb0207b68ac0f56adf92bc13`, plus LibTomCrypt 1.18.2 and
json-c 0.18. Source archives are checked by size and SHA-256. The build records
all local integration-source hashes and package hashes, and includes upstream
license files. The server is GPL-3.0; its source and our build/patch instructions
must accompany any eventual distribution. No vendor firmware is redistributed.

Local changes restrict methods, add replay/freshness checks, reject DTD input,
fix short-name XML comparisons, retain a shared semaphore across CGI processes,
and suppress request logs. These are targeted hardening measures, not a claim
of a complete security audit. Protocol references: [ONVIF event service](https://www.onvif.org/ver10/events/wsdl/event.wsdl)
and [streaming specification](https://www.onvif.org/specs/stream/ONVIF-Streaming-Spec-v221.pdf).
