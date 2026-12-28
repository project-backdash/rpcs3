# Packets between the two games, and recovering a lost path

Two games of a set exchange UDP packets. Every packet is signed with a key that only the two games have. When packets stop arriving, the
game waits and the launcher can move the connection to another path. The game, its rollback history and the key stay as they are.

| Part | File in `rpcs3/Emu/PBD/` |
| --- | --- |
| Signature and replay window | `core/peer/pbd_peer_auth.h` |
| Fields of the messages | `core/peer/pbd_peer_message.h` |
| When a new address may be learned | `core/peer/pbd_peer_endpoint.h` |
| Recovery state and path commands | `core/peer/pbd_peer_recovery.h` |
| Counters | `core/peer/pbd_peer_diagnostics.h` |
| Receiving | `emulator/peer/pbd_peer_receiver.cpp`, `emulator/peer/pbd_peer_poll.cpp` |

The launcher finds the path, runs the relay and writes the path commands. It belongs to another repository.

## Packets

Every packet is little endian. The signed form is used whenever the set has a key:

| Offset | Size | Field | Meaning and limits |
| ---: | ---: | --- | --- |
| 0 | 8 | magic | `PBD-AUTH` |
| 8 | 4 | version | 1 |
| 12 | 8 | sequence | Grows with every packet sent, from 1. A repeated number is dropped, and so is one that is 64 or more behind the newest. |
| 20 | 4 | payload size | 1 to 512 |
| 24 | payload size | payload | One of the two messages below |
| 24 + payload size | 16 | tag | The first 16 bytes of HMAC-SHA-256 over everything before it |

Each direction has its own key, made from the shared one and the sender's side. A packet that fails any of these checks changes a counter and
nothing else.

| Payload | Magic | Size | Version | Content |
| --- | --- | ---: | --- | --- |
| Input message | `PBD-PEER` | 168 + 8 for each input | 14 | Up to 16 inputs, the hashes of the newest confirmed frame, clocks and digests |
| Input message with custom costumes | `PBD-PEER` | as above + 8 | 15 | As version 14, then two costume slots, 0 to 10 |
| End message | `PBD-END!` | 32 | 1 | The sender's side, session, reason and last frame |

The offset of every field is a named constant in `pbd_peer_message.h`, and `rpcs3/tests/pbd/peer_message_test.cpp` holds the layout. An input
message with another version, another size than its input count gives, a button word above 65,535 or a costume slot above 10 is refused as a
whole.

## When recovery starts and ends

Recovery exists for a lobby set with a key, while live input is on.

| Event | Limit | Result |
| --- | --- | --- |
| No valid input from the other game | 500 ms | Recovery starts |
| The other game's packets show that it receives none of ours | 500 ms | Recovery starts |
| A valid input arrives, and it answers ours | | Recovery ends |
| Recovery lasts | 90 s | The set ends: `peer_recovery_timeout` |
| One blocked wait after the other game was heard | 90 s | The set ends: `peer_recovery_timeout` |
| No valid input, in a set that has no recovery | 10 s | The set ends: `peer_silence_timeout` |

- Nothing starts before the other game's first valid input under the current key. Until then it may still be loading.
- The packets that the game repeats while it waits do not extend a limit.
- An end message, an invalid input, a state difference or the player's own Leave ends the set as at any other time.

The player sees a waiting panel:

| Situation | Panel after | Leave after |
| --- | --- | --- |
| The path is being recovered, or the fight has not begun | 500 ms | 30 s |
| The other game is heard but sends no inputs | 5 s in all | 30 s |

Waits add up until the game has run 30 frames with less than one second of waiting. Leave is Circle, held for two seconds. The picture is
refreshed while the panel shows; the game itself does not advance.

## Status

The health record of the session holds `network`. It is written once a second and at every change.

