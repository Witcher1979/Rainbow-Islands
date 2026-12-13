# Project-X (Special Edition '93) – early engine copy

This folder holds an early copy of the Project-X engine from when the port was started alongside
Rainbow Islands. **The Project-X port now lives in its own repository, `Witcher1979/project-x`**, which has
the current code, the Windows exe (self-installer, launcher, saves, gamepad, run-ahead, shaders, pixel-art
filters, 4K) and its own README.

The approach is the same as Rainbow Islands, made generic: the WHDLoad installer's slave runs unchanged
inside the emulated Amiga, and its calls into WHDLoad (disk loading, patch lists, executable relocation,
ATN! unpacking, CRC16, settings, file load/save) are answered natively (`src/whdload.c`). No game data is
included: the game is installed from your own copy (the WHDLoad .lha).

This copy is kept for reference only and is not built by this repository.
