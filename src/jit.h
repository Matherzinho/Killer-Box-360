// ki360: translates the game's MIPS code to PowerPC on the console, as it runs. The .xex holds no game code: what runs
// is made from the player's own ROM and disk, in xsdk's executable pool.
#pragma once
#include <stdbool.h>
#include <stdint.h>

extern bool jit_enabled;
// Every block is run twice, translated then interpreted, and the two compared; for tests (Xenia), far slower.
extern bool jit_verify;
// Blocks jump straight to each other once both exist. Xenia doesn't see code rewritten in place: off there.
extern bool jit_chain;
// The game's loop reading a sector from the disk's data port goes as one copy.
extern bool jit_bulk;

typedef struct {
	uint64_t blocks, flushes, code_bytes, slow_loads, slow_stores, ops, enters, disk_words;
	uint64_t verified, skipped, mismatches;
	uint64_t compile_ticks;                  // timebase ticks spent translating
	uint64_t op_count[64];
} jit_stats_t;
extern jit_stats_t jit_stats;

void jit_init(void);
// Code for a guest address, translating it first if need be; NULL leaves that instruction to the interpreter.
void *jit_lookup(uint32_t pc);
// Runs translated code until the deadline, an exception or anything else needing the dispatcher.
void jit_enter(void *code);
void jit_verify_run(void *code);
// A store reached the slow path, into RAM holding translated code.
bool jit_is_code(uint32_t pa);
void jit_code_written(void);
// Stores seen by the verifier.
extern bool jit_logging;
void jit_log_store(uint32_t pa, const uint8_t *host, unsigned size);
void jit_reset(void);
void jit_tlb_changed(void);
