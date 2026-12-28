# Custom costume records

A custom costume, or look, is a costume of the game with chosen items and colours. This page gives its byte form, the files that hold
looks, and how a look gets into the game, the editor and the pictures. [Custom costume compatibility](custom-costume-compatibility.md)
says which recordings and messages carry one.

## A look

Source: `rpcs3/Emu/PBD/core/customs/pbd_custom_wire.h`. A look is 12 bytes, most significant byte first:

| Offset | Bytes | Field | Limits |
|---|---|---|---|
| 0 | 1 | costume row of the game | 0 to 84 |
| 1 | 4 x 2 | one item for each of four parts | 1 to 0x7fff, or 0xffff for none |
| 9 | 3 x 1 | one colour for each of three parts | 0 to 11, or 0xff for the costume's own |

| Form | What it is | Limits |
|---|---|---|
| `look` | object with exactly `slot` and `bytes` | slot 1 to 10; 24 lowercase hex digits; the row must be the picked one |
| Table | text, base64 without padding, blocks of ten looks | at most 35 blocks (4,200 bytes, 5,600 characters) |
| Slot | number | 1 to 10 names a look of the table; 0 is none |

An empty place in a table is twelve 0xff bytes, and each block has at least one look. A look is found by its row and slot. If two blocks
match, it is left out.

The reader checks only these limits. Whether a costume can wear an item is for the catalogue: a look that does not fit it is drawn as
the default costume (`normalise()` in `pbd_custom_look.h`). Records keep the bytes both players agreed on.

## The catalogue

The catalogue says which items and how many colours each costume can wear. It holds no item name, price, model or code.
Source: `rpcs3/Emu/PBD/core/customs/pbd_custom_catalogue_format.h`. `catalogue.bin` is 5,774 bytes, most significant byte first:

| Offset | Bytes | Field |
|---|---|---|
| 0 | 8 | `PBDCC001` |
| 8 | 4 | 86, the number of rows |
| 12 | 86 x 67 | one row for each costume: four sets of items (16 bytes each, one bit for each item) and three colour counts, at most 32 |

- Before character select the game loads its costume pack. Setup's checkpoint for matches stops there, and `write_at_setup()` builds the
  file from the pack in the game's memory, without changing it. It writes into the folder of `PBD_SETUP_CATALOGUE_OUTPUT`.
- The launcher moves the file into place once the checkpoint is verified. Without it, setup still succeeds and stock costumes work.
- For play the launcher names the file in `PBD_CUSTOM_CATALOGUE`. The emulator compares the file, the executable's list of costumes and
  its table of aura items with three fixed SHA-256 digests.
- If the profile's own file is missing or damaged, a boot from that profile's checkpoint builds it again from memory.
- If a set must show a look and there is no verified catalogue, the emulator exits with code 80 and `custom_catalogue_rejected`. A replay
  is refused with the same reason.

## Into the game

`write_custom_looks()` in `rpcs3/Emu/PBD/emulator/match/pbd_session_profiles.cpp` writes the looks of a set, a watched set and a replay.

| Game | When the looks are written |
|---|---|
| Set with fixed picks | at each scene barrier |
| Set with in-game picks | at scene 2, after the selector has filled both players' records |
| Watched set | at scene 2 |
| Replay or other game loaded from a capsule | at each scene change outside a fight |

- With in-game picks a look is found in its player's table by the picked costume and the agreed slot.
- The function takes the three costume blocks of the player's saved items, clears what is worn, sets the look and reads the blocks back. A default
  costume is written the same way, so that it does not keep the last game's look.
- The blocks belong to the player's record in memory, which a checkpoint holds. The saved game is not changed.

Practice and offline Versus have a picker of their own. It needs `PBD_CUSTOM_LOOKS=1` and a verified catalogue. In character select Square
opens the row of costumes, Cross takes the marked one, Circle closes the row, and L1 and R1 go to the first default and the first custom
costume. With the row closed, Cross takes the first default and Triangle opens the controller settings.

