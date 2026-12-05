# FPV drone mode

The marble can launch an FPV quadcopter and fly it through the fractal. The
drone runs real Betaflight firmware through [libfpv](../libfpv), so rates,
angle mode, arming and crashes behave like a real 5" quad. The marble stays
where it is as the pilot: the line-of-sight camera and the analog video link
are measured from it, so the picture gets noisy when you fly far away or
behind the fractal.

The FPV view looks like goggles: libfpv's video feed (F8 > Camera > "Video
feed", on by default) draws the analog link's snow, torn and rolling lines and
colour loss, the camera's 4:3 picture with black bars and the Betaflight OSD
inside the noisy signal. With its effects off, the view is the fisheye alone.
The game's HUD (timer, arrow, texts) is hidden in the drone's views.

The world is at real scale, per level: a level's gravity is taken as
9.81 m/s², so the marble is about 1.1 m across and a level spans tens to
hundreds of metres.

## Launching

F7 puts the drone down 2 m in front of the marble, where the game camera looks
(closer when the fractal is in the way), facing that way, upright on whatever
is there. It takes the ground up to 2 m above the marble's bottom and down to
4 m below it, never the top of an overhang the marble is under. A fractal is
bumpy everywhere, so the spot must also leave the frame room: if it doesn't,
the drone starts next to the marble instead, or just above the bumps and
settles. With no ground at all, it starts at the marble's height and falls.

It launches while a level is being played (not in the menus, the level editor
or the free camera). Pausing the game pauses the drone.

## What the drone does

- **Collision.** The drone collides with the fractal itself: libfpv's rays are
  traced through the same distance estimator the game's physics and shaders
  use, so it hits exactly what is drawn. The marble is solid too.
- **Moving fractals.** On animated levels the fractal keeps morphing while
  you fly, but at a quarter of its speed by default, so a 5" quad has a
  chance between the moving parts. F8 > Fly > "Fractal motion while flying"
  switches between 25 %, 50 %, 100 % and frozen. The whole level runs at that
  speed while a drone is out, the marble included. A surface that moves
  carries the drone resting on it, as a lift does.
- **Crushed.** When the fractal closes in on the drone anyway (it happens at
  full speed on Don't Get Crushed), it breaks all four props, as it would
  shatter the marble, and the drone is put back outside where there is room.
  R repairs it.
- **Pilot view.** F gives the marble back to you: the game's camera, HUD and
  controls, while the drone stays where it is, armed or not, flown by the
  radio. F7 goes back to the drone in the view you had. Meanwhile the
  line-of-sight camera and the video and RC links follow the marble. The
  game's keys are its own again (R restarts the level, which recalls the
  drone): F8 > Fly respawns the drone in front of the marble.
- **Move the marble here.** Y recalls the drone and puts the marble on the
  ground under it. That run no longer counts for the level's best time.
- **Recall.** The drone is recalled when the level ends, restarts or changes,
  or the game goes back to the menu.
- **Planet levels.** The drone falls towards the planet's centre, as the
  marble does, wherever it flies round it: angle mode levels it to the
  planet's surface under it, it launches upright on that surface, and the
  chase and line-of-sight cameras keep the planet's up.
- **Sound.** The motors are synthesized and mixed into the game's audio; hits
  use the marble's bounce sounds.

## Controls

| Action | Keyboard |
|---|---|
| Launch / recall the drone, back to it after F | F7 |
| Back to the marble, the drone left flying (pilot view) | F |
| Repair and respawn | R |
| Camera: FPV / chase / line of sight | V |
| Recall the drone and move the marble under it | Y |
| libfpv overlay (radio setup, presets, rates, camera, Betaflight CLI) | F8 |
| Pause | Esc or P |

F7 and F are the keys of every libfpv game. All five actions are also game
controls for the radio: F8 > Radio > "Set up game controls" puts them on
switches or buttons, so both hands stay on the sticks. F8 > Fly has buttons
for them too, next to the fractal motion setting.

To fly with the keyboard, Enter arms, W/S sets the throttle, A/D yaws and the
arrow keys pitch and roll (self-levelling). T toggles turtle mode. With a
gamepad (mode 2), A arms, the left stick gives throttle and yaw and the right
stick pitch and roll; the game's gamepad buttons wait while you fly.

For the real feel, plug in a radio (EdgeTX, OpenTX, ELRS, Crossfire in USB
joystick mode) and map it in F8 > Radio. Betaflight Configurator can connect
to `ws://localhost:5761`. The radio is libfpv's alone: its sticks and switches
never move the marble or the game camera, nor restart or pause the game, even
in the pilot view or with no drone out. `fpv.log` says which joysticks were
taken for radios.

Radio mappings, EEPROMs and settings are kept in libfpv's folder shared by
every libfpv game (`%APPDATA%\libfpv`, `~/Library/Application Support/libfpv`,
`~/.config/libfpv`, or `LIBFPV_DATA_DIR`). The log, `fpv.log`, is in the
game's own config folder (`assets` next to the game on Windows and macOS,
`~/.config/marblemarcher` on Linux). F8 > About names the build (commit,
dirty, branch) next to libfpv's, for bug reports.