| Field | Value | Meaning |
| --- | --- | --- |
| `sessionId`, `setId` | text | The set these values belong to |
| `peerSession` | 1 to 4294967295 | The number in every packet |
| `keyEpoch` | from 1 | Which key is in use. Grows with every new key and when a key is put out of use. |
| `localPort` | 1 to 65535 | The game's own port |
| `relayLocalPort` | 0 to 65535 | A second port on `::1`, below. 0: there is none. |
| `family` | 4 or 6 | IPv4 or IPv6 |
| `requestId` | number | Grows with every recovery |
| `recovering` | true or false | A recovery is running |
| `sent`, `sentAgoMs` | true or false, number | This game has sent under this key, and how long ago it first did |
| `peerHeard` | true or false | A valid input has arrived under this key |
| `lastValidReceiveAgoMs` | number | Age of the newest valid input. Before the first one: the time waited for it. |
| `commandSerial`, `commandResult`, `reason` | number, `none`, `applied` or `refused`, text | The newest path command |
| `proposalSerial` | number | The path being tried, 0 for none |
| `verifiedProposalSerial` | number | That path, once a valid input came through it in the last second |
| `activeProposalSerial` | number | The path switched to last |
| `observedRtt` | `us`, `at`, optional | A round trip in microseconds and its time. Left out while a path is being recovered or tried. |
| `socket` | object | Counters, below |

The counters stop at 4294967295:

| Counter | Counts |
| --- | --- |
| `sendOk`, `sendFailed`, `lastSendError` | Results of sending, and the last error of the system |
| `datagrams`, `sourceMatch`, `sourceMismatch` | Everything that arrived, and whether it came from the current address |
| `firstDatagramUs` | When the first one arrived, 0 for none |
| `rejectFormat`, `rejectTag`, `rejectReplay`, `rejectEpoch` | Not a signed packet; wrong signature; repeated or too old; a key no longer used |
| `rejectRole`, `rejectSession` | Signed, but from the same side or for another set |
| `rejectVersion` | Signed, but in another version of the message format |
| `rejectSource` | Signed, but from an address that may not be used |

The address of the other player is in none of these fields.

## Path commands

The launcher writes `network-path-<serial>.json` into the folder of the [set channel](set-channel.md). The first serial is 1. The emulator
reads only the next one, so the launcher waits for `commandSerial` before it writes another. A file is at most 4,096 bytes.

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `schema` | `pbd-network-path-1` | |
| `sessionId`, `setId`, `peerSession`, `keyEpoch` | as in the status | Must be the current ones, otherwise `stale_context` |
| `serial` | number | The number of the file name |
| `operation` | `stage`, `commit` or `cancel` | Below |
| `proposalSerial` | number | For `stage` its own serial, otherwise that of the `stage` |
| `address`, `port` | text of 1 to 64 bytes, 1 to 65535 | Only in `stage`. An IP address of the same family as the current one, for one host. |

| Operation | Effect | Refused with |
| --- | --- | --- |
| `stage` | Sends to the new address as well as to the old one | `candidate_pending`, `invalid_endpoint`, `family_mismatch` |
| `commit` | Makes the staged address the current one | `proposal_mismatch`, `candidate_unverified`, `candidate_stale` |
| `cancel` | Forgets the staged address | `proposal_mismatch` |

A file with an unknown field, a repeated name or a value outside its limits is refused with `invalid_document`. A refused command changes no path
and uses up its serial.

Rules:

- A staged path is proven only by a valid input that came from exactly that address in the last second.
- The launcher commits after both games have proven the path. It closes the old path after both have switched to it.
- For 60 seconds after a commit the old address still delivers and still gets packets, because the other game may switch later.
- With a staged and an old path at once the extra packets take turns. More than two for each step would push slow packets out of the window of
  64.
- A new key or a new set forgets staged and old paths. `commandSerial` runs on.

## Addresses

- The game learns a new address by itself only from a signed packet, and only before the first valid input from the current address or after
  500 ms without one from it. What comes by a staged or an old path does not count.
- An address on this PC (`127.0.0.1` or `::1`) is where the launcher's relay listens. The game enters or leaves it only by a `commit`.
- A game that uses a public IPv6 address opens a second socket on `::1` for that relay. Both use the same key and the same window. If it cannot
  open, `relayLocalPort` is 0 and the relay cannot be used from that game.

## What the launcher does with it

The launcher keeps a relay ready at the start of a set. When neither game hears the other for three seconds after both have started to send, or
when `recovering` is true, both launchers exchange a relayed address through the lobby and run `stage` and `commit` on both sides. A first
connection that this does not open within 12 seconds ends the set as a failed launch. These limits are the launcher's own.

## Tests

`rpcs3/tests/pbd/`: `peer_auth_test.cpp`, `peer_recovery_test.cpp`, `peer_endpoint_test.cpp`, `peer_message_test.cpp`,
`peer_message_conformance_test.cpp`, `peer_link_test.cpp`, `peer_wait_test.cpp` and `freeze_health_test.cpp`.
