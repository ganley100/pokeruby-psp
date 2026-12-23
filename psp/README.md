# PSP EBOOTs

Packages Pokémon Ruby and Sapphire as standalone PSP homebrew. Each `EBOOT.PBP`
holds the ROM built from this repository plus the [gpSP](https://github.com/libretro/gpsp)
GBA core (GPLv2) and its open-source BIOS. This is not a native port of the game code.

    psp/build.sh              # both games
    psp/build.sh ruby         # just one

Copy `psp/out/PSP` to the root of the memory stick. Needs custom firmware.

| PSP | Game |
| --- | --- |
| Circle / Cross | A / B |
| D-pad or analog nub | D-pad |
| L, R, Start, Select | same |
| Triangle (hold) | fast-forward |
| Square | screen size: full height, 1:1, stretched |

Save in-game as normal. The save is written to `game.sav` next to the EBOOT within
about a second, with the previous one kept as `game.bak`. `game.sav` is a plain
128 KB GBA save, so it can be swapped with other emulators. Link cable features
are not supported.
