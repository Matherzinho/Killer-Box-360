# ki360 status

Killer Instinct and Killer Instinct 2 for the Xbox 360, from the player's files, on UltraCombo's machine (commit in
`patches/base-commit.txt`) with `src/jit.c`, a MIPS III to PowerPC translator that runs on the console, in xsdk's `.jit` pool.

## Test 16 (2026-12-07): the game's volume command sent at the top; not run on the console

Test 15 on the console: the second boot had the low sound again, the cabinet's taps not kept from one boot to the next. The
taps are gone. The game sends the board 55AA and then the level (high byte) with its complement (low byte); `sound_data_w`
now sends FF00 in its place, every boot, with no screen. The log shows the game's own last command.

## Tests 11 to 15 (2026-12-07): the logo, the disk unpacked into memory, the machine's volume; 12 to 14 ran on the console

- 11: the game's logo in the menu's header, from `ki_logo.bin` beside the .xex (`tools/make_logo.py`, the player's own image).
- 12: the CHD, once in memory, unpacked block by block on the disk's core between requests. On the console: 32,002 blocks in
  4.1 s, then no frame waited on the disk (longest frame in the fights 17 ms; 47 to 107 ms in test 10). The sound level in the
  log showed the board's output at about 3% of full scale in the fights and almost nothing in the attract mode.
- 13: the cabinet's "volume +" (inside the coin door, kept on the machine's disk) tapped after the boot; the volume option up to
  300%, 200% by default, with a soft limit. On the console: the attract music plays.
- 14: the game behind the in-game menu keeps its 4:3.
- 15: the volume taps only the first time each game opens (`ki1_volume.txt`, `ki2_volume.txt`), and a punch closes the game's
  VOLUME ADJUST screen. Not run on the console.

## Test 10 (2026-12-07): the menu of the other ports, buttons chosen one by one, settings saved off the game's thread; never run on the console

The console's log of test 9 (KI1, 18,000 frames): 58-60 fps in the fights, emulation 6-10 ms a frame; frames of 55 to 332 ms at
scene changes, one of them where `ki1.settings` was written (`ide_flush` every 600 frames, on the game's thread). The save is now
split: `ide_flush_take` copies on the game's thread, `ide_flush_write` writes on hardware thread 3.

The options are Dear ImGui's draw lists into Xenos (`src/ki360_menu.cpp`, after `dkr360_menu.cpp`): tabs General, Game, Video,
Audio, Controls, Credits, a description for each row, the pad's buttons drawn in their colours, in five languages. In the game it
opens over the last frame. Controls: a button for each of the six attacks (any of A B X Y LB RB LT RT or none) and the three old
layouts as presets; a file from before keeps its layout (`botoes`). Captured on Xenia (`ki_menukeys.txt`, with `l` `r` for the
shoulders and `.` for a still frame): General in English, Controls in Portuguese with an attack moved to LB. Not established: the pad
in the menu and the remapped attacks on the console, the save thread's effect on the hitches.

## Test 6 (2026-11-01): sharp bilinear by default, the menu inside the game, scanlines in the shaders; never run on the console

On the console in test 5 the scanlines overlay left the bottom of the screen without lines. The cause wasn't found: test 6 has no
overlay, the lines being part of the one draw. The in-game menu stops the machine; another game means opening the .xex again.

## Test 5 (2026-11-01): options, Scale3x, scanlines, quick start; ran on the console, the overlay's scanlines failing at the bottom

The console's log of test 4 (KI1, 3000 frames): behind only in the first 1200 frames, then 60 fps with no audio underruns; hence the
quick start. Captured on Xenia with test keys (`ki_menukeys.txt`): the menu, the options, a game opened from the menu, the filters and
lines. Internal resolution stays 320x240, drawn by the game's own code; output stays 720p, xsdk having no 1080p.

## Test 4 (2026-11-01): test 3 and a picture menu; never run on the console

`ki_menu.bin` beside the `.xex`, from `tools/make_menu.py`, the player's own; the text menu without it. Each choice captured on Xenia
(`ki_menutest.txt`), the right cabinet lit. Not established: the pad in the menu, opening a game from it. The emulation hasn't changed.

## Test 3 (2026-11-01): the console's log from test 2, answered; never run on the console

Test 2 ran on the console, KI2 only in its log: 60 fps in the fights, with 3 to 9 ms a frame to spare. It fell to 51-53 fps while
reading the disk: about 75 frames missed in each window with a load, about 6.2M data port words. The extra emulation time, 1.9 ms a
frame over 600 frames, comes to the 1.2 s lost. Each word went through a helper, and CHD blocks (4 KB) were read and unpacked on the
game's thread. How the time divides between the two wasn't measured.

- The loop reading the data port, recognised at translation, copies most of a sector at once. Slow loads over 4,400 frames: 10.3M to
  213K (KI1), 10.7M to 388K (KI2).
- Blocks are read and unpacked on hardware thread 1, 128 KB ahead of a sequential read. The game's thread only waits on a miss.
- `sdl`/`sdr` alone are translated: 18,600 a frame went through the interpreter in some scenes of KI2, at 3 ms a frame.
- The log gives the longest emulation of a frame, the wait for the disk, and the words copied.

Tested: the interpreter with the DSP and the disk on their cores, from the CHDs, under Xenia gives the PC's hash at all 75 points over
1,500 frames, both games. Under qemu, translated, from raw disks, hashes with and without those threads are equal at all 75 points, both
games. `selftest`: `sdl`, `sdr`, `ldl`, `ldr`, `div`, `divu`, `dmult`, `dmultu`, `ddiv`, `ddivu` against the interpreter, random values, every
alignment, 2,000 comparisons, none different. The verifier: 61.3M comparisons, none different, before the read-ahead grew, which doesn't
touch the translator. It leaves out the copy, which ran only in the chained fights under qemu: 6.5M and 7.6M words, loads and frames right.

Not established: the fps during loads, the disk's thread on the console, the inline `sdl`/`sdr` and the copy on Xenon. KI1 hasn't been
logged on the console since test 1.

## Test 2 (2026-10-31): the console's log from test 1, answered

Test 1 ran on the console: picture right, 33 to 53 fps in most scenes, 60 only in the quietest. The log's `enters` went with the
time: 45,800 a frame at 25 ms of emulation, 2,500 at 5 ms. `tests/` reproduced the console's count exactly (22,862,804 enters at
frame 1,200 in both), so it can be profiled there.

