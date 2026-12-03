# Project-X (Special Edition '93) - native port (work in progress)

Same approach as Rainbow Islands, but generic: the WHDLoad installer's slave runs unchanged inside the
emulator and its calls into WHDLoad (disk loading, patch lists, executable relocation, ATN! unpacking,
CRC16, settings tags, file load/save) are serviced natively (`src/whdload.c`).
No game data is included: the game is installed from your own copy (the WHDLoad .lha).

Status: boots, loads, unpacks and patches like WHDLoad; intro, title and level 1 gameplay run (hi-res, interlace, sprites rendered).
Next: display features the game needs (hi-res, interlace, hardware sprites), then the SDL front end.
