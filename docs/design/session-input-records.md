# Session input playback and mismatch records

## Input playback and mismatch bytes

Sources: `rpcs3/Emu/PBD/emulator/replay/pbd_replay_playback.h` and
`rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

Single-instance session replay: PBD_SESSION_REPLAY=<file>, made from the logs
of a two-peer session. Without a peer the session still starts a new segment at every scene change
(outside a match or into / out of one, like the barrier) and applies the session's per-segment menu sync (frame counter from the
file's "sync" lines, the generator reseed from the session seed), and both ports take the inputs the game saw in that session by
segment and offset ("seg <segment> <offset> <p1> <p2>" change points), so loading screens of a different length on this host do not
shift the picks or the fights. Single instance only (no peer); the other replay settings are the session's (PBD_MATCH_SEED, stage sync).

## Transition records

Each peer keeps 128 tagged boundaries. Only the first confirmed mismatch writes
`mismatch-<tick>.bin`. The file starts with eight ASCII bytes and the failing u32 tick.
Each retained record covers one boundary from the preceding sixteen through the failure.
It contains the u32 tick, the three unchanged guest regions (0x11a0, 0xc54, 0x80 bytes)
and, for `DRMM0002`, the 432 bytes below. Legacy `DRMM0001` ends each record after region 2.
Ticks and host values are little-endian on supported hosts. Guest fields are big-endian.

| Byte offset | Observation |
| --- | --- |
| 0, 8, 16, 24, 32 | Host u64 owner clock reads, extra vblanks posted, frame start, owner update duration in ns (zero if incomplete), last reported Vulkan guest flip |
| 40, 48 | Reader and decoder, each an LV2 i32 semaphore value and u32 owner tick at the latest return to the wait site. Negative counts indicate waiters. INT32_MIN means unavailable and UINT32_MAX means no previous job observed. |
| 56 | Host u32 validity bits for the following reads in order. Bits 13 and 14 cover the animation lengths, bit 15 the frame start, bit 16 a consecutive owner poll interval. |
| 60, 68, 86 | Current and pending phase (8 bytes), styles (18), eligibility (8) |
| 94, 98, 102, 106, 110 | Words at 0x10093204, 0x10093214, 0x10423618, 0x10092e98, 0x10425ce0 |
| 114, 116 | Animation lengths from each actor's animation pointer + 0x24, u16 each |
| 118, 150 | Four u64 frame and vblank fields from 0x106d4d88, then two input counters from 0x104cce3c |
| 158, 178, 186 | Reader request (20 bytes), reader result and status (8), frame handshake (4) |
| 190, 191 | Ready bit per resource in record order, then a reserved byte |
| 192, 240, 288, 336 | Two resources per side in method order 0x74 then 0x78 |
| 384, 388 | Counts of reader and decoder polls during the preceding update, host u32 each |
| 392, 416 | Six reader syscall results (host u32) and sixteen decoder statuses (bytes) |

At 0x9a888 the owner has just returned from the try-wait at 0x9a884. At 0x1ebe28 it
has just loaded the byte returned by 0x1ebe1c. A zero count means no poll when bit 16
is set. Keep results in order up to the capacity of each list. On overflow its final
slot always shows the last result. A nonconsecutive boundary discards pending polls.

A resource starts with a u32 group, then one byte each for slot (200 for invalid), validity,
retry and job status. Next are the handle pointer and serial, entry vtable, entry serial,
state, frame count, substate, detail, job pointer and job detail, all u32. Validity bits 0
through 5 mark a readable group, handle, entry header, matching serial, entry tail and
decoder job respectively. A valid entry at state 7 sets its ready bit. The worker tick
measures the next wait after work, so it can lag a completion store.

The three combat regions already cover the actors, scene, phase counts, input flags and
presses. Compare the record at boundary t+1 to see the result of the resource step and
the phase decision during t. The extra fields never enter the compared hashes.

A complete window holds 139,956 bytes. When the launcher's session record lists
`parts`, concatenate those hex attachments in the listed order before unpacking the
seven-bit stream. Known names are cleared before packing.