- The indirect jump's range test was upside down: every `jr` within RAM2 left for the dispatcher, and a target outside it read the
  map at the wrong place. Over 4,400 frames, enters went from 68M to 5.4M (KI1), from 64.5M to 6.2M (KI2).
- Translated now: a conditional branch in a conditional branch's delay slot, `ldl`/`ldr` alone and halves with loads between,
  `div`, `divu`, `dmult`, `dmultu`, `ddiv`, `ddivu`, `mfc0` of Cause but for the idle loop's pattern.
- Loads' and stores' helpers keep only the registers C doesn't.
- The DSP runs on hardware thread 4: the same slices in the same order, and whatever looks at the board waits for it to catch up, so
  the machine is unchanged: hashes with and without it are equal, and equal to the PC's under Xenia.
- The picture goes straight into a texture with 32-bit stores, with no fence wait.
- A Catmull-Rom filter and a stretched quad. The internal resolution stays 320x240.

Tested: the interpreter with the DSP on its core under Xenia gives the PC's hash at all 75 points over 1,500 frames, both games. Under
qemu, translated, hashes with and without the DSP's core are equal at all 75 points, both games. The verifier: 6,000 frames of each,
61.3M comparisons, no mismatch; it covered 5.6M branches in delay slots, about 128K `ldl` and of `ldr`, and 28 to 255 `div`, `divu`,
`dmult`, `ddiv`. It didn't reach `dmultu` and `ddivu` (not run in those frames) nor Cause's inline read and the lean helpers on I/O
(it leaves those out); those ran only in the chained fights, 4,400 frames of each, frames seen and right. Picture: sharp, bicubic and
smooth stretched, captured from one frame of KI2's opening on Xenia.

Not established: the speed gained, 32-bit mode with the new instructions, sound on the second core, the filters on the console.

## Test 1 (2026-10-31): first version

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

- `tests/ki_test.c`, built by `tests/build.sh`: `qemu-ppc64 ki_test ki2 RUN_DIR DISK FRAMES SCRIPT [verify] [nochain] [async] [nobulk] [selftest] [slice=N] [dump=N DIR]`.
- Flag files beside the .xex: `ki_interp.txt` (no translator), `ki_game.txt` (1 or 2), `ki_script.txt`, `ki_hash.txt` (frame to stop at,
  hash every 20), `ki_dump.txt` (frames between PPMs, `cache:`), `ki_nosave.txt`, `ki_dsw.txt`, `ki_nochain.txt`, `ki_verify.txt`, `ki_stop.txt`, `ki_dspsync.txt` (DSP on the game's thread), `ki_idesync.txt` (disk too), `ki_nobulk.txt` (no copy of the data port), `ki_menutest.txt` (1 or 2: capture the menu), `ki_menukeys.txt`, `ki_bootskip.txt`, `ki_lines.txt`, `ki_pauseat.txt`, `ki_training.txt`, `ki_filter.txt`
  (0 to 2), `ki_wide.txt`.

## Not done

Interpreted still: COP1, `lwl`/`lwr` alone. A menu for options, kept across runs.
