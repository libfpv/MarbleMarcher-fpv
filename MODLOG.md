# Marble Marcher FPV — MODLOG

Development journal. Historical: when it disagrees with FPV_DRONE.md or
libfpv's docs/INTEGRATION.md and libfpv.h, those win.

## Testing: the Windows build on the GPU only

- Test in game with the **Windows build** (`build/win-kamikaze` on this
  kamikaze dev machine, `LIBFPV_KAMIKAZE_DEV=1`), run from WSL as
  `./MarbleMarcher.exe`: it runs on Windows and renders on the GPU (RTX 3050
  Laptop; `fpv.log` says `GL: NVIDIA ... 4.6.0`). Its log, `fpv_test.log`
  and screenshots are in `build/win-kamikaze/assets`.
- **Not the Linux build.** Under WSLg it renders with Mesa llvmpipe on the CPU
  (`GL: Mesa / llvmpipe`), far too slow for the ray marcher, so its test
  results don't count. Build it to check that it compiles, nothing more.
- Self tests pass their variable through WSL:
  `MM_FPV_TEST="Around The World,chase,round=90,secs=14" WSLENV=MM_FPV_TEST ./MarbleMarcher.exe`.

## 2026-12-04: drone gravity on planet levels

Planet levels pull the marble towards the planet's centre (the origin), but
the drone always fell along −Y. libfpv had gravity hard-coded (SimITL's
physics, 9.81 along −Y), so it got a small new API:
`fpv_world_set_gravity(g)` (host units/s², NULL = default).

- libfpv: SimITL patch `0032-host-gravity` (`StateInput.gravity` drives the
  physics and the accelerometer; Betaflight's attitude is given relative to
  gravity), `Flight` (cargo, ground contact, altitude ray, video link
  elevation, shape bottom), hover feedback, chase/LOS camera up, the split
  build's wire op `kSetGravity`; docs in INTEGRATION.md "Gravity".
- Gotcha: SimITL hands Betaflight the sim's orientation directly
  (`imuSetAttitudeQuat`), not only the accelerometer. With just the physics
  turned, angle mode levelled to world-level and flipped the drone over on
  the planet's side (171° from the local up, props broken). Turning the
  attitude by the shortest rotation that takes the local up to +Y fixed it.
- Game: `SetGravity()` each tick (9.81 m/s² towards the centre at the drone),
  spawn search, the marble move (Y), the crush exit and the cameras use the
  local up (`UpAt`). New self-test option `round=<deg>` moves the marble
  round the planet first.
- Verified (Windows kamikaze build, RTX 3050): "Around The World" with
  `round=90` (local up ≈ −X): launches upright on the surface, takes off along
  the local up, holds 1.5 m, 0–3° from the local up in angle mode, no
  crushes; the chase view's horizon is the planet's surface. "Too Many Trees"
  (flat level) unchanged. libfpv's tests: 7/7 passed.
