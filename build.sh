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
# Dear ImGui, for the menu: the same commit as the Diddy Kong Racing port's.
IMGUI="$WORK/imgui"
if [ ! -d "$IMGUI/.git" ]; then
	git clone -q https://github.com/ocornut/imgui "$IMGUI"
	git -C "$IMGUI" checkout -q 776bf2ab0d61e719e58f2c6d27d109ab5dcf2af1
fi
export HOME="$XSDK_HOME"
cmake -S "$HERE" -B "$WORK/xbox" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$XSDK_HOME/xsdk/cmake/xsdk.cmake" -DCMAKE_BUILD_TYPE=Release -DULTRACOMBO_DIR="$UC" -DIMGUI_DIR="$IMGUI"
cmake --build "$WORK/xbox"
mkdir -p "$HERE/build"
cp "$WORK/xbox/KillerInstinct.xex" "$HERE/build/"
ls -la "$HERE/build/KillerInstinct.xex"
