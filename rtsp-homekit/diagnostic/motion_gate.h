/* Exact firmware motion-only half-rate input gate. Uses timestamp/40000
 * parity before semaphore acquisition, preprocessing or frame AddRef.
 * Channel 0 and the canonical runtime motion interface only; ASLR-safe.
 * The vendor stores that interface at gDetMDHandler+0x198 before creating
 * the IVS channel. A missing context or different interface passes through.
 * The sem_getvalue failure log is omitted, retaining its -1 return. */
static const uint32_t motion_gate_before[]={
    0x0c20b444,0x00000000,0x3c0300a3,0x24638014,
    0xafa30010,0x240300fb,0xafa30014,0x3c0300a3,
    0x24638718,0xafa30018,0x3c0300a3,0x24638060,
    0x3c0700a3,0xafa3001c,0xafb70020,0x00402821,
    0x24040006,0x24060002,0x0c20b521,0x24e78010,
};
static const uint32_t motion_gate_legacy_after[]={
    0x0821a938,0x00000000,0x16e0000e,0x8fa8008c,
    0x8ea9fff8,0x8d290014,0x3c0a7653,0x354a1320,
    0x152a0008,0x00000000,0x8d080020,0x34099c40,
    0x0109001b,0x00004012,0x31080001,0x1500ff5c,
    0x00000000,0x001718c0,0x0821a89e,0x00172980,
};
static const uint32_t motion_gate_after[]={
    0x0821a938,0x00000000,0x16e0000d,0x8fa8008c,
    0x8ea9fff8,0x3c0a0118,0x8d4a9e30,0x11400008,
    0x340b9c40,0x8d4a0198,0x152a0005,0x8d080020,
    0x010b001b,0x00004012,0x31080001,0x1500ff5c,
    0x001718c0,0x0821a89e,0x00172980,0x00000000,
};