## `practice-looks.json`

The launcher writes it into the menu channel for that picker. Read by `read_practice()` in `rpcs3/Emu/PBD/core/customs/pbd_custom_files.h`.

| Field | Meaning | Limits |
|---|---|---|
| `schema` | `pbd-practice-looks-1` | the whole file at most 256 KiB |
| `table` | the player's table of looks | as above |
| `labels` | list of `row`, `slot`, `name`, `picture` | at most 350; name 1 to 64 bytes and at most 16 characters |
| `costumePictures` | folder with `costume-<row>.jpg` | optional |

A label whose look is not in the table is left out. A bad name or picture is left out and the label stays.

## Customize

The launcher starts the game's own item shop in a separate offline boot: PS3 user 3, `PBD_OFFLINE_PLAY=1`, `PBD_SESSION=0`,
`PBD_CUSTOM_LOOKS=1`. The code is `rpcs3/Emu/PBD/emulator/customs/pbd_custom_editor.cpp`.

`PBD_CUSTOMIZE_REQUEST` names `customize-request.json`, at most 8,192 bytes, with exactly these fields:

| Field | Meaning |
|---|---|
| `schema` | `pbd-customize-request-1` |
| `id` | lowercase UUID, 36 characters |
| `characterId` | the fighter, who must own the row of the look |
| `slot` | 1 to 10 |
| `bytes` | the look to start from; its costume must take items |
| `filled` | rising list of the slots in use |
| `pictureDir` | absolute folder; the emulator writes nothing there |

`customize-result.json` appears beside it, written whole and then renamed:

| Field | Meaning |
|---|---|
| `schema`, `id` | `pbd-customize-result-1` and the request's id |
| `state` | `saved` or `unavailable` |
| `slot`, `bytes` | with `saved` only: the new look |

- The editor enters the shop from character select, keeps the select timer from running out, and ends with the shop's EXIT or a press
  of Start. The pad's buttons arrive as they are, not as the fight actions the player has set.
- The select's name, record and rank are not drawn meanwhile.
- All saving is refused while it runs. At the end it puts back the player's record and the select, and compares the loaded save and both
  records' save copies with what they were. If any of this fails, the result is `unavailable`.
- The emulated game stops before it can run on the restored select.

## Pictures

`PBD_CUSTOM_PICTURES` names `picture-looks.json`, which the launcher writes. The pictures are in the folder `photos` beside it.

| Field | Meaning | Limits |
|---|---|---|
| `schema` | `pbd-custom-pictures-1` | the whole file at most 64 KiB |
| `looks` | list of `look` objects, this player's own | at most 350 |
| `captureDefaults` | true also takes a picture of each default costume | optional |

| File in `photos` | Of |
|---|---|
| `<characterId>-<slot>.jpg` | a custom costume, slot with two digits |
| `costume-<row>.jpg` | a default costume, row with two digits |

- A picture is a JPEG of 320 x 480 pixels and at most 30 KiB. After its first two bytes comes an APP15 segment of 14 bytes: `FF EF 00 0C`,
  `PBDPHOTO`, version 1, and the side it was taken on (0 left, 1 right). A picker mirrors a picture that was taken on the other side. A
  picture without the segment counts as taken on the left.
- If there is no `.jpg`, a `.png` of at most 1 MiB and 4,096 x 4,096 pixels is shown.
- Pictures are taken only in Practice, the first time a listed look is worn, while both fighters stand at the start of the fight. Input
  from either side ends that chance, and so do character select and 600 visible frames. The next load gives another.
- The renderer hands over one frame from before PBD's overlays are drawn. The lower three quarters on the fighter's side are cut out,
  encoded and saved on another thread. An existing picture is never replaced.
- Every picker reads these files, online too. A custom costume gets its picture only if the list has the same slot and bytes. A look
  that goes to another PC carries no picture and no name.
