# Rainbow Islands – native build (static recompilation)

A native PC version of the Amiga game, built from **your own copy** (the WHDLoad install
`RainbowIslands_v1.4.1_0012.lha`). The game's own 68000 code runs unchanged – through a built-in
interpreter, or translated to C at build time – and the Amiga hardware (custom chips, copper, CIAs,
blitter, display, Paula sound) is provided by a small C runtime.
No game code or data ships with this project – `build.py` produces it from your archive.

Status: a self-installing Windows exe (no game data inside) that plays the game with graphics, sound,
keyboard and gamepad. Features:
- **Smooth motion at any refresh rate** – true in-between frames (objects and scrolling drawn at their
  in-between positions) for 60/120/144 Hz screens, while the game itself still runs at 50 Hz.
- **HD art** – every tile and sprite drawn as a high-resolution version, made automatically from the game's
  own graphics; your own artwork can replace any of them (see *HD art*).
- **4K** – per-monitor DPI aware, sharp even scaling at any screen size.
- Pixel-art filters (Scale4x, Eagle), CRT scanlines, GPU shaders (sharp bilinear, CRT, curved CRT).
- Widescreen side fills, run-ahead (one frame less input lag), save anywhere in 10 slots,
  a secrets tracker for the diamond colours, infinite lives option.

## Get the Windows exe

`RainbowIslands.exe` contains **no game code or data**. On first run it asks for your WHDLoad archive
(`RainbowIslands_v1.4.1_0012.lha`), installs the game from it and starts. Because it contains nothing
from the game, it can be built once and shared.

**Ready-built:** the repository's **Actions** tab → latest *Build Windows exe* run → *Artifacts* →
**RainbowIslands-windows-x64** (`RainbowIslands.exe` + `SDL2.dll`).

**Your own copy of the repository – let GitHub build it (no compiler on your PC):**
1. Create a GitHub repository and push this folder to it (including `.github/workflows/windows.yml`).
2. Open the repository's **Actions** tab; the "Build Windows exe" run starts automatically.
3. When it finishes, download **RainbowIslands-windows-x64** from that run's *Artifacts*
   (`RainbowIslands.exe` + `SDL2.dll`). Pushing a tag such as `v1.0` also attaches a zip to a Release.

**Or build it yourself** – needs CMake and a C compiler (Visual Studio or MSYS2/MinGW) plus SDL2;
no Python and no game files are needed for this default build:
```
cmake -S . -B out -A x64 -DSDL2_DIR=C:\SDL2\cmake        (MSYS2: -G "MinGW Makefiles", no -A)
cmake --build out --config Release
```

### First run
A setup screen asks for the archive: press **Enter / A** to open a file dialog, or **drag the .lha onto
the window** (or onto `RainbowIslands.exe` itself). The archive is checked – damaged files, other archives
and other releases of the game are refused with a clear message – then installed, and the game starts.
A bare `Disk.1` from the archive is accepted too.

