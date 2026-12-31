# Time sync between the two peers

Always on in peer sessions. Code: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_timing.cpp` and, for the opening, `align_opening()` in
`rpcs3/Emu/PBD/emulator/peer/pbd_peer_boundary_steps.cpp`. The state is `peer.sync` in `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

## Peer lead

One peer can start ahead of the other. The peer that is ahead predicts more and so corrects more. Time sync takes that lead away from
both sides. It promises no particular number or depth of corrections.

## Packet timing and pacing

1. The receive thread records arrival times. Waiting for the next boundary to timestamp a packet would
   include time spent on corrections or stalls in the round-trip sample.
2. Each peer estimates how far it is ahead, smooths the value and sends it in every input message. Once eight round-trip samples and the
   other's estimate are there, each peer acts on half the difference between the two estimates. That half is the error below; it is
   positive on the peer that is ahead. A mistake that both estimates share, from jitter for example, cancels out.
3. The peers shift their vertical blanks towards each other:

| Error | What happens | How often |
|---|---|---|
| Between -0.12 and 0.12 tick | nothing | looked at again after 15 boundaries |
| Larger | the vertical blanks move by 0.4 of the error, at most 0.3 tick | at least 45 boundaries apart |
| -0.8 tick or less, in a fight | one extra frame at once, to catch up | at least 16 boundaries apart |
| Above 0.6 tick, in the opening lockstep | the peer that is ahead waits 33,334 µs (two nominal 60 Hz frames) | at least 16 boundaries apart |

A shift uses at most 250 microseconds per frame, about 1.5% of a 60 Hz frame period. The extra frame is
an extra vertical blank. Nothing is adjusted in the first 8 boundaries in the opening, or in the first 16 otherwise.

## The estimator

- It takes one step per boundary, not a second one when a correction enters the same boundary again.
- A catch-up frame does not add 1.0 to the smoothed value. Repeated catch-ups would otherwise leave a standing offset that stops
  further ones while the peer is still behind.
- No shift starts within 16 boundaries of a catch-up, so that the filter can take in the changed timing first.

## Opening input delay

With an agreed delay, values below 4 start at 4 for opening lockstep. At boundary 30
`auto_input_delay()` announces the agreed value and at 40 applies it. Role 0 announces a shared value and each seat
announces its own in a per-seat set. The opening byte stays fixed even when the delay later changes.

For a launch that leaves the opening decision to the game (`PBD_PEER_INPUT_DELAY=auto`), role 0 uses these rules.

- It uses the minimum corrected round trip among up to 128 retained opening samples.
- The delay covers half that round trip plus 4 ms, less one tick that may be predicted. It is at least 1 and at most 3.
- With fewer than eight samples it is 1.
- It is 0 when the round trip is below 50 ms and the launcher has said that both PCs can afford the rollbacks
  (`PBD_PEER_ALLOW_AUTO_ZERO`).

## Revisiting a negotiated Auto value

Only a numeric opening with the launcher's Auto policy enables new estimates. See `core/peer/pbd_auto_delay.h`
under `rpcs3/Emu/PBD`. An accepted manual change retires that seat's Auto. A held game keeps the choice
across sets. Each new bind still starts with its own opening agreement and applies its own floor before
queuing that choice. Returning to standby discards any menu press the game never took. Ranked keeps the
manual lock and skips the saved choice.

The receive thread timestamps each datagram immediately after the socket read. The game thread polls the
queue and returns the original send stamp and the elapsed time from that receive stamp to the reply.
Subtract the original send time and the returned hold time from the reply's receive stamp. Both differences
are local intervals. A 40 ms trip with 80 ms spent waiting on the answering game still counts as 40 ms, even
if the sending game takes another second to poll. Discard holds of at least one second and corrected trips
of at least two seconds. After two socket wait periods without observing the socket empty, discard timing
until it drains and signal an unusable echo age in replies. This keeps input and liveness processing intact.
The stamps cannot measure smaller delays before a socket read, in a relay or after the send stamp.

Sample fresh, valid echoes at least 100 ms apart by arrival time. A probe seen during that interval stays
ineligible when repeated by a slower route. The lower median since the last estimate is
insensitive to a minority of bad samples. With fewer than 21, keep collecting and abstain. The median picks 1
through 58.668 ms, 2 through 92.002 ms and 3 above. Add the accepted Auto steps, cap at 3 and honor the PC floor
at that same ping. Count RTTs in bins split at every threshold used by the table, the manual zero rule and
the depth floor, including the upward margin. This gives the same result as sorting the RTTs and permits a
new depth to apply to all those samples at decision time.

