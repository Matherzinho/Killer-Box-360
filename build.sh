#!/bin/bash
# ki360: builds KillerInstinct.xex. No game data goes in: the game comes from the player's own files, on the console.
#   XSDK_HOME  folder holding xsdk/ and xsdk-gcc/ (default $HOME)
#   WORK       where UltraCombo and the build go (default ./build-work)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
XSDK_HOME="${XSDK_HOME:-$HOME}"
WORK="${WORK:-$HERE/build-work}"
mkdir -p "$WORK"
UC="$WORK/UltraCombo"
if [ ! -d "$UC/.git" ]; then
	git clone -q https://github.com/thefixinhixon/UltraCombo "$UC"
	git -C "$UC" checkout -q "$(cat "$HERE/patches/base-commit.txt")"
	git -C "$UC" apply "$HERE/patches/ultracombo-xsdk.patch"
fi
export HOME="$XSDK_HOME"
cmake -S "$HERE" -B "$WORK/xbox" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$XSDK_HOME/xsdk/cmake/xsdk.cmake" -DCMAKE_BUILD_TYPE=Release -DULTRACOMBO_DIR="$UC"
cmake --build "$WORK/xbox"
mkdir -p "$HERE/build"
cp "$WORK/xbox/KillerInstinct.xex" "$HERE/build/"
ls -la "$HERE/build/KillerInstinct.xex"
