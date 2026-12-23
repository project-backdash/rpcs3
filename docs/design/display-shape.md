# 4:3 display shape

Code: `rpcs3/Emu/PBD/core/display/pbd_display_shape.h`, the probe handler in `rpcs3/Emu/PBD/emulator/game/pbd_fn_hook.cpp`,
the site lists in `pbd_function_hook_configuration.cpp`, the register reload in `rpcs3/Emu/Cell/PPUTranslator.cpp`, and the
output rectangle in `rpcs3/Emu/RSX/VK/VKPresent.cpp` and `rpcs3/Emu/RSX/GL/GLPresent.cpp`.

## Why

A player may choose a 4:3 picture and still play anyone, be spectated by anyone and keep every replay working. Peers,
spectators and replays compare the combat state, the game-mode block with the random generator, and the input history at
every tick, so a 4:3 player's game must compute exactly what a 16:9 player's computes.

The game's own 4:3 mode changes logic. Its screen words (0x10546F3C/40) feed the stage frusta, which decide which background
controllers draw random values, and its 4:3 camera aspect reaches actor+0x6c8 in the combat state. So the game stays a 16:9
game in every value its logic reads, and only presentation changes.

## How

`PBD_DISPLAY_SHAPE=4:3` selects the shape; unset or `16:9` is the game's own picture. Setup starts its captures without
inherited switches, so its 16:9 checkpoints are laid out at 16:9 on every PC; it names 4:3 only to capture a 4:3 player's
own VS and Practice checkpoints.

| Where | What | Why it is presentation only |
|---|---|---|
| Presenter | the 1920x1080 picture fills a 4:3 rectangle; PBD's overlays keep the area a 16:9 picture has | the guest never sees it; `rsx::avconf` stays 16:9 |
| Display object + 0x69 | 0 (4:3 layout), written at the camera setup | read by layout code only once the camera is handed 16:9 |
| Camera setup, after its flag loads (0x81708, 0x81794) | r0 = 1 | the camera always takes the 16:9 aspect; emitted in every run, so no stored flag can reach the camera |
| HUD rect scaler, 4:3 branch (0x132c70) | f10 = display width / 1620 | x of the bar group's draw rectangles, built on the stack for the graphics library |
| Graphics library projection load, after its copy (0x358714) | a 16:9 perspective copy gets y scale = x scale x 4/3 | the library's own copy at context + 0x70; the game's matrices stay as they are |

The flag follows the shape at every camera setup: a 4:3 run writes 0 and a 16:9 run puts back 1 if a memory image ever
held 0. The camera setup runs on the boot menus, when the game leaves character select and after every match. A 4:3 boot
has the flag at 0 before character select is laid out, so a checkpoint captured from it holds a 4:3 select, and its ticks
are identical to a 16:9 checkpoint start's. A 16:9 checkpoint restored by a 4:3 player shows that first select at its
16:9 layout; later screens are laid out for 4:3.

The HUD's 4:3 rectangles span 1620 units (1.5 x 1080), which is right only at 720x480, where width / 1620 equals the game's
own height / 1080. With width / 1620 the bar group lands where a 720x480 4:3 picture has it.

Each site's code is checked once by digest. If it differs, the site changes nothing: the camera then reads the flag as stored
and no flag is written, so logic stays the game's.

The camera probes reload r0 and the HUD probe reloads f10 after the call, in the call's own block, as the GPU sample reloads
r3. Objects that hold these sites are named with that reload (`ppu-object-names.md`).

## Limits

- A 4:3 player starts from the 4:3 checkpoints Setup captures for them; until they exist, the first character select
  after a 16:9 checkpoint restore keeps its 16:9 layout, shown in the 4:3 rectangle.
- PBD's overlays are drawn over the 16:9 area. A lobby set's notices and panels keep inside the 4:3 picture and take
  the places of the game's 4:3 fight HUD (`picture_layout` in `pbd_set_notices.h`); those places match the game exactly
  in a 16:9 window, where the 16:9 area and the picture share their height. Other overlays placed at a screen edge can
  sit in the side bars.
- Screenshots record the 1920x1080 picture, not the 4:3 rectangle. Clips are encoded at 960x720, with the overlays
  composed on the 16:9 area around the picture as the screen shows them (`clip_canvas`).
