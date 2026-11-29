#ifndef EUFY_HEVC_RTP_H
#define EUFY_HEVC_RTP_H
#include <stddef.h>
#include <stdint.h>
/* RFC 7798 single-stream, non-interleaved mode (sprop-max-don-diff=0).
 * Input is one NAL without start code. Caller supplies RTP timestamp and says
 * whether this is the LAST NAL of the access unit (marker). Callback consumes
 * bytes synchronously; no allocation, sockets, timing or shared global state.
 * Payload limit excludes the RTP header; scratch must be >= limit bytes.
 * Returns 0, -1 invalid input, -2 sink failure. On failure abandon this access
 * unit; emitted fragments cannot be recalled. Sequence numbers belong to sink.
 */
typedef int (*hevc_rtp_emit)(void *,const void *,size_t,uint32_t,int);
int hevc_rtp_nal(const void *,size_t,uint32_t,int,size_t,void *,size_t,hevc_rtp_emit,void *);

/* One instance per subscriber. Zero initialization waits for an IDR. After a
 * transport failure or an externally detected loss, reset ready to zero.
 * Input: a complete Annex B access unit, single layer/TID, closed GOP with no
 * B pictures (the reviewed camera profile). Parameter sets must also be supplied
 * via SDP or in-band at the IDR. This does not implement RTSP or request IDRs.
 * 0 sent; 1 skipped waiting for IDR; -1 malformed/unsupported; -2 sink failure.
 * Validates the complete access unit before emitting any packets. */
/* Validate one complete supported Annex B access unit without packetizing. */
int hevc_access_unit_info(const void *,size_t,int *idr);
/* Convert a validated Annex B AU to four-byte big-endian NAL lengths for
 * frame-level encryption. Disjoint input/output; output unchanged on invalid
 * AU or insufficient capacity. The written length is zero on failure. */
int hevc_access_unit_lengths(const void *,size_t,void *,size_t,size_t *);
struct hevc_rtp_session { unsigned ready; };
int hevc_rtp_access_unit(struct hevc_rtp_session *,const void *,size_t,uint32_t,
 size_t,void *,size_t,hevc_rtp_emit,void *);
#endif
