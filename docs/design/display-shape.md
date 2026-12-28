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

A 4:3 picture comes in two views. `PBD_DISPLAY_VIEW=arcade` shows what the arcade cabinet shows; unset is what a PS3 shows on a
4:3 television. The switch is read only at 4:3, and both views start from the same 4:3 checkpoints.

| Where | What | Why it is presentation only |
|---|---|---|
| Presenter | the 1920x1080 picture fills a 4:3 rectangle; PBD's overlays keep the area a 16:9 picture has | the guest never sees it; `rsx::avconf` stays 16:9 |
| Display object + 0x69 | 0 (4:3 layout), written at the camera setup | read by layout code only once the camera is handed 16:9 |
| Camera setup, after its flag loads (0x81708, 0x81794) | r0 = 1 | the camera always takes the 16:9 aspect |
| HUD place table (0x1006a660), arcade view only | the arcade's places, written at the camera setup | rows of constants only layout code reads; in no compared range |
| HUD rect scaler, 4:3 branch (0x132c70) | f10 = display width / 1620 | x of the bar group's draw rectangles, built on the stack |
| View load of the fight's camera, after the library's copy (0x81568) | the depth word + the 4:3 camera's step forward | the library's own copy at context + 0x20 |
| Projection load of the graphics library, after its copy (0x358714) | the camera's x scale for the view's lens, y scale = x scale x 4/3 | the library's own copy at context + 0x70 |

The two camera sites are in every run, 16:9 too, so no stored flag can reach the camera. The projection site changes only
a 16:9 perspective matrix; the game's own matrices stay as they are.

### Where the 4:3 camera stands

On a 4:3 television the game keeps its lens nearly as it is and lets the camera come closer. The lens is the shot's own angle,
50 degrees in a fight, times a widening: 1.07 at 16:9 and 15/14 at 4:3. The least distance from the point it looks at is 4200
units, against 5000 at 16:9, or 5400 for some pairs. Beyond the least distance both cameras stand where the fighters fit:
`1120 + 25/27 x` their width in the picture with 500 units added on either side, or 2.5 x their difference in height
(`settled_step`). Both look at the same point from the same direction. The camera reaches the compared combat state, so it
stays where 16:9 puts it, and the library's copy of its view is moved forward instead. A view (`standard_view`) is the least
distance it uses and its widening. The projection load tells the camera's lens from the plain 50 degree lens of other passes,
which is alike in both shapes, by the camera's own angle and widening.

The step forward is one word, the depth the view adds to every point. The library derives every model's matrix, the culling
planes, the fog and the effects' views from this copy, so near and far things move as they do for a camera that stands nearer.
Passes with a view of their own, such as the light's view for the shadows, load it at other places and keep it, as they do in a
real 4:3 game; no backdrop is fixed to the camera. The step cannot go into the projection, though the sum is the same: the
library's culling tells a parallel projection by the last word of its matrix, which would then no longer be 0.

`camera_step` follows the game's own movements, counted in the game's frames, so frames simulated again after a rollback do not
advance it:

- it goes a tenth of the way to the settled step each frame;
- at a round's start both cameras come in from the same far place, and the step is the same share of the settled one as the
  16:9 camera has come of its way;
- intros, knock-out shots and win poses are placed by the game (`follows_fighters`) and have no step;
- after a jump of more than 30 frames (another match, a replay moved elsewhere) it starts settled.

In two recorded matches (12,350 frames), each played once at 4:3 and once at 16:9, the fighters' places were identical and
the camera's distance is within 1 % of the 4:3 run in 96 % of the frames and within 5 % in 99.5 %. What remains:

- A knock-out shot cut from the fight's own camera stands up to 19 % farther than on a PS3 for the ten frames it lasts.
- When a fighter is thrown higher than the least distance allows, the game's camera hurries and the step follows a sixth of a
  second late, up to 15 % off.
- The game's close-up lens is 41 degrees at 16:9 and 42.5 at 4:3; the picture keeps the narrower one, 4 % larger.

### The arcade view

The view is one row of values, `arcade_view`: the least distance, the widening and the HUD's places. They were measured on two
pictures of an arcade cabinet, on a stage whose models are the PS3's.

The camera solved from 45 points of the stage between 3500 and 25000 units away stands where the PS3's 4:3 camera stands, at a
distance of 4200, within 6 units. Its lens is 1.083 times as long: 50 degrees across, the shot's angle without a widening. The
one lens fits near and far points, with a mean error of 0.3 to 0.6 of a pixel at every depth.

The fight HUD is laid out from a table at 0x1006a660 with two rows for each element, for 4:3 and for 16:9. The view replaces
the 4:3 rows of the life bars, the timer, the round lamps, the fighters' names, the players' names, the rank plates and the
labels above the bars. The arcade has no players' names or rank plates; they take the same distance from the bars as on a PS3.
The lightning behind the fighters' names is drawn differently on the arcade, so it is placed to reach as far into the picture as
the arcade's. The announcements (ROUND, READY, FIGHT) are animations with places of their own and stay as the PS3 has them.

### When the layout follows the shape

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
  the places of the game's 4:3 fight HUD (`picture_layout` in `pbd_set_notices_layout.h`); those places match the game exactly
  in a 16:9 window, where the 16:9 area and the picture share their height. Other overlays placed at a screen edge can
  sit in the side bars.
- Screenshots record the 1920x1080 picture, not the 4:3 rectangle. Clips are encoded at 960x720, with the overlays
  composed on the 16:9 area around the picture as the screen shows them (`clip_canvas`).
