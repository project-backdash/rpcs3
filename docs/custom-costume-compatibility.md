# Custom costume compatibility

[Custom costume records](custom-costume-records.md) gives the byte form of a custom costume, or look. This page says which files and
messages carry one, and what a game needs to show it.

| Carrier | Without a look | With a look |
|---|---|---|
| [Game capsule](design/game-start-capsule.md) | `pbd-game-start-capsule-draft-2`, or 3 with the throw-break rule | draft 4, with `look` for that player |
| [Set channel](design/set-channel.md), fixed picks | no field | `look` for each player who wears one |
| [Set channel](design/set-channel.md), in-game picks | no field | `lookTable`, the player's looks; the slot is chosen in the game |
| [Input message](design/native-network-recovery.md) between players | version 14 | version 15: this slot and the one before, u32 least significant byte first |
| [Spectator stream](design/spectator-wire.md) | byte 2 of a pad is 0 | in-game picks: byte 2 of a pad is the slot; fixed picks: `leftLook`, `rightLook` |

- A recording always names the lowest capsule version that can hold it. A reader that does not know draft 4 must refuse the file: it could
  not show the costumes. Older recordings have no look and keep the game's own costumes.
- Version 15 is sent only while a slot is set. A set without custom costumes keeps the bytes of version 14.
- The slot is agreed at the scene barrier before the fight loads. Each side is looked up in its own table.
- A set, a watched set and a replay show looks because their data has them. They do not need `PBD_CUSTOM_LOOKS`.
- Practice, offline Versus and Customize read this player's own looks and need `PBD_CUSTOM_LOOKS=1`. The editor also refuses a boot that
  is not offline, not PS3 user 3 or not at the character select of VS mode.
- A set needs a verified catalogue for non-default equipment. A replay needs one for any worn slot, as does the editor.
  Without it these uses fail with `custom_catalogue_rejected`. Practice and offline Versus can run without the picker.
