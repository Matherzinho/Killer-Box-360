#!/bin/bash
# The machine and the translator for big-endian Linux, to run under qemu-ppc64 (apt: gcc-powerpc64-linux-gnu qemu-user).
#   tests/build.sh ULTRACOMBO_DIR OUT_DIR
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
U="$1/src"; O="$2"; CHDR="$U/third_party/libchdr"
mkdir -p "$O"
CC="powerpc64-linux-gnu-gcc -O2 -static -w -fno-strict-aliasing -ffp-contract=off -fno-pie -no-pie -DKI_TEST -DKI_XBOX -DKI_JIT -I$HERE/../src -I$U -I$HERE/stub"
$CC -c -I"$CHDR/include" -I"$CHDR/deps/lzma-26.02/include" -I"$CHDR/deps/miniz-3.1.2" -I"$CHDR/deps/zstd-1.5.7" -o "$O/chdr.o" "$U/third_party/libchdr_all.c"
$CC -o "$O/ki_test" "$HERE/ki_test.c" "$HERE/../src/jit.c" "$U/cpu.c" "$U/disasm.c" "$U/mem.c" "$U/ide.c" "$U/dcs.c" "$U/adsp.c" "$U/rec.c" "$U/rec_none.c" \
	"$U/game.c" "$U/game_ki1.c" "$U/game_ki2.c" "$O/chdr.o" -lm -pthread
