#!/bin/sh
# Builds PSP EBOOTs for Ruby and/or Sapphire.  Usage: psp/build.sh [ruby] [sapphire]
# Needs the PSP toolchain (https://pspdev.github.io) and the normal setup in INSTALL.md.
set -e
cd "$(dirname "$0")"
GPSP_COMMIT=6d362f608b1ea758062c8a0720f921946229ecf6
JOBS=$(nproc 2>/dev/null || echo 2)

command -v psp-gcc >/dev/null || { echo "psp-gcc not found: install pspdev and add \$PSPDEV/bin to PATH" >&2; exit 1; }

if [ -z "$GPSP" ]; then
    GPSP=$PWD/gpsp
    [ -d "$GPSP" ] || git clone https://github.com/libretro/gpsp "$GPSP"
    git -C "$GPSP" checkout -q "$GPSP_COMMIT"
fi

[ $# -gt 0 ] || set -- ruby sapphire
for game in "$@"; do
    case $game in
        ruby) version=RUBY name=PokemonRuby ;;
        sapphire) version=SAPPHIRE name=PokemonSapphire ;;
        *) echo "unknown game: $game" >&2; exit 1 ;;
    esac
    make -C .. -j"$JOBS" GAME_VERSION=$version
    rm -f EBOOT.PBP
    make -j"$JOBS" GAME=$game ROM="$PWD/../poke$game.gba" GPSP="$GPSP"
    mkdir -p "out/PSP/GAME/$name"
    mv EBOOT.PBP "out/PSP/GAME/$name/EBOOT.PBP"
    echo "Built psp/out/PSP/GAME/$name/EBOOT.PBP"
done
