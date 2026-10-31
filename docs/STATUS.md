# ki360 status

Killer Instinct and Killer Instinct 2 for the Xbox 360, from the player's files, on UltraCombo's machine (commit in
`patches/base-commit.txt`) with `src/jit.c`, a MIPS III to PowerPC translator that runs on the console, in xsdk's `.jit` pool.

## Test 1 (2026-10-31): never run on the console

- Big-endian: RAM stays in the guest's byte order, values swap at access (`le16`, `le32`, `le64` in `mem.h`, `lwbrx` in generated
  code). The interpreter on PowerPC under Xenia gives `ki_hash` (RAM, registers, cycles, pc, sound output) equal to the x86 PC's every
  20 frames over 1,500 frames, KI1 v1.4 and KI2 v1.4, running the regression's scripted fight (`tools/regress-*.txt`).
- Translator: under qemu-ppc64 (`tests/`). Xenia can't run it: a title's writes to its executable pages fault there, and
  `MmSetAddressProtect` doesn't change that. The verifier (`verify`) runs each block translated, sets its state and stores aside, then
  interprets from the same start and compares. Over 3,000 frames of each game, 30.3M (KI2) and 25.5M (KI1) comparisons, no
  mismatch. Only each block's first 3 runs are compared; blocks touching I/O or COP0 or stopping early are left out. It found a block
  ended by length re-running its last instruction (fixed).
- Without the verifier, chained, 4,400 frames of each with the script: frames seen, opening and fights right. Not comparable by hash
  (interrupts land at block boundaries).
- Picture: on Xenia into an offscreen texture, read back (`--readback_resolve=full`). Right.

Not established: speed, real output, sound output, pads, 32-bit mode (a title runs with MSR[SF] clear; qemu runs with it set, so
`gen_sltu` avoids the carry). The translator has never executed on Xenon.

Measured under qemu (no guide to the console's speed): 0.13 s a frame interpreted, 0.016 s translated.
From the fights: 60M guest instructions a second at most; helpers a frame ~2,000 (KI2) to ~10,000 (KI1, COP1 mostly), slow loads ~2,700
(the IDE data port, by nature).

## Tools

- `tests/ki_test.c`, built by `tests/build.sh`: `qemu-ppc64 ki_test ki2 RUN_DIR DISK FRAMES SCRIPT [verify] [nochain] [slice=N] [dump=N DIR]`.
- Flag files beside the .xex: `ki_interp.txt` (no translator), `ki_game.txt` (1 or 2), `ki_script.txt`, `ki_hash.txt` (frame to stop at,
  hash every 20), `ki_dump.txt` (frames between PPMs, `cache:`), `ki_nosave.txt`, `ki_dsw.txt`, `ki_nochain.txt`, `ki_verify.txt`, `ki_stop.txt`.

## Not done

Interpreted still: COP1, `lwl`/`lwr` and `ldl`/`ldr` with a memory operation between the halves, `div`. DCS on its own hardware
thread. Better scaling filters. A menu for options.