## Limitations

- **macOS.** The game needs OpenGL 4.3 compute shaders, and macOS stops at
  OpenGL 4.1, so it builds there but doesn't run (as the README says for the
  game itself).
- **Render modes.** The drone and its shadow are drawn by the game's ray
  marcher; the "original" render mode, which marches the scene its own way,
  doesn't show the drone.

## Building

Build libfpv first (see its README). `LIBFPV_DIR` defaults to `../libfpv`,
and `LIBFPV_BUILD` to its `build/win`, `build/mac` or `build/linux` folder.
The game's own dependencies come from `tools/deps.sh`, which builds what a
system can't give it into `deps/<target>`.

```sh
# Linux
sudo apt install libsfml-dev libglew-dev libeigen3-dev libglm-dev
tools/deps.sh linux
cmake -B build/linux -DCMAKE_BUILD_TYPE=Release -DMM_DEPS=deps/linux -DFPV_DRONE=ON
cmake --build build/linux -j

# Windows, cross-compiled from Linux with MinGW-w64 (x86_64-w64-mingw32-g++)
tools/deps.sh win64
cmake -B build/win -DCMAKE_BUILD_TYPE=Release -DMM_DEPS=deps/win64 -DFPV_DRONE=ON \
      -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
cmake --build build/win -j

# macOS (SFML 2.6 for its scancodes: sfml@2, not SFML 3)
brew install sfml@2 glew eigen glm
tools/deps.sh mac
cmake -B build/mac -DCMAKE_BUILD_TYPE=Release -DMM_DEPS=deps/mac -DFPV_DRONE=ON \
      -DCMAKE_PREFIX_PATH="$(brew --prefix sfml@2)"
cmake --build build/mac -j
```

The game runs from its build folder, which gets the `assets`, `shaders`,
`levels`, `sound` and the other game folders. `libfpv.dll` (or
`libfpv.so.0`, or `libfpv.0.dylib`) is copied next to the executable, and the
game needs it at run time; the Windows build is linked statically otherwise
and only needs `openal32.dll` and `AntTweakBar64.dll`, which are copied too.
The video feed and the overlay are drawn by libfpv's `docs/renderers`
(`fpv_video_gl3.h`, `fpv_render_gl3.h`).

Without `-DFPV_DRONE=ON` the game builds as before, without libfpv.

To start every new player from your own Betaflight setup, pass a `diff all`
file as `-DFPV_BF_CONFIG=<file>`. It is imported on the first run and the
player's later changes are kept.

## Self test

`MM_FPV_TEST=<level name or number>[,chase|los][,sit][,rate=<x>][,secs=<s>][,round=<deg>]`
plays the level from the main menu, launches the drone and flies a scripted autopilot: it
arms, holds 1.5 m above the ground and cruises forward. `sit` leaves it on the
ground instead, with the fractal moving under it; `rate` sets the fractal
motion (1 is full speed), `secs` the length of the flight (20 s by default),
`round` (planet levels) first moves the marble that many degrees round the
planet, so the drone flies on its side. It writes telemetry (clearance to the
fractal, crushes, impacts) to `fpv_test.log` and screenshots to
`fpv_shot*.bmp` in the config folder, then quits the game.

## How it hooks the game

All new code is in `src/fpv/` (`fpv_mm.cpp`, the drone; `fpv_mm_gl.cpp`, its
OpenGL drawing). Changes to existing files are guarded by `#ifdef FPV_DRONE`
where they only matter to the drone:

- **Main loop.** `Main.cpp` initializes libfpv once the window exists, gives
  it every window event first, ticks the drone once per frame, and keeps the
  marble's and camera's controls from the game while you fly. It draws the
  goggles instead of the game's picture, hides the HUD in the drone's views,
  and draws the overlay last.
- **Camera.** `Scene` takes the drone's camera (position, full orientation,
  FOV and near plane) through `view_override` when it writes the renderer's
  camera.
- **Drone model.** `distance_estimators.glsl` adds the drone (frame, motors,
  props spinning, broken or gone) to the scene's distance field as a small
  signed distance model, so it is ray marched with the fractal and casts
  shadows; `Scene` passes its pose through new uniforms (`uniforms.glsl`).
- **Gravity.** On planet levels the drone's gravity points to the planet's
  centre at the drone, given to libfpv each tick (`fpv_world_set_gravity`).
- **Fractal motion.** The animation runs on its own clock (`Scene::morph_time`,
  advanced by `morph_rate` each physics frame) instead of the level timer, so
  the drone can slow it down; `FracParamsAt` gives the fractal at any time on
  that clock, for the marble's physics and for the drone's.
- **Build.** `CMakeLists.txt` builds with MinGW-w64 and a `deps` prefix as
  well as before, and with `FPV_DRONE` links libfpv and copies it next to the
  game; `cmake/build_info.cmake` names the build for F8 > About and the
  Windows version info (`src/fpv/game.rc`).
