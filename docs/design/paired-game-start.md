# Paired starts for continued-game watching

`pbd-paired-game-start-1` keeps both complete original canonical envelopes, named `left` and `right`, with each PC's native generation and original envelope identity. The source is always `left`, the existing canonical input publisher. Neither envelope is edited to agree with the other. Paired publication also carries player display records.

Agreement compares all fields, array elements and actor bytes except this fixed list:

| Local value | Source and playback policy |
| --- | --- |
| `capsule.generatorContext.mt.index` and `.words`, and the same fields beneath `carryOver.styleProducer.generatorContext` | `pbd_function_hook_state.h` documents the ambient-sound manager's host-derived MT seed. The index remains bounded to 0–624 and the inventory to 624 u32 words. Stability/coherence claims must still agree. Paired playback leaves the watcher's own MT inventory in place at both generator restores. Every simulation generator is restored as before. |
| `capsule.carryOver.nativeInputContext.counter` | `pbd_tick_input.cpp` documents where the game increments this counter and where it resets it asynchronously. Playback retains the local clock, as the replay initializer already does. |
| The bone-root pointer word of each actor record | That pointer belongs to the boot that made it. `pbd_replay_actor_records.h` validates its local back-link and retains that local object during restoration. All other 4,504 actor bytes must agree. |

Unknown differences refuse. Missing carried fields refuse. The list is code, never supplied by a capture or derived from observed differences. Neither player capture nor player execution changes.

The service builds a paired start only from both authenticated fighter publications, the agreed native round start, and the actual paired confirmed successor input. Its `proof` contains the original 48 bytes of that first frame's sync facts, its digital frame ordinal and the existing sync encoding/definition. A full sync mask of 7 is required for the first frame. The capsule's original initializer segment and the successor's input segment remain distinct. The launcher checks the proof against the first retained input; the native channel checks the same bytes before receipt. Existing native coordinate and combat-hash checks gate every executed frame. A mismatch stops watching and the continued-set recovery waits for the next game.

Negotiation requires the existing capsule switch plus `PBD_SPECTATOR_PAIRED_STARTS_ENABLED=1`, the publisher/consumer capability `spectate-capsule-2`, and watch capability `spectator-native-3`. Older services, publishers and watchers keep the exact-agreement contract. A native paired session uses `pbd-spectator-session-2` and the explicit `PBD_SPECTATOR_NATIVE_3=1` gate as well as the capsule initializer gate. Older native readers reject that session version. A session of version 1 cannot contain a paired start.

The native binding covers both complete envelopes, the first-frame proof and the selected capsule. It distinguishes the verified local `emulatorSha256` from `capsuleStart.recordingEmulatorSha256`, the immutable source build identity. The source build identity is retained when the consumer build differs. The game executable identity and complete capsule schema remain exact, and execution must reproduce the original frame facts before a live picture is accepted.

The two `rpcs3/tests/pbd/fixtures/paired-start-*.json` files contain launcher manifests for both sides of paired
game starts, with the actor-record bytes zero-filled and synthetic set ids, member ids and names. Native tests read those manifests, reject version downgrade, missing capability and unlisted RNG
differences, bind the recorded first frame, and stop on a changed input proof or executed combat hash. These
examples exercise protocol validation. Confirming game execution also requires native tests and two-PC playback.
