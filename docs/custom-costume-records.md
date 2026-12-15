# Custom costume records

How custom looks reach a set, a replay and the costume editor. [ARCHITECTURE.md](../ARCHITECTURE.md) describes
the session they run in; [custom-costume-compatibility.md](custom-costume-compatibility.md) says which
recordings carry a custom costume record and which launchers read them.

During the player's own VS Setup boot, `ppu_load_exec` passes the running executable and its path to
`custom_catalogue::prepare_at_setup`. It reads one member of the adjacent `T55DATA1.BIN`. The running
executable supplies both format parameters. The builder checks all 86 positions and records four item
sets and three colour counts per position, independently of the player's save. The file excludes item
names, prices, models and executable data.

The launcher gives that attempt a temporary destination with `PBD_SETUP_CATALOGUE_OUTPUT`. After checkpoint
verification and publication it checks the file and atomically replaces `custom-catalogue/catalogue.bin`
beside the emulator root. Failure leaves Setup and stock costumes available. A later normal Setup retries.

For play the launcher supplies the absolute path in `PBD_CUSTOM_CATALOGUE`. The emulator checks the file,
the executable's fighter and costume pairs and the aura table against their pinned SHA-256 digests. Operations
that require a custom look can refuse it if verification fails.

Practice and Customize use `PBD_CUSTOM_LOOKS=1`. Online and spectator card writes follow the admitted
manifest's custom fields, independently of that local switch. A fixed fighter carries `look: {slot, bytes}`;
a selection table supplies the side's immutable table and the agreed slot. `write_custom_looks` in
`emulator/match/pbd_session_profiles.cpp` resolves the actual row against that side's table at
resource scene 2, after the selector fills the cards. Fixed looks follow shared profile barriers. It rebuilds
all three costume blocks from saved inventory, clears equipped items and colours, applies the catalogue-normalized
look, then reads the blocks back. These card pages belong to rewind capture; persistent side saves are unchanged.
Defaults are rebuilt too, so a repick cannot inherit the preceding costume.

`core/customs/pbd_custom_wire.h` validates transport separately from the item catalogue. Each look is 12 bytes:
one row byte, four big-endian u16 item ids and three colour bytes. A row is 0–84; item ids are 1–0x7fff or
0xffff; colours are 0–11 or 0xff. A worn look is exactly `{slot, bytes}`, slot 1–10 and 24 lowercase hex digits
whose row agrees with the selected row. The table uses unpadded standard base64 for 120-byte blocks of ten slots,
at most 35 blocks (4,200 decoded bytes, 5,600 encoded characters). An empty slot is twelve 0xff bytes; each block
must contain a populated slot. Resolution requires exactly one match for the requested row and slot. Ambiguous
choices are omitted. Wire acceptance does not imply every item is available in the per-row catalogue.

The recorder keeps the agreed raw look identity in capsule draft-4, even when catalogue normalization draws
defaults. Draft-4 can carry the throw-break record too. Replay and capsule-start spectators restore the recorded
looks at the resource boundary; fixed manifests bind the worn bytes, and table bindings validate their resolved
slots. Draft-4 requires at least one valid player look. The native capsule reader does not require
`PBD_CUSTOM_LOOKS=1` to play it. [Compatibility](custom-costume-compatibility.md) describes peer version 13 and
spectator slot transport.

The optional offline direct-entry observation in `pbd_custom_editor.cpp` additionally requires
`PBD_CUSTOMIZE_TRIAL_ROW`, an absolute new `PBD_CUSTOMIZE_TRIAL_OUTPUT` path, and PS3 user 3. It enters
the stock select's initialized Customize parent through side state 5, opens the item shop entry only after
its preview loads, and intercepts the return before the name-entry or game-start step. During that emulation,
save operations are refused. Exit records the normalized card, compares the global and side-save images,
restores the card and selector snapshot, and stops before restored selector bytes can execute against
new preview tasks. This bounded observation is not the launcher's editor request/result protocol.

The launcher request/result editor path is implemented in `pbd_custom_editor.cpp` and
`core/customs/pbd_custom_files.h`: `pbd-customize-request-1` enters the isolated shop, and EXIT or a fresh Start
returns `customize-result.json`. The loaded save and side-save images must remain equal to their entry copies;
the card/selector snapshot is restored before closure. An unfinished edit can close without a saved look.

The request parser accepts at most 8,192 bytes, 128 nodes and 4,096 bytes per string. Its object has exactly
seven fields: `schema`, `id`, `characterId`, `slot`, `bytes`, `filled`, `pictureDir`. `id` is a 36-byte lowercase
hex UUID shape, `slot` is 1–10, `bytes` is a valid 24-digit packed look for a dressable row and matching character,
`filled` is an increasing list of at most ten slots, and `pictureDir` is absolute. The result schema is
`pbd-customize-result-1`, with matching `id` and `state`; `saved` adds valid `slot` and `bytes`. Failure to preserve
and restore the protected state yields `unavailable`. Result publication uses a temporary file and replacement,
with an 8,192-byte output bound.

`pbd_custom_save.h` contains a separate ten-slot save-panel decision state, including photo readiness and overwrite
confirmation; `pbd_costume_panel.h` can publish its editor view. That panel/photo workflow is not connected to
the launcher editor's EXIT path. EXIT saves into the request's slot without that panel or a shop photo. The ordinary
photo path captures the look when it is worn in play.

`pbd_custom_photo.h` transfers a requested guest frame from Vulkan as bounded RGBA bytes. Its ticket,
emulation generation and minimum flip reject stale frames. Vulkan reads the guest present source before host
overlays, with transfer-to-host synchronization; encoding and publication run on a host worker. This path supplies
first-use costume pictures while a look is worn. The isolated shop observation currently returns
`photo_written: false`, and the request/result EXIT path supplies no `picture` field. A shop-photo/save-panel
workflow is not implemented by those exit paths.

The Practice select routes its physical first port through `pbd_costume_select.h` when customs are enabled.
Square opens the local Preset row, Cross selects the first stock default or the highlighted stock costume,
and Triangle requests Controller Setup. The stock button table supplies every costume confirm. The published
`pbd_costume_panel.h` view is drawn by the existing selection overlay, in its own side's red or blue panel;
it disappears outside selection and on an emulation change. Local labels and photos are connected through
`practice-looks.json` and `PBD_CUSTOM_PICTURES` (`picture-looks.json`). A custom card gets a photo only when its
packed bytes equal the local index entry. Default costume photos are also supported; missing pictures leave the
ordinary portrait and numbered label. Panels refresh on opening, identity change or local photo publication.
Lobby routing and the remote choosing state are implemented by the selection/session path; they do not depend
on a local photo being present.
