# Security

## Reporting a problem

Write to deesam@backdash.gg. Please do not open a public issue for a problem that somebody could use against a player. Say which version
you have, what the attacker controls and what happens. A file or packet that shows it helps most.

A problem that upstream RPCS3 has too should also go to RPCS3. Tell us in any case, because this fork ships that code.

## What is trusted

| Input | What the emulator does with it |
|---|---|
| The launcher: its switches, command line, files and window | Does what it says. The limits on its files only catch mistakes. |
| The key of a match | Gets it from the launcher through a private pipe, never in a switch, and uses it for that set only. Without one it starts no match against another PC. |
| The game, the PS3 firmware, savestates and settings on this PC | Runs them |

Whoever can start the emulator already has the rights it runs with, so nothing here defends against the launcher. RPCS3 turns the game's code
into native code and is not a sandbox: never open a game, a firmware file or a savestate from somebody you do not trust.

## What is not trusted

Everything that another player or another PC can write, also when the launcher passes it on:

| Input | What the emulator does with it |
|---|---|
| Packets that arrive on the match's port | Checks size, signature, sequence and key. One that fails is counted and dropped. |
| Signed packets from the opponent | Refuses, limits or compares each value, see [below](#signed-packets) |
| Names, chat, ranks, records and costumes of others | Checks length, characters and range. A wrong one is left out or refuses its file. |
| [Spectator files](docs/design/spectator-wire.md) | Checks every file against fixed limits. The first wrong one ends the spectate. Text that cannot be shown is only left out. |
| [Replay files](docs/design/game-start-capsule.md) | Checks the whole file before the game starts, and writes only the fields it knows. What depends on the loaded stage, such as the characters in its background, is checked before the match starts. |
| Requests to the [game window's control](docs/design/game-hosting.md) | Needs the game's token and takes at most 127 bytes |

- The control on Windows is a pipe that only the user can open and that refuses other PCs. On Linux it is a socket in a folder that only the
  user can open.
- Replays and spectator files hold numbers, button presses and names, but no program and no savestate. What they set goes into the memory of
  the emulated game.
- Tests give the readers cut, changed and random input, under a memory checker. Every week a fuzzer also makes up packets, replays, spectator
  files and texts for them (`core/fuzz`, `.github/workflows/pbd-memory-checks.yml`). The step from a replay file to the values that the game
  starts with needs the emulator. `replay_load_test.cpp` tests it under the memory checker, and no fuzzer reaches it.
- Packets are signed, not encrypted. They carry button presses, timing and hashes of the game's state.

### Signed packets

The opponent has the key too, so a signature shows who sent a packet and not that its values are right.

- **Refused.** The first such packet ends the set: another protocol version, length, session or role; buttons of more than 16 bits; a costume
  slot above 10; an input or a confirmed step that is out of reach for this PC; a second input for a step that differs from the first; an
  opening delay above what this PC allows itself. A scene that starts out of reach ends the set as well.
- **Limited or ignored.** The lead that the opponent reports counts for at most 32 steps. A step past the inputs that have arrived, an echo that
  was held for a second and a round trip of two seconds are not used as measurements. Of several announcements of one scene, digest or
  finished load the first counts. The reported delay is shown, and counted when it is not the agreed one. The report that the opponent has
  finished loading is believed. A false one can hold the loading screen for three minutes at most, or open it early.
- **Measured with the opponent's help.** The round trip counts from this PC's own time in the opponent's echo, less the time that the opponent
  says it held it. A false time can show any round trip up to two seconds. It changes the shown ping, an automatic input delay from 0 to 3, how
  far ahead inputs are sent outside a fight, and by how much this PC shifts its frames to stay level. It does not change what an input does.
- **Compared later.** The digests of the options, the setup, each scene and the stage and the hashes of the game's state are kept as sent, until
  this PC has its own. A difference ends the set, except one in the hashes that has passed when it is found, because newer
  ones agree or the scene is over: that is only logged. A packet carries the hashes of the newest frame that
  its sender has confirmed, not of every frame. A frame whose hashes never arrive is counted as missing, after a minute at the latest.
  That does not end the set.

## What this does not cover

- **Cheating.** Each PC computes the game for itself and sends hashes of its own state. The comparison finds two unmodified programs whose
  games have come apart. It does not stop a changed one, which can send any hashes, or none, and any input that a pad could.
- **Addresses.** Two players who are connected directly know each other's IP address.
- **The debugger.** RPCS3 has a server for the GDB debugger. It listens on 127.0.0.1:2345 without a password unless the setting
  `GDB Server` is empty. PBD's launcher empties it for the games it starts. Do the same if you start the emulator yourself.

## Known weaknesses

[KNOWN-DEBT.md](KNOWN-DEBT.md#safety-and-correctness) lists the open ones. One of them concerns untrusted input: some values
of a replay are copied into the emulated game's memory without a limit. None of them is known to serve as an address or as a
place in a table before the game sets or checks it again.
[game-start-capsule.md](docs/design/game-start-capsule.md#values-that-are-not-checked) says for each what the game does with it.
