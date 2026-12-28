# Time sync between the two peers

Always on in peer sessions. Code: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_timing.cpp` and, for the opening, `align_opening()` in
`rpcs3/Emu/PBD/emulator/peer/pbd_peer_boundary_steps.cpp`. The state is `peer.sync` in `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

## Why

One peer can start ahead of the other. The peer that is ahead predicts more and so corrects more. Time sync takes that lead away from
both sides. It promises no particular number or depth of corrections.

## How

1. A receive thread stamps every datagram on arrival. A boundary's own poll would stamp it up to a frame late. That would shift the
   estimate by up to one tick and add up to a frame to every round-trip sample.
2. Each peer estimates how far it is ahead, smooths the value and sends it in every input message. Once eight round-trip samples and the
   other's estimate are there, each peer acts on half the difference between the two estimates. That half is the error below; it is
   positive on the peer that is ahead. A mistake that both estimates share, from jitter for example, cancels out.
3. The peers shift their vertical blanks towards each other:

| Error | What happens | How often |
|---|---|---|
| Between -0.12 and 0.12 tick | nothing | looked at again after 15 boundaries |
| Larger | the vertical blanks move by 0.4 of the error, at most 0.3 tick | at least 45 boundaries apart |
| -0.8 tick or less, in a fight | one extra frame at once, to catch up | at least 16 boundaries apart |
| Above 0.6 tick, in the opening lockstep | the peer that is ahead waits two vertical blanks | at least 16 boundaries apart |

A shift is spread over the next frames, at most 250 microseconds each, which changes the frame rate by at most 1.5 %. The extra frame is
an extra vertical blank. Nothing is adjusted in the first 8 boundaries in the opening, or in the first 16 otherwise.

## The estimator

- It takes one step per boundary, not a second one when a correction enters the same boundary again.
- A catch-up frame does not add 1.0 to the smoothed value. Repeated catch-ups would otherwise leave a standing offset that stops
  further ones while the peer is still behind.
- No shift starts within 16 boundaries of a catch-up, so that the filter can take in the changed timing first.

## Choosing the input delay

`auto_input_delay()` chooses the delay of a set that is launched with an automatic one. The peer with role 0 decides for both; with one
delay per player each decides its own. The choice is made 30 boundaries after the session starts and applies 10 boundaries later.

- It uses the smallest round trip of the opening. A datagram that waits for a boundary's poll can seem up to a frame slower on either
  side, so the median of a 1 ms path can be near 16.5 ms. The smallest value holds the least of that.
- The delay covers half that round trip plus 4 ms, less one tick that may be predicted. It is at least 1 and at most 3.
- With fewer than eight samples it is 1.
- It is 0 when the round trip is below 50 ms and the launcher has said that both PCs can afford the rollbacks
  (`PBD_PEER_ALLOW_AUTO_ZERO`).
