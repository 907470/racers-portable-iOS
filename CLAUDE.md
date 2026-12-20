# racers-portable — agent notes

Cross-platform port (SDL3) of the [LEGO Racers decompilation](https://github.com/isledecomp/racers), modeled on [isle-portable](https://github.com/isledecomp/isle-portable). Windows/Linux/macOS today; emscripten deferred.

## Ground rules

- **The decompilation is the source of truth.** `LEGORacers/`, `GolDP/`, `common/` and `util/` come from the upstream decomp (git remote `racers`) and must stay mergeable: keep reccmp annotations (`// FUNCTION:`, `// GLOBAL:`, …) intact and do not rename or reorganize decomp code here.
- **Upstream-first policy.** Any change the original 32-bit binary could still byte-match (type modeling, renames, restructuring) is made in the decomp repo first — verified there with a full reccmp report diff — and arrives here by merge/rebase. Only genuine portability work is made directly in this repo.
- **Keep the touched-file surface tiny.** Rewritten app boundary: `LEGORacers/src/app/main.cpp`, `win32golapp.cpp`, `LEGORacers/src/video/` (player, AVI demuxer). Everything else in decomp directories should compile unmodified against the `miniwin/` headers; pointer-width fixes are a few lines each and tagged `// 64-bit compatibility:`. Platform hooks in decomp-adjacent code are tagged `// [library:xxx]` (window, filesystem, synchronization, input, audio, 2d, 3d, video, config).
- All platform work lives in `miniwin/` (DirectDraw/D3D6-IM, DirectSound, DirectInput 5 and a small Win32 surface over SDL3 + miniaudio) and `3rdparty/` (vendored FFmpeg n4.4.4 Indeo 5 decoder behind a minimal shim; `Indeo5_Open/Decode/Close`).
- `clang-format` everything you touch (CI-enforced; the vendored FFmpeg sources under `3rdparty/ffmpeg-indeo5/` except the wrapper are exempt and must stay byte-unmodified).

## iOS port

Built by `.github/workflows/ios.yml` into an unsigned `.ipa` (`packaging/ios/`, icon credits in `ICON_CREDITS.md`). Game data (LEGO.JAM, `*.TUN`, `*.AVI`), `racers.log` and an optional `env.txt` live in the app's Documents folder (visible in the Files app). `env.txt` is `KEY=VALUE` per line and feeds the `RACERS_*` variables.

Display: the logical frame is 480 high and as wide as the screen's aspect ratio (`-horzres`/`-vertres` defaults in `main.cpp`, e.g. ~1040x480 on a 19.5:9 iPhone). The race fills the screen; menus, loading screens and cinematics are a centered 4:3 through the 2D canvas, which the SDL GPU (Metal) backend presents like the GXM one (`MiniwinSdlGpuBackend::UpdateViewport` and the final blit). `RACERS_ARGS="-horzres 640 -vertres 480"` in env.txt goes back to plain 4:3.

Touch settings (all optional, read once; `miniwin/src/dinput/touch.cpp`):

- `RACERS_TOUCH_SCALE=0.6..1.6` button size, `RACERS_TOUCH_OPACITY=0.2..1` overlay opacity.
- `RACERS_TOUCH_LEFT=1` left-handed: action buttons on the left, steering drag on the right half.
- `RACERS_TILT=1` steer by tilting the device (accelerometer; the throttle is always on, BRAKE still brakes); `RACERS_TILT_SENS=0.5..2` (1 = full lock at 35 degrees), `RACERS_TILT_INVERT=1` flips the direction. The neutral angle is captured each time control opens (GO, pause CONTINUE, respawn).
- `RACERS_TOUCH_AUTOHIDE=0` keeps the touch controls while a gamepad is connected (by default they hide and ignore fingers during races).

The overlay look (glass discs, accent rims, eased press, tilt gauge) is `miniwin/src/d3d/backends/overlay.cpp`; it is pure vertex-colour geometry.

Settings panel (Metal/SDL GPU backend only; `miniwin/src/settings/settings.cpp`): in the menus, after the first touch, a gear in the top-right (in the black side bar when there is one) opens a panel; tapping a row cycles its value, which is applied live where possible, exported to the environment and rewritten into `env.txt`. Options marked `*` need an app restart. Text is baked from RacersFont (`MiniwinHiResFont_BakeAtlas`) and drawn through `MiniwinRenderBackend::DrawOverlayTextured`; without the font or on other backends the gear is hidden.

- `RACERS_MSAA=0|2|4` (default 4, restart): multisampled scene target resolved into the scene texture (`miniwin/src/d3d/backends/sdlgpu/renderer.cpp`); falls back to the largest supported count.
- `RACERS_TEX_FILTER=0|1|2` (default 0, live): 0 original, 1 trilinear mip-mapped filtering for 3D draws, 2 adds 8x anisotropy. 2D art and fonts keep their own filtering. Mip levels are created for textures loaded after the mode is on, so a switch shows fully on the next screen/race load.
- `RACERS_FONT=0` now only stops the menu font replacement; the font still serves the settings panel.

## Vita port documentation

`packaging/vita/sce_sys/` holds the LiveArea assets. They reach the device only through a VPK
install, and a reinstall over an existing bubble keeps the app's old registration: when the
LiveArea assets change in kind (new files, not new pixels), delete the bubble and install fresh.

## Building

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
```

`DOWNLOAD_DEPENDENCIES=ON` (default) fetches SDL3 at a pinned release; with it OFF, a system SDL3 is found via `find_package`. A game installation (LEGO.JAM, `*.TUN`, Indeo 5 `*.AVI`) is required to run: `./build/LEGORacers --path <gamedir>`.

## Testing aids (environment variables)

- `RACERS_AUTOKEY="ms:scancode[:holdMs],..."` — scripted key injection (SDL scancodes; Alt/Ctrl/Shift chord state is tracked).
- `RACERS_TOUCH=0` — ignore the touchscreen entirely (the Vita defaults to off; `RACERS_TOUCH=1` in env.txt opts it in there).
- `RACERS_TOUCH=1` — mouse-as-finger testing: SDL mouse→touch synthesis feeds the touch layer so drag-steering/buttons/taps work without a touchscreen (touch-synthesized menu clicks are suppressed for these fingers to avoid doubling the real mouse).
- `RACERS_AUTOTOUCH="ms:d|m|u:nx:ny[:finger],..."` — scripted touch injection (normalized window coords; hold taps ≥50 ms so the per-frame edge polling sees them; `finger` defaults to 1, so a concurrent second finger needs an explicit `:2`).
- `RACERS_DUMP_EVERY=ms:prefix` / `RACERS_DUMP_FRAME=N:path` — periodic / single-frame screenshots.
- `RACERS_WATCHDOG=<ms>` — reports game-thread stalls with the miniwin phase they occurred in; slow operations (>30 ms) log themselves.
- `RACERS_GL_STATS=1` — per-100-frame draw stats and frame-time min/avg/max (run with `SDL_LOGGING="*=info"`).
- `RACERS_VSYNC=1`, `RACERS_WINDOW_TITLE=...` — vsync A/B lever; distinct window title for scripted test instances.
- `RACERS_GXM_MSAA=0|2|4` — Vita only: scene anti-aliasing level (default 4). On the Vita, variables are read from `ux0:data/racers/env.txt` (`KEY=VALUE` per line).
- `RACERS_VITA_CLOCKS=cpu,bus,gpu[,xbar]` — Vita only: clocks in MHz at start (stock 333,222,111), for measuring lower settings.
- `RACERS_SKIP_MOVIES=lmicmp.avi,...` — skip the named intro movies outright, without a frame shown. On the Vita every movie, the LEGO logo included, can also be skipped in-game with any key, click, gamepad button or tap (the player ignores the game's "not abortable" flag there).

## Player-facing options

`--path <dir>`, `--language <index>`, `--scale letterbox|stretch`, `--resolution native|original`, plus the original arguments (`-window`, `-novideo`, …). No `-window` means fullscreen. Alt+Enter toggles fullscreen.

Wide display modes (`-horzres 960 -vertres 544` on the Vita): the race scales itself, but menus, loading screens and 2D cinematics are fixed 640x480 layouts. The backend presents only that 640x480 corner, scaled, while the game is outside a race (`MiniwinSet2DCanvas`/`MiniwinGet2DCanvas` in `miniwinapp.h`; GXM backend only so far). Game-side hooks are tagged `// [library:2d]` (racesession.cpp, loadingscreen.cpp, menuinputdispatcher.cpp).

Vita defaults (main.cpp, overridable through `RACERS_ARGS`): `-horzres 960 -vertres 544`, `--scale stretch`, touch layer off. Buttons: the joystick button order reported to the game is the default binding order (`g_joystickButtons` in `miniwin/src/dinput/dinput.cpp`); on the Vita that is Cross accelerate, Square brake, L power-up, Triangle camera, Select HUD, R power slide, Circle look back, and Start is turned into Escape (pause) in `win32golapp.cpp`. In the menus the Vita maps Cross alone to "select", Circle to event 0xc (the back arrow's activation key, set in `MenuGameScreen::CreateTextButton`; 7, 9, 0xa and 0xb are previous/next in the selector widgets and 6/8 are the dispatcher's focus keys, so the back event must be none of those), Square to 5 (backspace in name entry) and L/R to 7/9 (previous/next letter); see `MenuInputHandler::MapAllJoystickButtons`. The driver's license name field always uses the original's joystick editing on the Vita (`driverlicensescreen.cpp`).

Touch (touchscreens/web): always-on additive controls — left-half drag steers (thumb held = throttle), drawn buttons for power-up/slide/brake + pause/look-back, tap-to-click menus, pause-dialog ▲✓▼ cluster, OSK name entry. Single local player only: Versus split-screen sessions stand the whole layer down (no overlay, fingers ignored; menus unaffected). Layer lives in `miniwin/src/dinput/touch.cpp` + `miniwin/src/d3d/backends/overlay.cpp`; game-side hooks are tagged `// [library:input]` (playercontrols.cpp, racesession.cpp, menutextfield.cpp, driverlicensescreen.cpp).

## Hi-res menu fonts (optional)

If `RacersFont.otf` (or any TTF/OTF via `RACERS_FONT_FILE`) is found — game folder / iOS Documents first, then next to the executable / in the app bundle, where the iOS build ships it from `3rdparty/racersfont/` — the menu bitmap fonts are re-rendered from it at load time (`miniwin/src/font/hirefont.cpp`, vendored `3rdparty/stb/stb_truetype.h`): white fill with a dark outline (SDF-based), tinted by each font's text colour, in an atlas `S`x denser than the logical frame (`S` = 2..6 from the display, `RACERS_FONT_SCALE` overrides). Glyph advances come from the TTF; `RACERS_FONT_SIZE` (0.5..1.6) scales the glyphs in the line box. Without the file, or if anything fails, the original bitmap fonts are used. RacersFont is by Davide Azzaretto ("Envy"), GPL-3.0, credited in `3rdparty/racersfont/README.md`; no other font is bundled. Only fonts loaded between `MiniwinHiResFont_BeginScope/EndScope` (menu tables) are replaced; `RACERS_FONT_SCOPE=all` also replaces race/HUD/cutscene fonts, `RACERS_FONT=0` disables. Hooks are tagged `// [library:2d]` (golfont.cpp, golfontbase.cpp DrawGlyphRun, menumanager.cpp, menuscreen.cpp).
