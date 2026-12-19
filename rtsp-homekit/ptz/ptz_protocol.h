/* Request and reply between the HomeKit service and the module in the vendor program.
 * One datagram each way over a root-only local socket on the same camera. */
#ifndef EUFY_PTZ_PROTOCOL_H
#define EUFY_PTZ_PROTOCOL_H
#include <stdint.h>
#define PTZ_MAGIC 0x315a5450u /* "PTZ1" */
#define PTZ_SOCKET "/tmp/eufy-ptz/control"
enum ptz_operation {PTZ_STATUS, PTZ_BY, PTZ_TO, PTZ_STOP};
enum ptz_result {PTZ_OK, PTZ_PARKED, PTZ_BUSY, PTZ_FAILED, PTZ_INVALID};
/* BY: steps as seen in the picture, right and up positive. TO: motor position. */
struct ptz_request {uint32_t magic, operation; int32_t x, y;};
struct ptz_reply {uint32_t magic, result; int32_t x, y, target_x, target_y; uint32_t moving, flipped;};
#endif