Install folder (also holds settings and saves): `%APPDATA%\RainbowIslandsNative\RainbowIslands\`
(Linux: `~/.local/share/RainbowIslandsNative/RainbowIslands/`).
Portable mode: if a `data` folder with the installed files sits next to the exe, that folder is used
instead. `--reinstall` shows the setup screen again.

### Interpreter and recompiled builds
The default exe runs the game's 68000 code through the built-in interpreter: it plays 60 seconds of game
in under a second of CPU time, and was verified byte-identical to the reference emulator (CPU, all
512 KB of RAM, every frame). The statically recompiled version is still available for people who
generate it from their own copy:
```
python build.py RainbowIslands_v1.4.1_0012.lha
cmake -S . -B out -DRI_RECOMP=ON -DSDL2_DIR=...
cmake --build out --config Release
```

## Playing
Run `RainbowIslands.exe`. After the one-time setup, a settings menu opens first:

| setting | choices |
|---|---|
| Display | window / fullscreen |
| Resolution | your monitor's modes plus common sizes (1280×720, 1920×1080, 2560×1440, 3440×1440, 3840×2160 …); "desktop" in fullscreen |
| Picture | original 4:3 (centred) / stretch to fill / integer scale (square pixels) |
| Filter | sharp / smooth / pixel art (Scale4x) / pixel art (Eagle) / CRT scanlines |
| HD art | on (default) / off – see *HD art* |
| GPU shader | off / sharp bilinear / CRT / CRT curved (OpenGL) |
| Frame rate | match monitor (default) / 50 / 60 / 100 / 120 / 140 / 144 |
| Smooth motion | interpolate (default) / frame blend / off |
| Run-ahead | on (default, one frame less input lag) / off |
| Widescreen playfield | off / decorative border / extended scenery / blurred mirror (fills the sides of a wide screen; the level itself is 320 pixels wide) |
| Jump | up = jump (Amiga) / jump button |
| Sound | on / off |
| Infinite lives | off / on |

Keyboard: up/down select, left/right change, Enter start, Esc quit. Gamepad: d-pad or stick, A or Start to
start. Choices are saved in `ri_settings.txt` in the install folder. `--no-menu` skips the menu; `--lives`, `--jump-button`,
`--no-sound`, `--fullscreen` override the saved settings.

### Frame rate
The game itself always runs at **50 Hz**, exactly as on a PAL Amiga – its speed, physics and music never
change. The frame-rate setting controls how often the **screen** refreshes:

- When it matches your monitor (or *match monitor* is chosen) the display's vsync paces the picture;
  otherwise a precise timer does. In exclusive fullscreen (a chosen resolution) the monitor is asked for
  that refresh rate. If vsync is requested but not honoured by the driver, the game notices and falls
  back to the timer.
- The game is clocked by the PC's high-resolution timer at exactly 50.000 Hz, so its speed never drifts.
  Sound follows it through dynamic rate control: each frame's audio is resampled by at most 0.5 %
  (inaudible) to keep ~80 ms buffered, so the sound card can neither slow the game nor run dry.
- **50 fps in fullscreen** asks the monitor for a 50 Hz mode; many monitors and TVs support it, and then
  scrolling is perfectly smooth, exactly as on a PAL Amiga.
- **Smooth motion – interpolate** (default) draws true in-between frames: for every screen refresh the
  playfield is rebuilt from the game's own draw calls with objects and scrolling at their in-between
  positions, at 4x resolution. 120 and 144 Hz screens get fluid motion; the game's logic is not touched.
- **Frame blend** cross-fades between the last two game frames instead (slightly soft on fast movement).
  *Off* shows each game frame as soon as it is ready.
- **Run-ahead** computes one frame ahead and shows that, so controls respond one frame (20 ms) sooner.
- **4K and other large screens:** the picture is enlarged by the largest whole number with every pixel the
  same size, and only the small remaining step is smoothed – no uneven pixels, no blur. For example 4K
  fullscreen: 3840×2160 with the 4:3 picture at 2880×2160.

### Game menu – save anywhere
In game, **Esc** (or the pad's **Back / Select** button) pauses and opens the game menu:
**Resume, Save game, Load game, Quit to settings, Quit game.**

- **10 save slots**, kept in the install folder's `saves/` folder (`slot01.sav` … `slot10.sav`). Each shows the date and time
  it was saved, the island, the play time and a screenshot of that moment. Saving over a used slot asks
  for confirmation; empty slots are greyed out when loading.
- A save is a snapshot of the whole machine (CPU, all 512 KB of chip RAM, custom chips, copper, CIAs,
  sound), so loading puts you back on exactly that frame – mid-jump, enemies where they were. Tested:
  a game saved and reloaded in a fresh process reaches a byte-identical state to one never interrupted.
- Saves are written to a temporary file and then renamed, so a crash never leaves a half-written slot.
- Saves belong to this build: they are not interchangeable with WinUAE or WHDLoad save states.
- "Quit to settings" ends the current game (save first if you want to keep it).

| | classic (default) | jump-button mode |
|---|---|---|
| Arrows / WASD, d-pad, left stick | move, **up = jump** (as on the Amiga) | move; up does nothing |
| Space / Ctrl / Z, pad A | fire (rainbow) | fire |
| Pad B | fire | **jump** |
| X | (passed to game) | **jump** |

Jump-button mode is the same as the WHDLoad install's two-button option (Custom3=1): "up" is removed
from the stick and supplied by the jump button instead, so diagonals never jump by accident.
Switch modes with `--jump-button` or **F12** while playing; the window title shows the current mode.

| key | |
|---|---|
| F1, pad Start | start (1 player) |
| P | pause |
| F2 | secrets tracker: which diamond colours you have collected on this island (remembered per island) |
| F11 or Alt+Enter | fullscreen |
| F12 | switch jump mode |
| Home | diagnostics overlay (frame rate, timing) |
| Esc, pad Back | game menu (save / load / quit) |

Other keys go to the game (high-score names, title-screen codes). `--lives` = infinite lives.

Sound: four Paula channels mixed to stereo at 44.1 kHz (channels 0/3 left, 1/2 right, slightly blended)
through an A500-style low-pass filter. Video is paced on the audio queue, so sound and picture stay in step.
If no audio device opens, the game runs silently on a 50 Hz timer.

## How it is verified
`ri_headless` runs the same machine without a window and dumps CPU state, all 512 KB of chip RAM,
an executed-code map, rendered frames and (`--wav`) the audio. Against the Python reference emulator (tools in the
companion recomp package) the native build is **byte-identical**: same instruction and cycle counts,
same registers, same RAM, same pixels – checked over 1,500 frames of gameplay on three islands.
`test/lockstep.sh` repeats the check.

## HD art (replacement artwork, one piece at a time)
The game itself is not touched: its 68000 code, simulation and collision run exactly as before (chip RAM and
CPU state are byte-identical with HD art on or off). Only the picture changes. Every graphic the game draws is
recognised by a hash of its original pixels and the colours it is shown in:

| kind | what | identified from |
|---|---|---|
| `t_` | 8×8 background tile | the game's background store (a 256-line ring at `$5FF40`, tiles on an 8-pixel grid) |
| `s_` | sprite / object frame | the blitter's source graphic (mask + 4 bitplanes), unshifted |
| `o_` | object drawn by the CPU | its exact pixels |
| `c_` | 8×8 cell outside the playfield | score bar, title, island map, other screens |

**Nothing to set up:** HD ART is on by default. The game makes a high-resolution version of every graphic itself
as it first appears (an 8x pixel-art upscale with rounded diagonals, smoothed down to 4x so edges are
anti-aliased), keeps it in memory and draws it from then on. It learns the game's colour palettes as you play
(`hd_palettes.txt`) so fades look right straight away on later runs.

Your own art goes on top of that: if the `hd` folder (next to `data`) holds `<kind>_<hash>.png`, the 4x renderer draws that picture in place of
the original – at any resolution (32×32 for a tile is 4x; larger is scaled down), with alpha. Anything without a
picture is drawn from the original pixels (sharp, Scale4x or Eagle, as the FILTER setting says), so a pack can
grow one tile or sprite at a time. **HD ART** in the settings switches all of it on or off (it uses the 4x
renderer, so it works with smooth motion). While the game fades in and out, pictures keep their identity and are darkened
the same way (the full palettes are in `palettes.txt`).

Making your own art (optional):
1. Dump the originals while playing: `RainbowIslands.exe --hd-dump hd_dump` (each new graphic once, as a
   1x PNG, plus `index.csv` and `palettes.txt`; background tiles also get `context/` pictures with their
   surroundings). Play through the parts you want to cover.
2. Optional starter pack (smooth 4x upscale of everything, needs Python with numpy + Pillow):
   `python tools/hd_pack.py starter hd_dump hd` – never overwrites pictures that are already there.
3. Contact sheets to find things: `python tools/hd_pack.py sheet hd_dump sheets`.
4. Replace pictures in `hd/` with real artwork under the same names. Delete one to go back to the original.

Checks (`ri_headless ... --hd-dump DIR`, `--hd-pack DIR`, `--hd-render DIR`, `--hd-phase 0.5`):
an identity pack (every original enlarged 4x with nearest neighbour) reproduces the normal 4x picture
pixel for pixel – 364 frames on islands 1, 3 and 6, fades included – and an empty pack changes nothing.

## How the renderer works
`ri_headless --blitlog FILE --displog FILE` records every blitter operation and the display's bitplane
pointers; `tools/blitstats.py` summarises them (metadata only). Findings so far (Insect Island, 1,500 frames):
- The screen is double-buffered, 4 interleaved bitplanes, **exactly 320 pixels wide** with no horizontal
  scroll margin – levels are one screen wide, so a 16:9 view has no level content at the sides
  (side art / extended backdrop / 4:3 playfield is a design choice still to make).
- Only two kinds of blit are used: ~155 full-width background line copies per frame (plus 320×8-line strips
  when a new row scrolls in – pointing to 8-pixel tile rows), and masked sprite draws, one per bitplane.
- The palette is set a few times per frame; there is no copper sky gradient.
Because each frame is "background at scroll Y" + "list of sprite images at X/Y", the renderer
(`src/smooth.c`) captures these draw calls every update, rebuilds the playfield itself at 4x – exactly the
same picture at full time steps (checked against the real frame: 0 differing pixels) – and from that draws
in-between frames and the HD art. The game only ever sees its own 320×256 screen.

## Translated code and the interpreter
14,472 instructions (everything seen running plus everything found statically) are translated to C.
Anything else – including the RAM jump tables the game builds at start-up – runs through
`src/interp.c`, a 68000 interpreter with exactly the same semantics and timing. It was validated by
building a version with half the code untranslated: 46.5 of 51.7 million instructions went through the
interpreter and the result was still byte-identical to the reference. `ri_headless` reports how many
instructions were interpreted; adding new traces to `coverage/` and rerunning `build.py` translates them.

## Limits
- Sound has not been compared with real hardware or WinUAE yet (it is generated from the game's own
  register writes; levels and stereo look right).
- The automatic HD art is a smoothed enlargement of the original graphics, not new artwork; hand-made art
  can be added in the `hd` folder.
- F2 opens the secrets tracker, so it no longer reaches the game as its "2 players" key.
- Timing model is approximate (fine for this game; identical to the reference emulator).

## Layout
| path | |
|---|---|
| `build.py` | archive → `data/` → `build/game_recomp.c` |
| `tools/recomp.py` | the 68000 → C translator |
| `src/m68k_rt.h` | CPU state + instruction semantics used by generated code |
| `src/amiga.c` | memory bus, custom chips, copper, CIAs, blitter, display, Paula sound, disk |
| `src/smooth.c` | 4x renderer: draw-call capture, in-between frames, filters, HD art drawing |
| `src/gpu.c` | GPU shaders (OpenGL) |
| `src/secrets.c` | secrets tracker (F2) |
| `src/hdpack.c` | HD art pack: hashing, lookup, PNG read/write, dumping originals |
| `tools/hd_pack.py` | starter pack (smooth 4x upscale) and contact sheets from a dump |
| `src/interp.c` | 68000 interpreter for code without a translation |
| `src/main_sdl.c` | SDL2 front end and launcher menu |
| `src/menu.c` | settings file and the menu's pixel font |
| `src/saves.c` | save slots (file format, thumbnails) |
| `src/install.c` | first-run installer: LHA unpacking, version check, relocation |
| `src/platform.c` | UTF-8 file access, install folder, Windows file dialog |
| `src/core_interp_only.c` | CPU core for the default build (interpreter only) |
| `.github/workflows/windows.yml` | builds the Windows exe on GitHub |
| `src/main_headless.c` | validator / batch runner |
| `coverage/` | which addresses are code (address maps only, no game data) |
| `test/` | lockstep script, save/load test, SDL stand-in used only to test-build without SDL headers |
| `projectx/` | early copy of the Project-X engine; the port now lives in its own repository |
