# 4:3 display shape

Code: `rpcs3/Emu/PBD/core/display/pbd_display_shape.h`, the probe handler in `rpcs3/Emu/PBD/emulator/game/pbd_fn_hook.cpp`,
the site lists in `pbd_function_hook_configuration.cpp`, the register reload in `rpcs3/Emu/PBD/emulator/game/pbd_ppu_translation.inc` (included by `PPUTranslator.cpp`), and the
output rectangle in `rpcs3/Emu/RSX/VK/VKPresent.cpp` and `rpcs3/Emu/RSX/GL/GLPresent.cpp`.

## Shared state

The aim is to let players choose different shapes without changing the fight. The game's own 4:3 mode does change it: its
screen words decide which background controllers draw random values, and its camera aspect reaches the combat state. So
the game stays a 16:9 game in the values its logic reads, and only the picture changes.

Peers compare confirmed state when matching reports arrive. Playback checks the recorded regions available for comparison.
The camera probes keep the 16:9 aspect for game logic and change the picture separately.

## View settings

`PBD_DISPLAY_SHAPE=4:3` selects the narrower picture. The default is 16:9. Setup can capture 4:3 checkpoints.
At 4:3, `PBD_DISPLAY_VIEW=arcade` selects the arcade preset. The default preset models a PS3 on a 4:3 television.

| Where | What | Why it is presentation only |
|---|---|---|
| Presenter | the 1920x1080 picture fills a 4:3 rectangle; PBD's overlays are drawn over it | the guest never sees it; `rsx::avconf` stays 16:9 |
| Display object + 0x69 | 0 (4:3 layout), written at the camera setup | read by layout code only once the camera is handed 16:9 |
| Camera setup, after its flag loads (0x81708, 0x81794) | r0 = 1 | the camera always takes the 16:9 aspect |
| HUD place table (0x1006a660), arcade view only | the arcade's places, written at the camera setup | rows of constants only layout code reads; in no compared range |
| HUD rect scaler, 4:3 branch (0x132c70) | f10 = display width / 1620 | x of the bar group's draw rectangles, built on the stack |
| View load of the fight's camera, after the library's copy (0x81568) | the depth word + the 4:3 camera's step forward | the library's own copy at context + 0x20 |
| Projection load of the graphics library, after its copy (0x358714) | the camera's x scale for the view's lens, y scale = x scale x 4/3 | the library's own copy at context + 0x70 |

The two camera sites are in every run, 16:9 too, so no stored flag can reach the camera. The projection site changes only
a 16:9 perspective matrix; the game's own matrices stay as they are.

### 4:3 camera position

On a 4:3 television the game keeps its lens nearly as it is and lets the camera come closer. The lens is the shot's own angle,
50 degrees in a fight, times a widening: 1.07 at 16:9 and 15/14 at 4:3. The least distance from the point it looks at is 4200
units, against 5000 at 16:9, or 5400 for some pairs. Beyond the least distance both cameras stand where the fighters fit:
`1120 + 25/27 x` their width in the picture with 500 units added on either side, or 2.5 x their difference in height
(`settled_step`). Both look at the same point from the same direction. The camera reaches the compared combat state, so it
stays where 16:9 puts it, and the library's copy of its view is moved forward instead. A view (`standard_view`) is the least
distance it uses and its widening. The projection load tells the camera's lens from the plain 50 degree lens of other passes,
which is alike in both shapes, by the camera's own angle and widening.

The view probe changes the depth word in the graphics library's copy. The projection probe adjusts the lens separately.

`camera_step` follows the game's own movements, counted in the game's frames, so frames simulated again after a rollback do not
advance it:

- it goes a tenth of the way to the settled step each frame;
- at a round's start both cameras come in from the same far place, and the step is the same share of the settled one as the
  16:9 camera has come of its way;
- intros, knock-out shots and win poses are placed by the game (`follows_fighters`) and have no step;
- after a gap of more than 30 frames it resets, starting at zero during an approach and at the settled step otherwise for a tracking shot.

### The arcade view

Both presets use a minimum distance of 4,200 game units. The PS3 preset widens the lens by 15/14.
`arcade_view` uses a factor of 1 and its own HUD coordinates.

The fight HUD is laid out from a table at 0x1006a660 with two rows for each element, for 4:3 and for 16:9. The view replaces
the 4:3 rows of the life bars, the timer, the round lamps, the fighters' names, the players' names, the rank plates and the
labels above the bars. Round announcements keep their own positions.

### Layout

When the camera probe runs and the display object is writable, it sets the layout flag to 0 for 4:3 or 1 for 16:9.
The HUD spans 1,620 units at 4:3. Its horizontal scale, width / 1620, equals height / 1080 at any 3:2 resolution,
including 720×480.

Each site's code is checked once by digest. If it differs, the site changes nothing: the camera then reads the flag as stored
and no flag is written, so logic stays the game's.

The camera probes reload r0 and the HUD probe reloads f10 after the call, in the call's own block, as the GPU sample reloads
r3. Objects that hold these sites are named with that reload (`ppu-object-names.md`).

### PBD's overlays

The overlays are laid out on a 1280 x 720 canvas (`pbd_overlay_fit.h`). The canvas always has the picture's full height. A 4:3
picture shows its middle 960 units, x 160 to 1120, whatever the window's shape, so an overlay stands in the same place of the
picture in a 16:9 window and in a 4:3 one.

- A lobby set's notices and panels have a 4:3 layout of their own, for either view (`picture_layout` in
  `pbd_set_notices_layout.h`).
- Every other screen is drawn at 3/4 of its size, which brings its whole width into the picture. Each part holds one line of
  the canvas in place: menus the middle, the control bar the foot, the readouts their bottom edge (`overlay_canvas::across`).
- Practice's Attack Info stands over Frame Data at the picture's edge, under the command history. Beside each other they would
  cover the fighters.
- Every pointer finds its canvas point from the picture's rectangle with one function (`under_pointer`), and the controls'
  targets are published where they are drawn.

At 16:9 no layout changes. The emulator's own overlays keep the area a 16:9 picture has.

## Limits

- Text drawn at 3/4 of its size is smaller at 4:3 than at 16:9 on a screen of the same height.
- Screenshots record the 1920x1080 picture, not the 4:3 rectangle. Clips are encoded at 960x720, with the emulator's own
  overlays composed on the 16:9 area around the picture (`clip_canvas`) and PBD's on the picture.