Each PC measures its latest 30 completed live corrections,
using the journal's restore time and whole correction time. Compute the median restore cost and the median
of (whole cost − restore cost) / replayed ticks. The depth is the largest number of ticks from zero to eight
that fits with the restore in 14 ms. Running slowly between corrections, holding for input and needing
many corrections contribute no cost to this measurement. For the first replay tick, keep the previous
verdict when its cost including restore is over 14 ms but at most 15 ms. Without an earlier verdict
the live depth stays unknown in this range. A new zero needs more than 15 ms and recovery needs only
the ordinary 14 ms budget. This margin affects neither the opening estimate nor deeper ticks.

Only a depth of zero can add an Auto frame above the ping table. The added delay can prevent enough
new corrections to replace that measurement. When the zero was already present at game start, still
adds a frame at the game's median ping and fewer than 16 valid corrections finished, discard the
window at game end. Report unknown until 30 new corrections have finished. A newer unknown retires
the other PC's zero too, without restoring the older launch estimate. Each PC can do this twice per set.
Shared play counts both PCs against the same limit, counting simultaneous expiry once. The next vote
still needs the usual RTT samples and agreement. A newly measured zero can raise delay again.

Per seat, use the other PC's newest measured depth. Shared uses the shallower available live depth once
there is session evidence. Even a fixed seat reports capacity. Both PCs must be measured for a manual zero.

A decrease can take effect at the next decision. An increase requires a game start. Subtract 3 ms before
testing for an increase and require that result in the current stretch and in every sliding window of 61
samples in the last battle. A shorter battle cannot earn an increase. The launcher's estimate alone cannot
add a new hardware frame after opening. A window with live evidence that
the relevant PCs could already handle the rollback caps the rise even if the last few replays ran slowly.
Recovery can lower the vote immediately because that cap only affects increases.

### Agreement

In `delay_announce`, bits 0–7 keep the immutable opening, 8–11 give the current delay plus one, 12–15 give
the sender's measured capacity plus one (zero for unknown), and 16–23 keep the deepest observed rollback
report. A capacity update can only affect a future proposal. The high byte
carries two four-bit offers. In each, 0 abstains, 1–3 name this seat's delay, 4 keeps this seat's setting,
5–7 name shared delays 1–3 and all other values abstain. Both offers must be compatible. In a shared set
clamp the current value between the proposals so both have to support a change in the same direction.

For a per-seat manual change, the menu shows the chosen delay while the game still uses the old one.
At or above the current throw lookahead the usual local steps suffice. Below it, keep the old delay
and lookahead until both PCs agree at a settled pre-battle load. This seat offers its chosen delay
and tries again at the next load if either PC abstains. A later press cannot amend a frozen offer.
With active lookahead, the existing codes allow a step from 4 to 3 and down to 1, subject to the seat
floor. They cannot name 0 or a first step from 5 to 4. With zero lookahead the local steps can reach 0
when the seat floor allows it.

- At the [scene barrier](netcode-segment-barrier.md) for pre-battle load, freeze an offer before the first
  announcement. Repeat it in bits 24–27 throughout that segment and in bits 28–31 during the next. The
  larger of the announced first boundaries is the decision tick. Both peers already need those records.
  This precedes the game's recorded initializer. A tracked throw escape prevents a new offer. Preserve a
  fixed seat's throw lookahead even if a manual step raised its input delay. A watcher learns the setting
  at the first round witness and the game keeps it for all rounds. Later witnesses cannot name a new
  setting and a recording can omit a round start.
- With throw break off, a later [round call](netcode-fight-start-prediction.md) at count 16 schedules the
  first tick C divisible by 16 at least 80 ticks ahead. This exceeds the combined maximum input leads.
  Only battle packets containing C carry the offer in bits 24–27. Even a stall resend contains at most
  one such multiple. Every copy carries the same offer, including copies after the sender has switched.
  The receiver keeps the first accepted copy. This part of the round call is non-neutral lockstep, so it
  needs C before C+1. Apply at C+1 before assigning that sample. The [phase scheduler](netcode-phase-delay.md)
  keeps previously published words fixed. Decline to schedule if the configured fight prediction has
  not cleared C, the round lifecycle is off or the input history cannot cover C+1.

Loss uses ordinary gameplay resends. There is no separate acknowledgement, timeout or hold. A missed
schedule sends a zero vote at the other PC's tick. A late copy cannot turn an abstention into agreement.
