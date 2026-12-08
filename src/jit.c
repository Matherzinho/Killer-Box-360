// ki360: MIPS III (little-endian R4600) to PowerPC (Xenon), block by block, in xsdk's executable pool.
//
// Why not UltraCombo's translator: that one writes C and needs a compiler, on the player's PC, and the code it makes
// holds the game's. This one runs on the console, from the player's ROM and disk, so the .xex holds nothing of the game.
//
// Host registers: guest registers used most stay in host registers (a store then a load of the same memory stalls Xenon
// for tens of cycles, a load-hit-store); RAM keeps the guest's byte order and loads and stores go through lwbrx and stwbrx.
//   r0, r3, r4, r11, r12  scratch
//   r5-r10, r14-r26       guest registers (pinned[])
//   r27 write page table  r28 cpu.cycles  r29 deadline  r30 read page table  r31 &cpu
// cr2 holds a branch's condition across its delay slot: non-volatile, so helpers leave it alone.
#include "jit.h"
#include "cpu.h"
#include "ide.h"
#include "mem.h"
#include "rec.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xsdk/jit.h>
#include <xsdk/log.h>

#ifndef KI_TEST
__asm__(".section .jit,\"awx\",@nobits\n.balign 0x10000\n.skip 0x800000\n.previous\n");
#endif

bool jit_enabled, jit_verify, jit_chain, jit_bulk = true;
jit_stats_t jit_stats;

enum { R0 = 0, RSP = 1, S3 = 3, S4 = 4, S11 = 11, S12 = 12, RWR = 27, RCYC = 28, RDL = 29, RRD = 30, RCPU = 31 };
#ifdef KI_TEST
// tests/: the same code on a big-endian Linux under qemu-ppc64, whose calling convention has a bigger frame.
enum { MAX_OPS = 64, MAX_STUBS = 256, FRAME = 288, SAVE_CR = 112, SAVE_LR = 116, SAVE_JR = 120, SAVE_GPR = 128, FRAME_LR = FRAME + 16 };
#else
enum { MAX_OPS = 64, MAX_STUBS = 256, FRAME = 208, SAVE_CR = 8, SAVE_LR = 12, SAVE_JR = 16, SAVE_GPR = 24, FRAME_LR = FRAME + 4 };
#endif
#define PAGES (1u << 20)
#define MAP_BASE 0x88000000u
#define MAP_BYTES RAM2_SIZE

// Most used first, from a count over both games' fights.
static const uint8_t pinned_guest[19] = { 2, 1, 3, 12, 24, 18, 13, 11, 26, 5, 10, 9, 25, 4, 27, 8, 7, 6, 17 };
static const uint8_t pinned_host[19] = { 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 5, 6, 7, 8, 9, 10 };
static int8_t pin[32];

static struct {
	uint32_t *pool, *pool_end, *p, *code_start;
	uint32_t *rd_table, *wr_table, *map;
	uint8_t *code_words;                 // a bit per word of RAM: translated
	uint8_t *code_pages;                 // a byte per page of RAM
	uint8_t *vcount;
	void (*enter)(void *);
	uint32_t *exit_pc, *exit_nopc, *exit_save, *exit_delay, *ind, *link, *t_load, *t_store, *t_op, *t_bulk;
	bool flush_pending;
	struct { uint32_t va; uint32_t code; } *other;
	struct { uint32_t *branch; int kind; int a, b; uint32_t pc, info; uint32_t *back; } stubs[MAX_STUBS];
	int nstubs;
	uint32_t block_pc;
	uint32_t *block_code;
	bool saw_io;
} g;
#define OTHER_SLOTS 65536u

uint32_t jit_site, jit_site_target;
static const uint32_t pool_guard = 0x20000 / 4;

// ---- instruction encoding ----
#define E(x) (*g.p++ = (uint32_t)(x))
static inline void D(int op, int rt, int ra, int imm) { E(op << 26 | rt << 21 | ra << 16 | (imm & 0xffff)); }
static inline void DS(int op, int rt, int ra, int off, int xo) { E(op << 26 | rt << 21 | ra << 16 | (off & 0xfffc) | xo); }
static inline void X(int rt, int ra, int rb, int xo) { E(31u << 26 | rt << 21 | ra << 16 | rb << 11 | xo << 1); }
static inline void addi(int rt, int ra, int i) { D(14, rt, ra, i); }
static inline void li(int rt, int i) { D(14, rt, 0, i); }
static inline void lis(int rt, int i) { D(15, rt, 0, i); }
static inline void ori(int ra, int rs, int i) { D(24, rs, ra, i); }
static inline void oris(int ra, int rs, int i) { D(25, rs, ra, i); }
static inline void xori(int ra, int rs, int i) { D(26, rs, ra, i); }
static inline void andi_(int ra, int rs, int i) { D(28, rs, ra, i); }
static inline void lwz(int rt, int ra, int o) { D(32, rt, ra, o); }
static inline void lbz(int rt, int ra, int o) { D(34, rt, ra, o); }
static inline void stw(int rs, int ra, int o) { D(36, rs, ra, o); }
static inline void ld(int rt, int ra, int o) { DS(58, rt, ra, o, 0); }
static inline void std_(int rs, int ra, int o) { DS(62, rs, ra, o, 0); }
static inline void add(int rt, int ra, int rb) { X(rt, ra, rb, 266); }
static inline void subf(int rt, int ra, int rb) { X(rt, ra, rb, 40); }
static inline void neg(int rt, int ra) { X(rt, ra, 0, 104); }
static inline void subfc(int rt, int ra, int rb) { X(rt, ra, rb, 8); }
static inline void subfe(int rt, int ra, int rb) { X(rt, ra, rb, 136); }
static inline void mulld(int rt, int ra, int rb) { X(rt, ra, rb, 233); }
static inline void and_(int ra, int rs, int rb) { X(rs, ra, rb, 28); }
static inline void or_(int ra, int rs, int rb) { X(rs, ra, rb, 444); }
static inline void xor_(int ra, int rs, int rb) { X(rs, ra, rb, 316); }
static inline void nor(int ra, int rs, int rb) { X(rs, ra, rb, 124); }
static inline void slw(int ra, int rs, int rb) { X(rs, ra, rb, 24); }
static inline void srw(int ra, int rs, int rb) { X(rs, ra, rb, 536); }
static inline void sraw(int ra, int rs, int rb) { X(rs, ra, rb, 792); }
static inline void srawi(int ra, int rs, int sh) { X(rs, ra, sh, 824); }
static inline void extsw(int ra, int rs) { X(rs, ra, 0, 986); }
static inline void extsh(int ra, int rs) { X(rs, ra, 0, 922); }
static inline void extsb(int ra, int rs) { X(rs, ra, 0, 954); }
static inline void mr(int ra, int rs) { if (ra != rs) or_(ra, rs, rs); }
static inline void lwzx(int rt, int ra, int rb) { X(rt, ra, rb, 23); }
static inline void lbzx(int rt, int ra, int rb) { X(rt, ra, rb, 87); }
static inline void lwbrx(int rt, int ra, int rb) { X(rt, ra, rb, 534); }
static inline void lhbrx(int rt, int ra, int rb) { X(rt, ra, rb, 790); }
static inline void stbx(int rs, int ra, int rb) { X(rs, ra, rb, 215); }
static inline void stwbrx(int rs, int ra, int rb) { X(rs, ra, rb, 662); }
static inline void sthbrx(int rs, int ra, int rb) { X(rs, ra, rb, 918); }
static inline void rlwinm(int ra, int rs, int sh, int mb, int me) { E(21u << 26 | rs << 21 | ra << 16 | sh << 11 | mb << 6 | me << 1); }
static inline void rlwimi(int ra, int rs, int sh, int mb, int me) { E(20u << 26 | rs << 21 | ra << 16 | sh << 11 | mb << 6 | me << 1); }
static inline void rldicl(int ra, int rs, int sh, int mb) { E(30u << 26 | rs << 21 | ra << 16 | (sh & 31) << 11 | (mb & 31) << 6 | (mb & 32) | (sh & 32) >> 4); }
static inline void rldicr(int ra, int rs, int sh, int me) { E(30u << 26 | rs << 21 | ra << 16 | (sh & 31) << 11 | (me & 31) << 6 | (me & 32) | 1 << 2 | (sh & 32) >> 4); }
static inline void sldi(int ra, int rs, int n) { rldicr(ra, rs, n, 63 - n); }
static inline void srdi(int ra, int rs, int n) { rldicl(ra, rs, (64 - n) & 63, n); }
static inline void clrldi32(int ra, int rs) { rldicl(ra, rs, 0, 32); }
static inline void sradi(int ra, int rs, int n) { E(31u << 26 | rs << 21 | ra << 16 | (n & 31) << 11 | 413 << 2 | (n & 32) >> 4); }
// compare doublewords (signed, unsigned), words
static inline void cmpd(int cr, int ra, int rb) { E(31u << 26 | cr << 23 | 1 << 21 | ra << 16 | rb << 11); }
static inline void cmpld(int cr, int ra, int rb) { E(31u << 26 | cr << 23 | 1 << 21 | ra << 16 | rb << 11 | 32 << 1); }
static inline void cmpw(int cr, int ra, int rb) { E(31u << 26 | cr << 23 | ra << 16 | rb << 11); }
static inline void cmpdi(int cr, int ra, int i) { E(11u << 26 | cr << 23 | 1 << 21 | ra << 16 | (i & 0xffff)); }
static inline void cmpwi(int cr, int ra, int i) { E(11u << 26 | cr << 23 | ra << 16 | (i & 0xffff)); }
static inline void cmplwi(int cr, int ra, int i) { E(10u << 26 | cr << 23 | ra << 16 | (i & 0xffff)); }
static inline void mfspr(int rt, int spr) { X(rt, spr & 31, spr >> 5, 339); }
static inline void mtspr(int spr, int rs) { X(rs, spr & 31, spr >> 5, 467); }
static inline void mflr(int r) { mfspr(r, 8); }
static inline void mtlr(int r) { mtspr(8, r); }
static inline void mtctr(int r) { mtspr(9, r); }
static inline void mfcr(int r) { X(r, 0, 0, 19); }
static inline void mtcrf(int mask, int r) { E(31u << 26 | r << 21 | mask << 12 | 144 << 1); }
static inline void blr(void) { E(19u << 26 | 20 << 21 | 16 << 1); }
static inline void bctr(void) { E(19u << 26 | 20 << 21 | 528 << 1); }
static inline void bctrl(void) { E(19u << 26 | 20 << 21 | 528 << 1 | 1); }
static inline void b_to(uint32_t *to, int lk) { E(18u << 26 | (((uint32_t)((char *)to - (char *)g.p)) & 0x3fffffc) | lk); }
enum { BO_T = 12, BO_F = 4, CR_LT = 0, CR_GT = 1, CR_EQ = 2 };
// A conditional branch to be pointed later; bd in bytes.
static inline uint32_t *bc_later(int bo, int bi) { uint32_t *at = g.p; E(16u << 26 | bo << 21 | bi << 16); return at; }
static inline void bc_bind(uint32_t *at, uint32_t *to) { *at |= (uint32_t)((char *)to - (char *)at) & 0xfffc; }
static inline void bc_rel(int bo, int bi, int bytes) { E(16u << 26 | bo << 21 | bi << 16 | (bytes & 0xfffc)); }
static inline void load_imm32(int r, uint32_t v)
{
	lis(r, (int16_t)(v >> 16));
	if (v & 0xffff) ori(r, r, v & 0xffff);
}

#define OFF_R(n) ((int)offsetof(cpu_t, r) + 8 * (n))
#define OFF_HI ((int)offsetof(cpu_t, hi))
#define OFF_LO ((int)offsetof(cpu_t, lo))

// ---- guest registers ----
static int src(int r, int scratch)
{
	if (r == 0) { li(scratch, 0); return scratch; }
	if (pin[r] >= 0) return pin[r];
	ld(scratch, RCPU, OFF_R(r));
	return scratch;
}
static int dst(int r) { return r && pin[r] >= 0 ? pin[r] : S3; }
static void wb(int r, int d)
{
	if (r && pin[r] < 0) std_(d, RCPU, OFF_R(r));
	else if (r && pin[r] != d) mr(pin[r], d);
}

static uint32_t guest_word(uint32_t pc)
{
	uint8_t *p = mem_ptr(pc & 0x1fffffffu);
	return p ? le32(*(uint32_t *)p) : 0;
}

static inline void save_all(void)
{
	for (int i = 0; i < 19; i++) std_(pinned_host[i], RCPU, OFF_R(pinned_guest[i]));
	std_(RCYC, RCPU, (int)offsetof(cpu_t, cycles));
}
static inline void load_all(void)
{
	for (int i = 0; i < 19; i++) ld(pinned_host[i], RCPU, OFF_R(pinned_guest[i]));
	ld(RCYC, RCPU, (int)offsetof(cpu_t, cycles));
	load_imm32(R0 + S12, (uint32_t)(uintptr_t)&rec_deadline);
	ld(RDL, S12, 0);
}
// A load's or store's helper reads no guest register: only the ones C doesn't keep go to memory, and come back after.
static inline void save_volatile(void)
{
	for (int i = 0; i < 19; i++) if (pinned_host[i] < 14) std_(pinned_host[i], RCPU, OFF_R(pinned_guest[i]));
	std_(RCYC, RCPU, (int)offsetof(cpu_t, cycles));
}
static inline void load_volatile(void)
{
	for (int i = 0; i < 19; i++) if (pinned_host[i] < 14) ld(pinned_host[i], RCPU, OFF_R(pinned_guest[i]));
	load_imm32(S12, (uint32_t)(uintptr_t)&rec_deadline);
	ld(RDL, S12, 0);
}
static inline void call(void *fn)
{
#ifdef KI_TEST
	__asm__("" : "+r"(fn));                   // a function pointer there is a descriptor, and the compiler mustn't look
	fn = (void *)(uintptr_t)*(uint64_t *)fn;
#endif
	load_imm32(S12, (uint32_t)(uintptr_t)fn);
	mtctr(S12);
	bctrl();
}

#ifdef KI_TEST
// Where the helpers are called from, for tests/.
static struct { uint32_t pc; uint64_t n; char kind; } hot[4096];
static void hot_note(uint32_t pc, char kind)
{
	uint32_t i = (pc >> 2) * 2654435761u >> 20;
	for (int k = 0; k < 64; k++, i = (i + 1) & 4095) {
		if (hot[i].pc == pc && hot[i].kind == kind) { hot[i].n++; return; }
		if (!hot[i].pc) { hot[i].pc = pc; hot[i].kind = kind; hot[i].n = 1; return; }
	}
}
void jit_hot_report(void)
{
	for (int t = 0; t < 70; t++) {
		int best = -1;
		for (int i = 0; i < 4096; i++) if (hot[i].n && (best < 0 || hot[i].n > hot[best].n)) best = i;
		if (best < 0) return;
		char dis[96];
		uint32_t op = guest_word(hot[best].pc);
		printf("hot %c %08x x%llu  %s\n", hot[best].kind, (unsigned)hot[best].pc, (unsigned long long)hot[best].n, cpu_disasm(hot[best].pc, op, dis));
		if (t < 6 || (hot[best].kind == 'I' && op >> 26 != 0x11 && op >> 26 != 0x31 && op >> 26 != 0x39))
			for (int k = -4; k <= 6; k++) {
				const uint32_t a = hot[best].pc + (uint32_t)(4 * k);
				printf("     %08x %s\n", (unsigned)a, cpu_disasm(a, guest_word(a), dis));
			}
		hot[best].n = 0;
	}
}
#define HOT(pc, kind) hot_note(pc, kind)
#else
#define HOT(pc, kind)
#endif

// ---- helpers the code calls, its guest state saved ----
void jit_tlb_changed(void);
static bool mapped_is_code(uint32_t pa)
{
	uint32_t i;
	if (pa < RAM0_SIZE) i = pa;
	else if (pa - 0x08000000u < RAM2_SIZE) i = RAM0_SIZE + (pa - 0x08000000u);
	else return true;                        // ROM or anything else: not by the table
	return g.code_pages[i >> 12] != 0;
}

static inline void after_helper(void)
{
	if (irq_dirty || cpu_idle || g.flush_pending) rec_deadline = 0;
}

static bool is_io(uint32_t va)
{
	if ((va & 0xc0000000u) != 0x80000000u) return true;
	return mem_ptr(va & 0x1fffffffu) == NULL;
}

enum { MAPPED_MAX = 1024 };
static uint32_t mapped[MAPPED_MAX];
static uint32_t nmapped;

static void note_mapped(uint32_t va)
{
	const tlbc_t *e = &tlbc[(va >> 12) & (TLBC_SIZE - 1)];
	if (e->tag != (va >> 12) + 1 || !e->rd || e->pa - 0x1fc00000u < ROM_SIZE) return;
	const uint32_t page = va >> 12;
	if (g.rd_table[page]) {                  // read in before; this may be its first store
		if (!jit_verify && e->wr && !g.wr_table[page] && !mapped_is_code(e->pa)) g.wr_table[page] = (uint32_t)(uintptr_t)e->wr;
		return;
	}
	if (nmapped == MAPPED_MAX) jit_tlb_changed();
	mapped[nmapped++] = page;
	g.rd_table[page] = (uint32_t)(uintptr_t)e->rd;
	if (!jit_verify && e->wr && !mapped_is_code(e->pa)) g.wr_table[page] = (uint32_t)(uintptr_t)e->wr;
}

// The TLB or the ASID changed.
void jit_tlb_changed(void)
{
	if (!g.rd_table) return;
	for (uint32_t i = 0; i < nmapped; i++) g.rd_table[mapped[i]] = g.wr_table[mapped[i]] = 0;
	nmapped = 0;
}

uint64_t h_load(uint32_t va, uint32_t pc, uint32_t info)
{
	jit_stats.slow_loads++;
	HOT(pc, 'L');
	uint32_t size = info & 0xff;
	bool dl = info >> 8;
	if (jit_verify && is_io(va)) g.saw_io = true;
	uint64_t v;
	if (size == 5 || size == 9) {       // unaligned word or doubleword, the pair lwl/lwr or ldl/ldr
		v = 0;
		for (uint32_t i = 0; i < size - 1; i++) {
			uint64_t b = rec_load(va + i, 1, pc, dl);
			if (cpu_exc) break;
			v |= b << (8 * i);
		}
	} else v = rec_load(va, (int)size, pc, dl);
	if (!cpu_exc && (va & 0xc0000000u) != 0x80000000u) note_mapped(va);
	after_helper();
	return v;
}

void h_store(uint32_t va, uint64_t v, uint32_t pc, uint32_t info)
{
	jit_stats.slow_stores++;
	HOT(pc, 'S');
	uint32_t size = info & 0xff;
	bool dl = info >> 8;
	if (jit_verify && is_io(va)) g.saw_io = true;
	if (size == 5 || size == 9) {
		for (uint32_t i = 0; i < size - 1; i++) {
			rec_store(va + i, (v >> (8 * i)) & 0xff, 1, pc, dl);
			if (cpu_exc) break;
		}
	} else rec_store(va, v, (int)size, pc, dl);
	if (!cpu_exc && (va & 0xc0000000u) != 0x80000000u) note_mapped(va);
	after_helper();
}

int h_op(uint32_t op, uint32_t pc, uint32_t dl)
{
	jit_stats.ops++;
	HOT(pc, 'I');
	jit_stats.op_count[op >> 26]++;
	// COP0's clocks read at a block's end against the interpreter's instruction by instruction: a difference of no meaning.
	if (jit_verify && (op >> 26) == 0x10) g.saw_io = true;
	bool stop = rec_op(op, pc, dl != 0);
	after_helper();
	// Stopped early, its cycles already counted: the interpreter, going by cycles, would run on.
	if (jit_verify && stop) g.saw_io = true;
	return stop;
}

// The disk's data port, from a loop's address and its end, in guest addresses: words copied, all but the loop's last word in
// this sector, which goes the usual way and does what ending a sector does. 0 when it can't be done here.
uint32_t h_ide_bulk(uint32_t va, uint32_t end)
{
	if ((va & 0xc0000000u) != 0x80000000u || (va & 1) || end <= va) return 0;
	const uint32_t pa = va & 0x1fffffffu, bytes = end - va;
	const bool in_ram = (pa < RAM0_SIZE && bytes <= RAM0_SIZE - pa) || (pa - 0x08000000u < RAM2_SIZE && bytes <= RAM2_SIZE - (pa - 0x08000000u));
	if (!in_ram) return 0;
	const int words = (int)(bytes > 512 ? 512 : bytes) / 2;
	// Over translated code it must go through the stores' way.
	const uint32_t first = pa < RAM0_SIZE ? pa : RAM0_SIZE + (pa - 0x08000000u);
	if (g.code_pages[first >> 12] || g.code_pages[(first + (uint32_t)words * 2) >> 12]) return 0;
	const int n = ide_read_bulk(mem_ptr(pa), words);
	jit_stats.disk_words += (uint64_t)n;
	return (uint32_t)n;
}

// ---- the fixed code ----
static void emit_fixed(void)
{
	// void enter(void *code)
#ifdef KI_TEST
	{
		static uint64_t descriptor[3];
		uint64_t toc;
		__asm__("mr %0,2" : "=r"(toc));
		descriptor[0] = (uint64_t)(uintptr_t)g.p;
		descriptor[1] = toc;
		g.enter = (void (*)(void *))descriptor;
	}
#else
	g.enter = (void (*)(void *))g.p;
#endif
#ifdef KI_TEST
	E(62u << 26 | RSP << 21 | RSP << 16 | ((-FRAME) & 0xfffc) | 1);   // stdu r1,-FRAME(r1)
#else
	E(37u << 26 | RSP << 21 | RSP << 16 | ((-FRAME) & 0xffff));   // stwu r1,-FRAME(r1)
#endif
	mflr(R0);
	stw(R0, RSP, FRAME_LR);
	mfcr(R0);
	stw(R0, RSP, SAVE_CR);
	for (int r = 14; r <= 31; r++) std_(r, RSP, SAVE_GPR + 8 * (r - 14));
	load_imm32(RCPU, (uint32_t)(uintptr_t)&cpu);
	load_imm32(RRD, (uint32_t)(uintptr_t)g.rd_table);
	load_imm32(RWR, (uint32_t)(uintptr_t)g.wr_table);
	load_all();
	mtctr(S3);
	bctr();

	// exit with the guest's next address in r3
	g.exit_pc = g.p;
	stw(S3, RCPU, (int)offsetof(cpu_t, pc));
	addi(S3, S3, 4);
	stw(S3, RCPU, (int)offsetof(cpu_t, npc));
	save_all();
	g.exit_nopc = g.p;
	lwz(R0, RSP, SAVE_CR);
	mtcrf(0x38, R0);
	lwz(R0, RSP, FRAME_LR);
	mtlr(R0);
	for (int r = 14; r <= 31; r++) ld(r, RSP, SAVE_GPR + 8 * (r - 14));
	addi(RSP, RSP, FRAME);
	blr();

	// a lean thunk's exception: the registers C kept, then out
	g.exit_save = g.p;
	for (int i = 0; i < 19; i++) if (pinned_host[i] >= 14) std_(pinned_host[i], RCPU, OFF_R(pinned_guest[i]));
	b_to(g.exit_nopc, 0);

	// a branch taken in a taken branch's delay slot, as the interpreter has it: r3 the next instruction, r4 the one after
	g.exit_delay = g.p;
	stw(S3, RCPU, (int)offsetof(cpu_t, pc));
	stw(S4, RCPU, (int)offsetof(cpu_t, npc));
	li(S3, 1);
	D(38, S3, RCPU, (int)offsetof(cpu_t, next_delay));
	save_all();
	b_to(g.exit_nopc, 0);

	// an indirect jump's target in r3
	g.ind = g.p;
	rlwinm(S4, S3, 0, 0, 8);
	lis(S12, (int16_t)(MAP_BASE >> 16));
	cmpw(0, S4, S12);
	b_to(g.p + 2, 0);                        // placeholder removed below
	g.p--;
	bc_rel(BO_T, CR_EQ, 8);
	b_to(g.p + 1, 0);
	g.p[-1] = 18u << 26 | (((uint32_t)((char *)g.exit_pc - (char *)(g.p - 1))) & 0x3fffffc);
	rlwinm(S4, S3, 0, 9, 29);
	load_imm32(S12, (uint32_t)(uintptr_t)g.map);
	lwzx(S12, S12, S4);
	cmpwi(0, S12, 0);
	bc_rel(BO_F, CR_EQ, 8);
	b_to(g.exit_pc, 0);
	mtctr(S12);
	bctr();

	// a static jump to code not there yet, target in r3: on the console the jump is pointed at it once it is
	g.link = g.p;
	if (jit_chain) {
		mflr(S4);
		addi(S4, S4, -4);
		load_imm32(S12, (uint32_t)(uintptr_t)&jit_site);
		stw(S4, S12, 0);
		load_imm32(S12, (uint32_t)(uintptr_t)&jit_site_target);
		stw(S3, S12, 0);
		b_to(g.exit_pc, 0);
	} else b_to(g.ind, 0);

	// the helpers' thunks: called with bl from the stubs
#define THUNK_HEAD() do { mflr(R0); stw(R0, RSP, SAVE_LR); save_volatile(); } while (0)
#define THUNK_TAIL() do {                                         \
		load_imm32(S12, (uint32_t)(uintptr_t)&cpu_exc);                      \
		lbz(S12, S12, 0);                                         \
		cmpwi(0, S12, 0);                                         \
		bc_rel(BO_T, CR_EQ, 8);                                   \
		b_to(g.exit_save, 0);                                     \
		load_volatile();                                          \
		lwz(R0, RSP, SAVE_LR);                                    \
		mtlr(R0);                                                 \
		blr();                                                    \
	} while (0)

	// r11 address, r3 guest pc, r4 size and delay
	g.t_load = g.p;
	THUNK_HEAD();
	clrldi32(5, S4);
	clrldi32(4, S3);
	clrldi32(3, S11);
	call((void *)h_load);
	THUNK_TAIL();

	// r11 address, r12 value, r3 guest pc, r4 size and delay
	g.t_store = g.p;
	THUNK_HEAD();
	clrldi32(6, S4);
	clrldi32(5, S3);
	mr(4, S12);
	clrldi32(3, S11);
	call((void *)h_store);
	THUNK_TAIL();

	// r3 the address, r4 the end: words copied in r3
	g.t_bulk = g.p;
	mflr(R0);
	stw(R0, RSP, SAVE_LR);
	save_volatile();
	clrldi32(4, S4);
	clrldi32(3, S3);
	call((void *)h_ide_bulk);
	load_volatile();
	lwz(R0, RSP, SAVE_LR);
	mtlr(R0);
	blr();

	// r3 op, r4 guest pc, r11 delay
	g.t_op = g.p;
	mflr(R0);
	stw(R0, RSP, SAVE_LR);
	save_all();
	clrldi32(5, S11);
	clrldi32(4, S4);
	clrldi32(3, S3);
	call((void *)h_op);
	cmpwi(0, S3, 0);
	bc_rel(BO_T, CR_EQ, 8);
	b_to(g.exit_nopc, 0);
	load_all();
	lwz(R0, RSP, SAVE_LR);
	mtlr(R0);
	blr();

	xsdk_code_flush(g.pool, (size_t)((char *)g.p - (char *)g.pool));
	g.code_start = g.p;
}

// ---- stubs (out of the way, after the block) ----
enum { ST_LOAD, ST_STORE, ST_EXIT, ST_DELAY, ST_OP };
enum { L_S8, L_U8, L_S16, L_U16, L_S32, L_U32, L_U64 };

static void add_stub(uint32_t *branch, int kind, int a, int b, uint32_t pc, uint32_t info, uint32_t *back)
{
	if (g.nstubs >= MAX_STUBS) { xsdk_log_write("jit: too many stubs at %08x", (unsigned)g.block_pc); abort(); }
	g.stubs[g.nstubs++] = (typeof(g.stubs[0])){ branch, kind, a, b, pc, info, back };
}

static void emit_stubs(void)
{
	for (int i = 0; i < g.nstubs; i++) {
		typeof(g.stubs[0]) *s = &g.stubs[i];
		bc_bind(s->branch, g.p);
		switch (s->kind) {
		case ST_EXIT:
			load_imm32(S3, s->pc);
			b_to(g.exit_pc, 0);
			break;
		case ST_OP:                              // what the fast way doesn't cover: the interpreter's, for this one
			load_imm32(S3, s->info);
			load_imm32(S4, s->pc);
			li(S11, s->a);
			b_to(g.t_op, 1);
			b_to(s->back, 0);
			break;
		case ST_DELAY:
			load_imm32(S3, s->pc);
			load_imm32(S4, s->info);
			b_to(g.exit_delay, 0);
			break;
		case ST_LOAD:
			load_imm32(S3, s->pc);
			li(S4, (int)s->info);
			b_to(g.t_load, 1);
			switch (s->b) {                  // what comes back in r3, into the destination
			case L_S8: extsb(s->a, S3); break;
			case L_U8: rldicl(s->a, S3, 0, 56); break;
			case L_S16: extsh(s->a, S3); break;
			case L_U16: rldicl(s->a, S3, 0, 48); break;
			case L_S32: extsw(s->a, S3); break;
			case L_U32: clrldi32(s->a, S3); break;
			default: mr(s->a, S3); break;
			}
			b_to(s->back, 0);
			break;
		case ST_STORE:
			mr(S12, s->a);
			load_imm32(S3, s->pc);
			li(S4, (int)s->info);
			b_to(g.t_store, 1);
			b_to(s->back, 0);
			break;
		}
	}
	g.nstubs = 0;
}

// ---- memory ----
static void ea_of(int rs, int imm)
{
	if (rs == 0) { li(S11, imm); return; }
	if (pin[rs] >= 0) { addi(S11, pin[rs], imm); return; }
	ld(S11, RCPU, OFF_R(rs));
	addi(S11, S11, imm);
}

// r11 holds the address: r12 gets its host address, or the slow path is taken.
static uint32_t *page_lookup(int table)
{
	rlwinm(S12, S11, 22, 10, 29);
	lwzx(S12, table, S12);
	cmplwi(0, S12, 0);
	uint32_t *slow = bc_later(BO_T, CR_EQ);
	rlwimi(S12, S11, 0, 20, 31);
	return slow;
}

static void gen_load(int kind, int size, int rt, int rs, int imm, uint32_t pc, bool dl)
{
	ea_of(rs, imm);
	uint32_t *slow = page_lookup(RRD);
	int d = dst(rt);
	switch (size) {
	case 1:
		lbzx(d, 0, S12);
		if (kind == L_S8) extsb(d, d);
		break;
	case 2:
		lhbrx(d, 0, S12);
		if (kind == L_S16) extsh(d, d);
		break;
	case 4:
	case 5:
		lwbrx(d, 0, S12);
		if (kind == L_S32) extsw(d, d);
		break;
	default:                                 // 8 and 9: two words, any alignment
		li(R0, 4);
		lwbrx(S4, S12, R0);
		lwbrx(S3, 0, S12);
		sldi(S4, S4, 32);
		or_(d, S3, S4);
		break;
	}
	add_stub(slow, ST_LOAD, d, kind, pc, (uint32_t)size | (dl ? 0x100 : 0), g.p);
	if (rt && pin[rt] < 0) std_(d, RCPU, OFF_R(rt));
}

static void gen_store(int size, int rt, int rs, int imm, uint32_t pc, bool dl)
{
	ea_of(rs, imm);
	int v = src(rt, S4);
	uint32_t *slow = page_lookup(RWR);
	switch (size) {
	case 1: stbx(v, 0, S12); break;
	case 2: sthbrx(v, 0, S12); break;
	case 4:
	case 5: stwbrx(v, 0, S12); break;
	default:
		stwbrx(v, 0, S12);
		srdi(S3, v, 32);
		li(R0, 4);
		stwbrx(S3, S12, R0);
		break;
	}
	add_stub(slow, ST_STORE, v, 0, pc, (uint32_t)size | (dl ? 0x100 : 0), g.p);
}

// ldl and ldr without their other half: the aligned doubleword, shifted and merged, as the interpreter does.
static void gen_ldlr(uint32_t op, int rt, int rs, int imm, uint32_t pc, bool dl)
{
	ea_of(rs, imm);
	uint32_t *slow = page_lookup(RRD);
	rlwinm(S12, S12, 0, 0, 28);
	li(R0, 4);
	lwbrx(S4, S12, R0);
	lwbrx(S12, 0, S12);
	sldi(S4, S4, 32);
	or_(S4, S4, S12);
	int old = src(rt, S3);
	rlwinm(S11, S11, 3, 26, 28);             // eight times the address's low 3 bits
	li(S12, -1);
	if (op >> 26 == 0x1a) {                  // LDL
		li(R0, 56);
		subf(S11, S11, R0);
		X(S4, S4, S11, 27);                  // sld
		X(S12, S12, S11, 27);
	} else {                                 // LDR
		X(S4, S4, S11, 539);                 // srd
		X(S12, S12, S11, 539);
	}
	X(old, S12, S12, 60);                    // andc: what stays of the register
	int d = dst(rt);
	or_(d, S12, S4);
	if (rt && pin[rt] < 0) std_(d, RCPU, OFF_R(rt));
	add_stub(slow, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
}

// sdl and sdr without their other half: the aligned doubleword, changed in part, as the interpreter does.
static void gen_sdlr(uint32_t op, int rt, int rs, int imm, uint32_t pc, bool dl)
{
	ea_of(rs, imm);
	uint32_t *slow = page_lookup(RWR);
	rlwinm(S12, S12, 0, 0, 28);
	addi(R0, S12, 4);
	lwbrx(S4, 0, R0);
	lwbrx(R0, 0, S12);
	sldi(S4, S4, 32);
	or_(S4, S4, R0);
	rlwinm(S11, S11, 3, 26, 28);             // eight times the address's low 3 bits
	const int v = src(rt, S3);
	li(R0, -1);
	if (op >> 26 == 0x2c) {                  // SDL
		li(R0, 56);
		subf(S11, S11, R0);
		li(R0, -1);
		X(v, S3, S11, 539);                  // srd: the register's bytes
		X(R0, R0, S11, 539);                 // the mask of what it changes
	} else {                                 // SDR
		X(v, S3, S11, 27);                   // sld
		X(R0, R0, S11, 27);
	}
	X(S4, S4, R0, 60);                       // andc
	or_(S4, S4, S3);
	stwbrx(S4, 0, S12);
	srdi(S4, S4, 32);
	addi(R0, S12, 4);
	stwbrx(S4, 0, R0);
	add_stub(slow, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
}

// ---- everything else the interpreter does, one instruction at a time ----
static void gen_interp(uint32_t op, uint32_t pc, bool dl)
{
	load_imm32(S3, op);
	load_imm32(S4, pc);
	li(S11, dl ? 1 : 0);
	b_to(g.t_op, 1);
}

// ---- COP1: the floating point the second game uses in its fights ----
// The interpreter's own instructions (lfs, fadds, stfs...) on the same registers in memory, so results match it bit for bit.
// Only with COP1 on and FR set, as both games run it, read at each instruction: otherwise the interpreter's.
_Static_assert(SR_CU1 == 1u << 29 && SR_FR == 1u << 26, "the guard below reads these two bits");
static inline void lfs(int f, int ra, int d) { D(48, f, ra, d); }
static inline void lfd(int f, int ra, int d) { D(50, f, ra, d); }
static inline void stfs(int f, int ra, int d) { D(52, f, ra, d); }
static inline void stfd(int f, int ra, int d) { D(54, f, ra, d); }
static inline void fa(int op, int t, int a, int b, int c, int xo) { E((uint32_t)op << 26 | t << 21 | a << 16 | b << 11 | c << 6 | xo << 1); }
static inline void fx(int t, int b, int xo) { E(63u << 26 | t << 21 | b << 11 | xo << 1); }
static inline void fcmpu(int cr, int a, int b) { E(63u << 26 | cr << 23 | a << 16 | b << 11); }
static inline void cntlzw(int ra, int rs) { X(rs, ra, 0, 26); }

// With FR set each register is 64 bits; a single is its low word, at +4 in the host's byte order.
static int fslot(int n) { return (int)offsetof(cpu_t, fpr) + 8 * n + 4; }
static int dslot(int n) { return (int)offsetof(cpu_t, fpr) + 8 * n; }

static uint32_t *fpu_guard(void)
{
	ld(S3, RCPU, (int)offsetof(cpu_t, cp0) + 8 * CP0_STATUS);
	rlwinm(S3, S3, 6, 28, 31);               // (status >> 26) & 15: CU1 is 8, FR is 1
	andi_(S3, S3, 9);
	cmplwi(0, S3, 9);
	return bc_later(BO_F, CR_EQ);
}

static bool gen_cop1(uint32_t op, uint32_t pc, bool dl)
{
	const unsigned o = op >> 26, fmt = (op >> 21) & 31, ft = (op >> 16) & 31, fs = (op >> 11) & 31, fd = (op >> 6) & 31, fn = op & 63;
	const int imm = (int16_t)op;
	if (o == 0x31 || o == 0x39) {            // LWC1, SWC1: a word between memory and a single
		uint32_t *guard = fpu_guard();
		if (o == 0x31) {
			gen_load(L_U32, 4, 0, (int)((op >> 21) & 31), imm, pc, dl);   // into r3
			stw(S3, RCPU, fslot((int)ft));
		} else {
			ea_of((int)((op >> 21) & 31), imm);
			lwz(S4, RCPU, fslot((int)ft));
			uint32_t *slow = page_lookup(RWR);
			stwbrx(S4, 0, S12);
			add_stub(slow, ST_STORE, S4, 0, pc, 4u | (dl ? 0x100u : 0), g.p);
		}
		add_stub(guard, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
		return true;
	}
	if (o != 0x11) return false;
	const bool sgl = fmt == 0x10, dbl = fmt == 0x11;
	bool ok = fmt == 0x00 || fmt == 0x04 || (fmt == 0x14 && (fn == 0x20 || fn == 0x21));
	if (sgl || dbl) ok = fn <= 0x07 || fn == 0x0d || fn == 0x24 || fn >= 0x30 || (sgl && fn == 0x21) || (dbl && fn == 0x20);
	if (!ok) return false;
	uint32_t *guard = fpu_guard(), *guard_rm = NULL;
	if ((sgl || dbl) && fn == 0x24) {        // CVT.W by FCR31's rounding: here only to nearest, the host's own
		lwz(S3, RCPU, (int)offsetof(cpu_t, fcr31));
		andi_(S3, S3, 3);
		guard_rm = bc_later(BO_F, CR_EQ);
	}
	if (fmt == 0x14) {                       // CVT.S.W, CVT.D.W: through memory, as the compiler does it (fcfid)
		static uint64_t scratch;
		lwz(S3, RCPU, fslot((int)fs));
		extsw(S3, S3);
		load_imm32(S4, (uint32_t)(uintptr_t)&scratch);
		std_(S3, S4, 0);
		lfd(1, S4, 0);
		fx(1, 1, 846);                       // fcfid
		if (fn == 0x20) { fx(1, 1, 12); stfs(1, RCPU, fslot((int)fd)); }
		else stfd(1, RCPU, dslot((int)fd));
	} else if ((sgl || dbl) && (fn == 0x0d || fn == 0x24)) {   // TRUNC.W, CVT.W: the word into the low half, by stfiwx
		if (sgl) lfs(1, RCPU, fslot((int)fs)); else lfd(1, RCPU, dslot((int)fs));
		fx(1, 1, fn == 0x0d ? 15 : 14);      // fctiwz, fctiw
		addi(S4, RCPU, fslot((int)fd));
		X(1, 0, S4, 983);                    // stfiwx
	} else if (fmt == 0x00) {                // MFC1
		const int d = dst((int)ft);
		lwz(d, RCPU, fslot((int)fs));
		extsw(d, d);
		wb((int)ft, d);
	} else if (fmt == 0x04) {                // MTC1
		stw(src((int)ft, S4), RCPU, fslot((int)fs));
	} else if (fn == 0x06) {                 // MOV: the bits as they are
		if (sgl) { lwz(S4, RCPU, fslot((int)fs)); stw(S4, RCPU, fslot((int)fd)); }
		else { ld(S4, RCPU, dslot((int)fs)); std_(S4, RCPU, dslot((int)fd)); }
	} else {
		if (sgl) { lfs(1, RCPU, fslot((int)fs)); lfs(2, RCPU, fslot((int)ft)); }
		else { lfd(1, RCPU, dslot((int)fs)); lfd(2, RCPU, dslot((int)ft)); }
		const int A = sgl ? 59 : 63;
		if (fn >= 0x30) {                    // C.cond: lt 4, eq 2, unordered 1, into FCR31's bit 23
			const int c = (int)(fn & 15), mask = ((c & 4) ? 8 : 0) | ((c & 2) ? 2 : 0) | ((c & 1) ? 1 : 0);
			fcmpu(1, 1, 2);
			mfcr(S3);
			rlwinm(S3, S3, 8, 28, 31);       // cr1: lt 8, gt 4, eq 2, unordered 1
			andi_(S3, S3, mask);
			cntlzw(S3, S3);
			rlwinm(S3, S3, 27, 31, 31);      // 1 when nothing matched
			xori(S3, S3, 1);
			lwz(S4, RCPU, (int)offsetof(cpu_t, fcr31));
			rlwimi(S4, S3, 23, 8, 8);
			stw(S4, RCPU, (int)offsetof(cpu_t, fcr31));
		} else {
			switch (fn) {
			case 0x00: fa(A, 1, 1, 2, 0, 21); break;
			case 0x01: fa(A, 1, 1, 2, 0, 20); break;
			case 0x02: fa(A, 1, 1, 0, 2, 25); break;
			case 0x03: fa(A, 1, 1, 2, 0, 18); break;
			case 0x04: fa(A, 1, 0, 1, 0, 22); break;   // fsqrts, fsqrt: the compiler's own for sqrtf and sqrt
			case 0x05: fx(1, 1, 264); break;
			case 0x07: fx(1, 1, 40); break;
			case 0x20: fx(1, 1, 12); break;  // CVT.S.D: frsp
			default: break;                  // CVT.D.S: the load already widened it
			}
			if (sgl ? fn != 0x21 : fn == 0x20) stfs(1, RCPU, fslot((int)fd));
			else stfd(1, RCPU, dslot((int)fd));
		}
	}
	add_stub(guard, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
	if (guard_rm) add_stub(guard_rm, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
	return true;
}

// (a < b) as a whole 64-bit compare, without branches; a and b may be r3, r4.
static void gen_slt(int d, int a, int b)
{
	subf(R0, b, a);
	xor_(S11, a, b);
	xor_(S12, R0, a);
	and_(S11, S11, S12);
	xor_(R0, R0, S11);
	rldicl(d, R0, 1, 63);
}
// Without the carry: a title runs with MSR[SF] clear, where the carry comes from the low word (xsdk's docs/HARDWARE.md).
static void gen_sltu(int d, int a, int b)
{
	X(b, S11, a, 60);                        // andc r11,b,a
	X(b, S12, a, 412);                       // orc r12,b,a
	subf(R0, b, a);
	and_(S12, S12, R0);
	or_(S11, S11, S12);
	rldicl(d, S11, 1, 63);
}

// The register an instruction writes, 0 for none, -1 if it can't be said.
static int writes(uint32_t op)
{
	unsigned o = op >> 26;
	if (o == 0) {
		unsigned f = op & 63;
		if (f >= 0x18 && f <= 0x1f) return 0;
		if (f == 0x11 || f == 0x13 || f == 0x0f) return 0;
		return (op >> 11) & 31;
	}
	if (o >= 0x28 && o <= 0x2f) return 0;
	if (o == 0x39 || o == 0x3d || o == 0x3f || o == 0x38 || o == 0x3c) return o == 0x38 || o == 0x3c ? (op >> 16) & 31 : 0;
	if (o >= 0x08 && o <= 0x0f) return (op >> 16) & 31;
	if (o >= 0x18 && o <= 0x1b) return (op >> 16) & 31;
	if (o >= 0x20 && o <= 0x27) return (op >> 16) & 31;
	if (o == 0x37) return (op >> 16) & 31;
	return -1;
}

// C-style: one non-branch instruction.
static void gen_op(uint32_t op, uint32_t pc, bool dl)
{
	unsigned o = op >> 26, rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31, sa = (op >> 6) & 31;
	int imm = (int16_t)op;
	unsigned uimm = op & 0xffff;
	int a, b, d;

	if (o == 0) {
		unsigned f = op & 63;
		switch (f) {
		case 0x00: // SLL
			if (!rd) return;
			a = src(rt, S3); d = dst(rd);
			if (sa) rlwinm(d, a, sa, 0, 31 - sa); else mr(d, a);
			extsw(d, d); wb(rd, d); return;
		case 0x02: // SRL
			if (!rd) return;
			a = src(rt, S3); d = dst(rd);
			rlwinm(d, a, (32 - sa) & 31, sa, 31);
			extsw(d, d); wb(rd, d); return;
		case 0x03: // SRA
			if (!rd) return;
			a = src(rt, S3); d = dst(rd);
			srawi(d, a, sa); wb(rd, d); return;
		case 0x04: case 0x06: case 0x07: // SLLV SRLV SRAV
			if (!rd) return;
			a = src(rt, S3); b = src(rs, S4); d = dst(rd);
			rlwinm(R0, b, 0, 27, 31);
			if (f == 0x04) { slw(d, a, R0); extsw(d, d); }
			else if (f == 0x06) { srw(d, a, R0); extsw(d, d); }
			else sraw(d, a, R0);
			wb(rd, d); return;
		case 0x14: case 0x16: case 0x17: // DSLLV DSRLV DSRAV
			if (!rd) return;
			a = src(rt, S3); b = src(rs, S4); d = dst(rd);
			rlwinm(R0, b, 0, 26, 31);
			if (f == 0x14) X(a, d, R0, 27);
			else if (f == 0x16) X(a, d, R0, 539);
			else X(a, d, R0, 794);
			wb(rd, d); return;
		case 0x0f: return; // SYNC
		case 0x10: if (rd) { d = dst(rd); ld(d, RCPU, OFF_HI); wb(rd, d); } return;
		case 0x12: if (rd) { d = dst(rd); ld(d, RCPU, OFF_LO); wb(rd, d); } return;
		case 0x11: a = src(rs, S3); std_(a, RCPU, OFF_HI); return;
		case 0x13: a = src(rs, S3); std_(a, RCPU, OFF_LO); return;
		case 0x18: // MULT
			a = src(rs, S3); b = src(rt, S4);
			extsw(S3, a); extsw(S4, b);
			mulld(R0, S3, S4);
			extsw(S3, R0); std_(S3, RCPU, OFF_LO);
			sradi(S3, R0, 32); std_(S3, RCPU, OFF_HI);
			return;
		case 0x19: // MULTU
			a = src(rs, S3); b = src(rt, S4);
			clrldi32(S3, a); clrldi32(S4, b);
			mulld(R0, S3, S4);
			extsw(S3, R0); std_(S3, RCPU, OFF_LO);
			srdi(S3, R0, 32); extsw(S3, S3); std_(S3, RCPU, OFF_HI);
			return;
		case 0x1a: case 0x1b: { // DIV, DIVU: on 64 bits, where INT32_MIN / -1 can't overflow; by zero, the interpreter's
			a = src(rs, S3); b = src(rt, S4);
			if (f == 0x1a) { extsw(S3, a); extsw(S4, b); }
			else { clrldi32(S3, a); clrldi32(S4, b); }
			cmpdi(0, S4, 0);
			uint32_t *slow = bc_later(BO_T, CR_EQ);
			X(R0, S3, S4, 489);                  // divd
			mulld(S11, R0, S4);
			subf(S11, S11, S3);
			extsw(S3, R0); std_(S3, RCPU, OFF_LO);
			extsw(S11, S11); std_(S11, RCPU, OFF_HI);
			add_stub(slow, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
			return;
		}
		case 0x1c: case 0x1d: // DMULT, DMULTU
			a = src(rs, S3); b = src(rt, S4);
			mulld(R0, a, b);
			X(S11, a, b, f == 0x1c ? 73 : 9);    // mulhd, mulhdu
			std_(R0, RCPU, OFF_LO);
			std_(S11, RCPU, OFF_HI);
			return;
		case 0x1e: case 0x1f: { // DDIV, DDIVU; by zero and by -1, the interpreter's
			a = src(rs, S3); b = src(rt, S4);
			cmpdi(0, b, 0);
			uint32_t *slow = bc_later(BO_T, CR_EQ), *slow2 = NULL;
			if (f == 0x1e) { cmpdi(0, b, -1); slow2 = bc_later(BO_T, CR_EQ); }
			X(R0, a, b, f == 0x1e ? 489 : 457);  // divd, divdu
			mulld(S11, R0, b);
			subf(S11, S11, a);
			std_(R0, RCPU, OFF_LO);
			std_(S11, RCPU, OFF_HI);
			add_stub(slow, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
			if (slow2) add_stub(slow2, ST_OP, dl ? 1 : 0, 0, pc, op, g.p);
			return;
		}
		// ADD and SUB as ADDU and SUBU: a game's code doesn't rely on overflow traps (the verifier would say).
		case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
		case 0x2d: case 0x2f: {
			if (!rd) return;
			if (f == 0x25 && rt == 0) { a = src(rs, S3); d = dst(rd); mr(d, a); wb(rd, d); return; } // move
			if (f == 0x25 && rs == 0) { a = src(rt, S3); d = dst(rd); mr(d, a); wb(rd, d); return; }
			a = src(rs, S3); b = src(rt, S4); d = dst(rd);
			switch (f) {
			case 0x20: case 0x21: add(d, a, b); extsw(d, d); break;
			case 0x22: case 0x23: subf(d, b, a); extsw(d, d); break;
			case 0x24: and_(d, a, b); break;
			case 0x25: or_(d, a, b); break;
			case 0x26: xor_(d, a, b); break;
			case 0x27: nor(d, a, b); break;
			case 0x2d: add(d, a, b); break;
			default: subf(d, b, a); break;
			}
			wb(rd, d); return;
		}
		case 0x2a: if (rd) { a = src(rs, S3); b = src(rt, S4); d = dst(rd); gen_slt(d, a, b); wb(rd, d); } return;
		case 0x2b: if (rd) { a = src(rs, S3); b = src(rt, S4); d = dst(rd); gen_sltu(d, a, b); wb(rd, d); } return;
		case 0x38: if (rd) { a = src(rt, S3); d = dst(rd); sldi(d, a, sa); wb(rd, d); } return;
		case 0x3a: if (rd) { a = src(rt, S3); d = dst(rd); srdi(d, a, sa); wb(rd, d); } return;
		case 0x3b: if (rd) { a = src(rt, S3); d = dst(rd); sradi(d, a, sa); wb(rd, d); } return;
		case 0x3c: if (rd) { a = src(rt, S3); d = dst(rd); sldi(d, a, sa + 32); wb(rd, d); } return;
		case 0x3e: if (rd) { a = src(rt, S3); d = dst(rd); srdi(d, a, sa + 32); wb(rd, d); } return;
		case 0x3f: if (rd) { a = src(rt, S3); d = dst(rd); sradi(d, a, sa + 32); wb(rd, d); } return;
		}
		gen_interp(op, pc, dl);
		return;
	}
	switch (o) {
	case 0x08: case 0x09: // ADDI, ADDIU
		if (!rt) return;
		d = dst(rt);
		if (rs == 0) { li(d, imm); wb(rt, d); return; }
		a = src(rs, S3);
		addi(d, a, imm); extsw(d, d); wb(rt, d); return;
	case 0x0a: // SLTI
		if (!rt) return;
		a = src(rs, S3); li(S4, imm); d = dst(rt); gen_slt(d, a, S4); wb(rt, d); return;
	case 0x0b: // SLTIU
		if (!rt) return;
		a = src(rs, S3); li(S4, imm); d = dst(rt); gen_sltu(d, a, S4); wb(rt, d); return;
	case 0x0c: if (rt) { a = src(rs, S3); d = dst(rt); andi_(d, a, uimm); wb(rt, d); } return;
	case 0x0d: if (rt) { a = src(rs, S3); d = dst(rt); ori(d, a, uimm); wb(rt, d); } return;
	case 0x0e: if (rt) { a = src(rs, S3); d = dst(rt); xori(d, a, uimm); wb(rt, d); } return;
	case 0x0f: if (rt) { d = dst(rt); lis(d, imm); wb(rt, d); } return;
	case 0x19: if (rt) { d = dst(rt); if (rs == 0) li(d, imm); else { a = src(rs, S3); addi(d, a, imm); } wb(rt, d); } return;
	case 0x1a: case 0x1b: gen_ldlr(op, rt, rs, imm, pc, dl); return;
	case 0x20: gen_load(L_S8, 1, rt, rs, imm, pc, dl); return;
	case 0x21: gen_load(L_S16, 2, rt, rs, imm, pc, dl); return;
	case 0x23: gen_load(L_S32, 4, rt, rs, imm, pc, dl); return;
	case 0x24: gen_load(L_U8, 1, rt, rs, imm, pc, dl); return;
	case 0x25: gen_load(L_U16, 2, rt, rs, imm, pc, dl); return;
	case 0x27: gen_load(L_U32, 4, rt, rs, imm, pc, dl); return;
	case 0x37: gen_load(L_U64, 8, rt, rs, imm, pc, dl); return;
	case 0x2c: case 0x2d: gen_sdlr(op, rt, rs, imm, pc, dl); return;
	case 0x28: gen_store(1, rt, rs, imm, pc, dl); return;
	case 0x29: gen_store(2, rt, rs, imm, pc, dl); return;
	case 0x2b: gen_store(4, rt, rs, imm, pc, dl); return;
	case 0x3f: gen_store(8, rt, rs, imm, pc, dl); return;
	case 0x2f: return; // CACHE
	case 0x11: case 0x31: case 0x39:
		if (gen_cop1(op, pc, dl)) return;
		break;
	case 0x10:
		// The verifier compares clocks only by going through the helper, which it knows to skip.
		if (!jit_verify && rs == 0 && rt) {
			const int cp = (int)rd;
			if (cp == CP0_COUNT) {
				d = dst(rt);
				ld(S3, RCPU, (int)offsetof(cpu_t, count_cyc));
				subf(S3, S3, RCYC);
				srdi(S3, S3, 1);
				lwz(S4, RCPU, (int)offsetof(cpu_t, count_base));
				add(S3, S3, S4);
				extsw(d, S3);
				wb(rt, d);
				return;
			}
			if (cp == CP0_STATUS || cp == CP0_EPC || cp == CP0_COMPARE || cp == CP0_BADVADDR || (cp == CP0_CAUSE && guest_word(pc + 4))) {
				d = dst(rt);
				ld(S3, RCPU, (int)offsetof(cpu_t, cp0) + 8 * cp);
				extsw(d, S3);
				wb(rt, d);
				return;
			}
		}
		break;
	}
	gen_interp(op, pc, dl);
}

// An unaligned pair, first the instruction at pc, then the next: true if both were handled here.
static bool gen_pair(uint32_t op, uint32_t next, uint32_t pc)
{
	unsigned o = op >> 26, n = next >> 26;
	unsigned rs = (op >> 21) & 31, rt = (op >> 16) & 31;
	if (((next >> 21) & 31) != rs || ((next >> 16) & 31) != rt) return false;
	int i1 = (int16_t)op, i2 = (int16_t)next;
	int hi_o, lo_o, width;
	if ((o == 0x1a && n == 0x1b) || (o == 0x1b && n == 0x1a)) { hi_o = 0x1a; lo_o = 0x1b; width = 8; }
	else if ((o == 0x22 && n == 0x26) || (o == 0x26 && n == 0x22)) { hi_o = 0x22; lo_o = 0x26; width = 4; }
	else if ((o == 0x2c && n == 0x2d) || (o == 0x2d && n == 0x2c)) { hi_o = 0x2c; lo_o = 0x2d; width = 8; }
	else if ((o == 0x2a && n == 0x2e) || (o == 0x2e && n == 0x2a)) { hi_o = 0x2a; lo_o = 0x2e; width = 4; }
	else return false;
	int hi_i = (int)o == hi_o ? i1 : i2, lo_i = (int)o == lo_o ? i1 : i2;
	if (hi_i != lo_i + width - 1) return false;
	bool store = hi_o == 0x2c || hi_o == 0x2a;
	if (!store && rs == rt) return false;
	if (store) gen_store(width + 1, rt, rs, lo_i, pc, false);
	else gen_load(width == 8 ? L_U64 : L_S32, width + 1, rt, rs, lo_i, pc, false);
	return true;
}

// Can the instruction between a pair's halves run after both? Not if it's memory or control, nor if it touches their registers.
static bool pair_gap_ok(uint32_t op, uint32_t mid)
{
	unsigned o = op >> 26;
	if (!(o == 0x1a || o == 0x1b || o == 0x22 || o == 0x26 || o == 0x2a || o == 0x2c || o == 0x2d || o == 0x2e)) return false;
	unsigned mo = mid >> 26, rs = (op >> 21) & 31, rt = (op >> 16) & 31;
	if (mo == 0) {
		unsigned f = mid & 63;
		if (f >= 0x08 && f <= 0x0f) return false;   // jumps, traps, sync
		if (f >= 0x10 && f <= 0x1f) return false;   // hi, lo
		if (f >= 0x30 && f <= 0x37) return false;   // traps
	} else if (!(mo >= 0x08 && mo <= 0x0f)) return false;
	unsigned a = (mid >> 21) & 31, b = (mid >> 16) & 31, c = mo == 0 ? (mid >> 11) & 31 : 0;
	if (a == rt || b == rt || (c && c == rt)) return false;
	int w = writes(mid);
	return w >= 0 && (unsigned)w != rs;
}

enum { K_NONE, K_COND, K_COND_L, K_J, K_JAL, K_JR, K_ERET };

static bool halves_match(uint32_t op, uint32_t next)
{
	unsigned o = op >> 26, n = next >> 26;
	if (((next >> 21) & 31) != ((op >> 21) & 31) || ((next >> 16) & 31) != ((op >> 16) & 31)) return false;
	int i1 = (int16_t)op, i2 = (int16_t)next, width, hi_i, lo_i;
	if ((o == 0x1a && n == 0x1b) || (o == 0x1b && n == 0x1a)) { width = 8; hi_i = o == 0x1a ? i1 : i2; lo_i = o == 0x1a ? i2 : i1; }
	else if ((o == 0x22 && n == 0x26) || (o == 0x26 && n == 0x22)) { width = 4; hi_i = o == 0x22 ? i1 : i2; lo_i = o == 0x22 ? i2 : i1; }
	else return false;
	return hi_i == lo_i + width - 1;
}

// A screen copy: "ldr a0,0(t8); ldr a1,8(t8) ... ldl a0,7(t8); ldl a1,15(t8)", other loads between a load's halves. The whole
// load can go where its first half is if what lies between doesn't touch its registers. A fault in there comes back to run
// the second half on its own, over the same bytes. Which instruction is the other half, body meaning the delay slot; -1, none.
static int find_half(int i, int body, uint32_t pc, int kind, uint32_t br, uint32_t slot)
{
	uint32_t op = guest_word(pc + 4u * (uint32_t)i);
	unsigned o = op >> 26, rs = (op >> 21) & 31, rt = (op >> 16) & 31;
	if (!(o == 0x1a || o == 0x1b || o == 0x22 || o == 0x26) || rs == rt || !rt) return -1;
	for (int j = i + 1; j <= body; j++) {
		if (j == body) {
			if (!slot || !halves_match(op, slot)) return -1;
			const unsigned bo = br >> 26, b_rs = (br >> 21) & 31, b_rt = (br >> 16) & 31;
			if (kind == K_COND) return b_rs == rt || ((bo == 4 || bo == 5) && b_rt == rt) ? -1 : j;
			if (kind == K_J) return j;
			if (kind == K_JAL) return rt == 31 ? -1 : j;
			if (kind == K_JR) return b_rs == rt || ((br & 63) == 9 && ((br >> 11) & 31) == rt) ? -1 : j;
			return -1;
		}
		uint32_t mid = guest_word(pc + 4u * (uint32_t)j);
		if (halves_match(op, mid)) return j;
		const unsigned mo = mid >> 26;
		const bool load = mo == 0x20 || mo == 0x21 || mo == 0x23 || mo == 0x24 || mo == 0x25 || mo == 0x27 || mo == 0x37 ||
			mo == 0x1a || mo == 0x1b || mo == 0x22 || mo == 0x26;
		bool alu = mo >= 0x08 && mo <= 0x0f;
		if (mo == 0) {
			const unsigned f = mid & 63;
			alu = !((f >= 0x08 && f <= 0x0f) || (f >= 0x10 && f <= 0x1f) || (f >= 0x30 && f <= 0x37));
		}
		if (!load && !alu) return -1;
		if (((mid >> 21) & 31) == rt || ((mid >> 16) & 31) == rt || (mo == 0 && ((mid >> 11) & 31) == rt)) return -1;
		const int w = writes(mid);
		if (w < 0 || (unsigned)w == rs) return -1;
	}
	return -1;
}

// "lui r,0xb000; lh r,256(r); addiu d,d,2; bne d,e,back; sh r,-2(d)", the game reading a sector a word at a time, each word through
// the helpers: most of the words as one copy, then the loop as it is for the rest.
static void gen_disk_loop(uint32_t pc)
{
	if (!jit_bulk || jit_verify) return;
	const uint32_t w0 = guest_word(pc), w1 = guest_word(pc + 4), w2 = guest_word(pc + 8), w3 = guest_word(pc + 12), w4 = guest_word(pc + 16);
	const unsigned r = (w0 >> 16) & 31, d = (w2 >> 16) & 31, e = (w3 >> 16) & 31;
	if (w0 >> 26 != 0x0f || (w0 & 0xffff) != 0xb000) return;
	if (w1 != (0x21u << 26 | r << 21 | r << 16 | 0x100)) return;
	if (w2 != (0x09u << 26 | d << 21 | d << 16 | 2)) return;
	if (w3 != (0x05u << 26 | d << 21 | e << 16 | 0xfffc)) return;
	if (w4 != (0x29u << 26 | d << 21 | r << 16 | 0xfffe)) return;
	if (!r || !d || !e || r == d || r == e || d == e || pin[d] < 0 || pin[e] < 0) return;
	clrldi32(S3, pin[d]);
	clrldi32(S4, pin[e]);
	b_to(g.t_bulk, 1);
	add(S4, S3, S3);
	add(pin[d], pin[d], S4);
	add(S11, S4, S4);                        // five instructions a word
	add(S11, S11, S3);
	add(RCYC, RCYC, S11);
}

// ---- blocks ----
static uint32_t *known_code(uint32_t t)
{
	if (t - MAP_BASE < MAP_BYTES && !(t & 3)) return (uint32_t *)(uintptr_t)g.map[(t - MAP_BASE) >> 2];
	return NULL;
}

// Leaves the block for a guest address known here.
static void exit_static(uint32_t t)
{
	cmpld(0, RCYC, RDL);
	add_stub(bc_later(BO_F, CR_LT), ST_EXIT, 0, 0, t, 0, NULL);
	uint32_t *code = t == g.block_pc ? g.block_code : (jit_verify ? NULL : known_code(t));
	if (code) { b_to(code, 0); return; }
	load_imm32(S3, t);
	b_to(g.link, jit_chain ? 1 : 0);
}

static int kind_of(uint32_t op)
{
	unsigned o = op >> 26, rt = (op >> 16) & 31;
	enum { NONE, COND, COND_L, J, JAL, JR, ERET };
	if (o == 0) {
		if ((op & 63) == 8) return JR;
		if ((op & 63) == 9) return JR;
		return NONE;
	}
	if (o == 1) {
		if (rt <= 0x03 || (rt >= 0x10 && rt <= 0x13)) return (rt & 2) ? COND_L : COND;
		return NONE;
	}
	if (o == 2) return J;
	if (o == 3) return JAL;
	if (o >= 4 && o <= 7) return COND;
	if (o >= 0x14 && o <= 0x17) return COND_L;
	if ((o == 0x10 || o == 0x11) && ((op >> 21) & 31) == 8) return (op >> 17) & 1 ? COND_L : COND;
	if (o == 0x10 && ((op >> 21) & 31) >= 0x10 && (op & 63) == 0x18) return ERET;
	return NONE;
}

// cr2 := the branch's condition; returns the BO/BI that branches when it's true.
static void gen_cond(uint32_t op, int *bo, int *bi)
{
	unsigned o = op >> 26, rs = (op >> 21) & 31, rt = (op >> 16) & 31;
	const int CR2 = 8;
	if (o == 4 || o == 0x14 || o == 5 || o == 0x15) {
		int a = src(rs, S3);
		if (rt == 0) cmpdi(2, a, 0);
		else { int b = src(rt, S4); cmpd(2, a, b); }
		*bo = (o == 4 || o == 0x14) ? BO_T : BO_F;
		*bi = CR2 + CR_EQ;
	} else if (o == 6 || o == 0x16) { cmpdi(2, src(rs, S3), 0); *bo = BO_F; *bi = CR2 + CR_GT; }
	else if (o == 7 || o == 0x17) { cmpdi(2, src(rs, S3), 0); *bo = BO_T; *bi = CR2 + CR_GT; }
	else if (o == 1) {
		cmpdi(2, src(rs, S3), 0);
		*bo = (rt & 1) ? BO_F : BO_T;
		*bi = CR2 + CR_LT;
	} else if (o == 0x11) {
		lwz(S3, RCPU, (int)offsetof(cpu_t, fcr31));
		rlwinm(S3, S3, 9, 31, 31);
		cmpwi(2, S3, 0);
		*bo = (op >> 16) & 1 ? BO_F : BO_T;
		*bi = CR2 + CR_EQ;
	} else {                                 // BC0: the interpreter takes CpCond as false
		li(S3, 0);
		cmpwi(2, S3, 0);
		*bo = (op >> 16) & 1 ? BO_F : BO_T;
		*bi = CR2 + CR_EQ;
	}
}

static bool links(uint32_t op) { return op >> 26 == 1 && ((op >> 16) & 31) >= 0x10; }
static inline int invert(int bo) { return bo == BO_T ? BO_F : BO_T; }

static void note_code(uint32_t pc)
{
	uint32_t pa = pc & 0x1fffffffu;
	uint32_t i;
	if (pa < RAM0_SIZE) i = pa;
	else if (pa - 0x08000000u < RAM2_SIZE) i = RAM0_SIZE + (pa - 0x08000000u);
	else return;                             // ROM
	g.code_words[i >> 5] |= 1u << ((i >> 2) & 7);
	if (!g.code_pages[i >> 12]) {
		g.code_pages[i >> 12] = 1;
		uint32_t page = pa >> 12;
		g.wr_table[(0x80000000u >> 12) + page] = 0;
		g.wr_table[(0xa0000000u >> 12) + page] = 0;
		jit_tlb_changed();
	}
}

static void fill_tables(void)
{
	memset(g.rd_table, 0, PAGES * 4);
	memset(g.wr_table, 0, PAGES * 4);
	for (uint32_t seg = 0x80000000u; seg <= 0xa0000000u; seg += 0x20000000u) {
		for (uint32_t off = 0; off < RAM0_SIZE; off += 4096) g.rd_table[(seg + off) >> 12] = (uint32_t)(uintptr_t)&ram0[off];
		for (uint32_t off = 0; off < RAM2_SIZE; off += 4096) g.rd_table[(seg + 0x08000000u + off) >> 12] = (uint32_t)(uintptr_t)&ram2[off];
		if (jit_verify) continue;            // every store through the helper, for the log
		for (uint32_t off = 0; off < RAM0_SIZE; off += 4096) g.wr_table[(seg + off) >> 12] = (uint32_t)(uintptr_t)&ram0[off];
		for (uint32_t off = 0; off < RAM2_SIZE; off += 4096) g.wr_table[(seg + 0x08000000u + off) >> 12] = (uint32_t)(uintptr_t)&ram2[off];
	}
}

static void do_flush(void)
{
	jit_stats.flushes++;
	g.flush_pending = false;
	jit_site = 0;
	memset(g.map, 0, MAP_BYTES);
	memset(g.other, 0, OTHER_SLOTS * sizeof *g.other);
	memset(g.code_words, 0, RAM_SIZE / 32);
	memset(g.code_pages, 0, RAM_PAGES);
	nmapped = 0;
	fill_tables();
	// Xenia keeps what it compiled from an address, so there the pool's never reused: a fresh one past the old.
	if (jit_chain || (size_t)(g.pool_end - g.p) < pool_guard) g.p = g.code_start;
	if (!jit_chain && g.p == g.code_start) xsdk_log_write("jit: pool reused, under Xenia that isn't safe");
}

static void *compile_block(uint32_t pc);

// Timed, for the log: translating a fight's code the first time it runs is what the loads before it cost.
static void *compile(uint32_t pc)
{
	const uint64_t t0 = __builtin_ppc_get_timebase();
	void *code = compile_block(pc);
	jit_stats.compile_ticks += __builtin_ppc_get_timebase() - t0;
	return code;
}

static void *compile_block(uint32_t pc)
{
	if ((size_t)(g.pool_end - g.p) < pool_guard) do_flush();
	uint32_t *start = g.p;
	g.block_pc = pc;
	g.block_code = start;
	g.nstubs = 0;

	// How far it goes: to a branch and its delay slot, or MAX_OPS.
	int n = 0, kind = K_NONE;
	bool twin = false;
	while (n < MAX_OPS) {
		uint32_t op = guest_word(pc + 4u * (uint32_t)n);
		kind = kind_of(op);
		n++;
		if (kind) break;
	}
	uint32_t br_pc = kind ? pc + 4u * (uint32_t)(n - 1) : pc + 4u * (uint32_t)n;
	uint32_t br = guest_word(br_pc);
	uint32_t slot = 0;
	if (kind && kind != K_ERET) {
		slot = guest_word(br_pc + 4);
		// A sprite decoder's "bne a1,zero,X; beq a1,zero,X; add": conditional in conditional, handled below. Else the interpreter's.
		if (kind == K_COND && kind_of(slot) == K_COND && !links(br) && !links(slot)) twin = true;
		else if (kind_of(slot)) {
			if (n == 1) return NULL;
			n--;                             // stop just before it
			kind = K_NONE;
			br_pc = pc + 4u * (uint32_t)n;
		}
	}
	gen_disk_loop(pc);
	int count = kind == K_NONE ? n : (kind == K_ERET ? n : n + 1);
	addi(RCYC, RCYC, count);

	int body = kind == K_NONE ? n : n - 1;
	bool done[MAX_OPS] = { false };
	for (int i = 0; i < body; i++) {
		uint32_t at = pc + 4u * (uint32_t)i, op = guest_word(at);
		note_code(at);
		if (done[i]) continue;
		const int half = find_half(i, body, pc, kind, br, slot);
		if (half >= 0 && gen_pair(op, half < body ? guest_word(pc + 4u * (uint32_t)half) : slot, at)) {
			if (half < body) done[half] = true;
			else slot = 0;
			continue;
		}
		if (i + 1 < body && gen_pair(op, guest_word(at + 4), at)) {
			note_code(at + 4);
			i++;
			continue;
		}
		// A blitter's loop: sdl, the branch back, sdr in its delay slot. A store's halves can go together before the
		// branch, which reads no memory; the slot is then empty. Not when the slot runs only if taken.
		if (i + 1 == body && (kind == K_COND || kind == K_J || kind == K_JAL || kind == K_JR) && slot) {
			const unsigned o = op >> 26;
			if ((o == 0x2c || o == 0x2d || o == 0x2a || o == 0x2e) && gen_pair(op, slot, at)) {
				slot = 0;
				continue;
			}
		}
		if (i + 2 < body && pair_gap_ok(op, guest_word(at + 4)) && gen_pair(op, guest_word(at + 8), at)) {
			gen_op(guest_word(at + 4), at + 4, false);
			note_code(at + 4);
			note_code(at + 8);
			i += 2;
			continue;
		}
		gen_op(op, at, false);
	}

	if (kind == K_NONE) {
		exit_static(br_pc);
	} else if (kind == K_ERET) {
		note_code(br_pc);
		gen_interp(br, br_pc, false);
		exit_static(br_pc + 4);
	} else {
		note_code(br_pc);
		note_code(br_pc + 4);
		uint32_t tgt_b = br_pc + 4 + (uint32_t)((int32_t)(int16_t)br * 4);
		uint32_t tgt_j = ((br_pc + 4) & 0xf0000000u) | ((br & 0x3ffffff) << 2);
		if (kind == K_JR) {
			unsigned rs = (br >> 21) & 31, rd = (br & 63) == 9 ? (br >> 11) & 31 : 0;
			int w = writes(slot);
			bool keep = w != 0 ? (w == -1 || (unsigned)w == rs) : false;
			keep = keep || (rd && rd == rs);
			if (keep || slot) {              // kept through the slot, or just read after it, by what the slot does
				int t = src(rs, S3);
				if (keep) std_(t, RSP, SAVE_JR);
				else if (pin[rs] < 0 || rs == 0) { std_(t, RSP, SAVE_JR); keep = true; }
			}
			if (rd) { int d = dst(rd); load_imm32(d, br_pc + 8); wb(rd, d); }
			gen_op(slot, br_pc + 4, true);
			if (keep) ld(S3, RSP, SAVE_JR);
			else { int t = src(rs, S3); mr(S3, t); }
			cmpld(0, RCYC, RDL);
			bc_rel(BO_T, CR_LT, 8);
			b_to(g.exit_pc, 0);
			b_to(g.ind, 0);
		} else if (kind == K_J || kind == K_JAL) {
			if (kind == K_JAL) { int d = dst(31); load_imm32(d, br_pc + 8); wb(31, d); }
			gen_op(slot, br_pc + 4, true);
			exit_static(tgt_j);
		} else {
			int bo, bi;
			unsigned o = br >> 26;
			gen_cond(br, &bo, &bi);
			if (o == 1 && ((br >> 16) & 31) >= 0x10) { int d = dst(31); load_imm32(d, br_pc + 8); wb(31, d); }
			uint32_t *not_taken;
			if (twin) {
				not_taken = bc_later(invert(bo), bi);
				// Taken: the second runs in its slot. Taken too, it counts from the first's target, as the interpreter's does.
				int bo2, bi2;
				gen_cond(slot, &bo2, &bi2);
				add_stub(bc_later(bo2, bi2), ST_DELAY, 0, 0, tgt_b, tgt_b + (uint32_t)((int32_t)(int16_t)slot * 4), NULL);
				exit_static(tgt_b);
				bc_bind(not_taken, g.p);
				addi(RCYC, RCYC, -1);            // not taken: the second is a branch of its own, in its own block
				exit_static(br_pc + 4);
			} else if (kind == K_COND) {
				gen_op(slot, br_pc + 4, true);
				not_taken = bc_later(invert(bo), bi);
				exit_static(tgt_b);
				bc_bind(not_taken, g.p);
				exit_static(br_pc + 8);
			} else {                         // branch likely: the slot runs only if taken
				not_taken = bc_later(invert(bo), bi);
				gen_op(slot, br_pc + 4, true);
				exit_static(tgt_b);
				bc_bind(not_taken, g.p);
				addi(RCYC, RCYC, -1);
				exit_static(br_pc + 8);
			}
		}
	}
	emit_stubs();
	jit_stats.blocks++;
	jit_stats.code_bytes = (uint64_t)((char *)g.p - (char *)g.pool);
	xsdk_code_flush(start, (size_t)((char *)g.p - (char *)start));
	return start;
}

void *jit_lookup(uint32_t pc)
{
	if (g.flush_pending) do_flush();
	// Boot EPROM accesses are timed by the interpreter.
	const uint32_t pa = pc & 0x1fffffffu;
	if ((pc & 0xc0000000u) != 0x80000000u || (pc & 3)
		|| pa - 0x1fc00000u < ROM_SIZE || !mem_ptr(pa)) return NULL;
	void *code;
	if (pc - MAP_BASE < MAP_BYTES) {
		uint32_t *slot = &g.map[(pc - MAP_BASE) >> 2];
		code = (void *)(uintptr_t)*slot;
		if (!code) {
			code = compile(pc);
			if (!code) return NULL;
			g.map[(pc - MAP_BASE) >> 2] = (uint32_t)(uintptr_t)code;
		}
	} else {
		uint32_t i = (pc >> 2) * 2654435761u >> 16;
		for (;;) {
			if (g.other[i].va == pc) { code = (void *)(uintptr_t)g.other[i].code; break; }
			if (!g.other[i].va) {
				code = compile(pc);
				if (!code) return NULL;
				// a flush may have emptied the table: this slot is as good as any
				g.other[i].va = pc;
				g.other[i].code = (uint32_t)(uintptr_t)code;
				break;
			}
			i = (i + 1) & (OTHER_SLOTS - 1);
		}
	}
	if (jit_site) {
		if (jit_site_target == pc && jit_chain) {
			uint32_t *site = (uint32_t *)(uintptr_t)jit_site;
			*site = 18u << 26 | (((uint32_t)((char *)code - (char *)site)) & 0x3fffffc);
			xsdk_code_flush(site, 4);
		}
		jit_site = 0;
	}
	return code;
}

void jit_enter(void *code)
{
	jit_stats.enters++;
	HOT(cpu.pc, 'E');
	g.enter(code);
}

bool jit_is_code(uint32_t pa)
{
	uint32_t i;
	if (pa < RAM0_SIZE) i = pa;
	else if (pa - 0x08000000u < RAM2_SIZE) i = RAM0_SIZE + (pa - 0x08000000u);
	else return false;
	return g.code_words && (g.code_words[i >> 5] >> ((i >> 2) & 7) & 1);
}

void jit_code_written(void)
{
	g.flush_pending = true;
	rec_deadline = 0;
}

void jit_reset(void)
{
	g.flush_pending = true;
}

void jit_init(void)
{
	void *base;
	size_t bytes;
	xsdk_jit_pool(&base, &bytes);
	g.pool = base;
	g.pool_end = (uint32_t *)((char *)base + bytes);
	g.p = g.pool;
	for (int i = 0; i < 32; i++) pin[i] = -1;
	for (int i = 0; i < 19; i++) pin[pinned_guest[i]] = (int8_t)pinned_host[i];
	g.rd_table = malloc(PAGES * 4);
	g.wr_table = malloc(PAGES * 4);
	g.map = malloc(MAP_BYTES);
	g.other = malloc(OTHER_SLOTS * sizeof *g.other);
	g.code_words = malloc(RAM_SIZE / 32);
	g.code_pages = malloc(RAM_PAGES);
	g.vcount = calloc(1, MAP_BYTES / 4);
	if (!g.rd_table || !g.wr_table || !g.map || !g.other || !g.code_words || !g.code_pages || !g.vcount) {
		xsdk_log_write("jit: out of memory");
		return;
	}
	memset(g.map, 0, MAP_BYTES);
	memset(g.other, 0, OTHER_SLOTS * sizeof *g.other);
	memset(g.code_words, 0, RAM_SIZE / 32);
	memset(g.code_pages, 0, RAM_PAGES);
	fill_tables();
	emit_fixed();
	xsdk_log_write("jit: pool %p, %u KB, fixed code %u bytes, chain %d, verify %d", base, (unsigned)(bytes >> 10),
		(unsigned)((char *)g.p - (char *)g.pool), jit_chain, jit_verify);
	jit_enabled = bytes != 0;
}

#ifdef KI_TEST
// What the verifier can't reach (its stores go through the helper) or the games didn't run: one instruction at a time, random
// values, every alignment, translated and interpreted from the same state.
void jit_selftest(void)
{
	enum { CODE = 0x88700000u, DATA = 0x88780000u, DATA_BYTES = 64 };
	static const struct { const char *name; uint32_t op; } mem_ops[] = {
		{ "sdl", 0x2cu << 26 }, { "sdr", 0x2du << 26 }, { "ldl", 0x1au << 26 }, { "ldr", 0x1bu << 26 },
	};
	static const struct { const char *name; uint32_t f; } mul_ops[] = {
		{ "div", 0x1a }, { "divu", 0x1b }, { "dmult", 0x1c }, { "dmultu", 0x1d }, { "ddiv", 0x1e }, { "ddivu", 0x1f },
	};
	// Pinned and not: t0 and a0 are, s4 and s5 aren't.
	static const uint8_t regs[][2] = { { 4, 5 }, { 20, 5 }, { 4, 21 }, { 20, 21 } };
	uint64_t x = 0x9e3779b97f4a7c15ull;
	uint32_t at = CODE;
	int compared = 0, different = 0;
	static cpu_t s0, sj;
	static uint8_t mem0[DATA_BYTES], memj[DATA_BYTES];
	uint8_t *data = mem_ptr(DATA & 0x1fffffffu);
	for (int round = 0; round < 2000; round++) {
		#define RND() (x ^= x << 13, x ^= x >> 7, x ^= x << 17, x)
		const int kind = round % 10, rp = (round / 10) % 4;
		const unsigned rt = regs[rp][0], rs = regs[rp][1];
		uint32_t op;
		const char *name;
		if (kind < 4) {
			name = mem_ops[kind].name;
			op = mem_ops[kind].op | rs << 21 | rt << 16 | (uint32_t)(RND() & 7);
		} else {
			name = mul_ops[kind - 4].name;
			op = rt << 21 | rs << 16 | mul_ops[kind - 4].f;
		}
		const uint32_t words[4] = { op, 2u << 26 | (((at + 16) >> 2) & 0x3ffffff), 0, 0 };
		uint8_t *code_at = mem_ptr(at & 0x1fffffffu);
		for (int i = 0; i < 4; i++) { const uint32_t w = le32(words[i]); memcpy(code_at + 4 * i, &w, 4); }
		for (int i = 1; i < 32; i++) cpu.r[i] = RND();
		if (kind < 4) cpu.r[rs] = (uint64_t)(int64_t)(int32_t)(DATA + 16 + (uint32_t)(RND() & 15));
		else {
			// Ordinary values as well, and what the division leaves to the interpreter.
			const unsigned how = (unsigned)RND() & 7;
			if (how == 0) cpu.r[rs] = 0;
			if (how == 1) cpu.r[rs] = ~0ull;
			if (how == 2) { cpu.r[rt] = 1ull << 63; cpu.r[rs] = ~0ull; }
			if (how == 3) { cpu.r[rt] = (uint64_t)(int64_t)INT32_MIN; cpu.r[rs] = ~0ull; }
			if (how == 4) { cpu.r[rt] = (uint64_t)(int64_t)(int32_t)RND(); cpu.r[rs] = (uint64_t)(int64_t)(int32_t)RND(); }
		}
		for (int i = 0; i < DATA_BYTES; i++) data[i] = (uint8_t)RND();
		cpu.pc = at; cpu.npc = at + 4; cpu.next_delay = false; cpu.in_delay = false; cpu.cycles = 0;
		cpu_exc = false; rec_deadline = 0; irq_dirty = false;   // or the helper would stop the block early, as it may
		s0 = cpu;
		memcpy(mem0, data, DATA_BYTES);
		void *code = jit_lookup(at);
		g.enter(code);
		sj = cpu;
		memcpy(memj, data, DATA_BYTES);
		cpu = s0;
		memcpy(data, mem0, DATA_BYTES);
		cpu_interp_replay(sj.cycles);
		bool bad = memcmp(memj, data, DATA_BYTES) != 0 || cpu.hi != sj.hi || cpu.lo != sj.lo || cpu.pc != sj.pc;
		for (int i = 1; i < 32; i++) if (cpu.r[i] != sj.r[i]) bad = true;
		compared++;
		if (bad && ++different <= 20)
			printf("selftest DIFFERENT %s rt %u rs %u: rt jit %016llx interp %016llx hi %016llx %016llx lo %016llx %016llx pc %08x %08x\n", name, rt, rs,
				(unsigned long long)sj.r[rt], (unsigned long long)cpu.r[rt], (unsigned long long)sj.hi, (unsigned long long)cpu.hi,
				(unsigned long long)sj.lo, (unsigned long long)cpu.lo, (unsigned)sj.pc, (unsigned)cpu.pc);
		at += 16;
	}
	printf("selftest: %d compared, %d different\n", compared, different);
}
#endif

// ---- the verifier: each block run translated, its state and stores set aside, then interpreted from the same start ----
enum { LOG_MAX = 256 };
typedef struct { uint32_t pa; uint8_t size; uint8_t old[8]; uint8_t val[8]; } log_entry_t;
static log_entry_t logj[LOG_MAX], logi[LOG_MAX];
static int nlog, log_phase;
bool jit_logging;

void jit_log_store(uint32_t pa, const uint8_t *host, unsigned size)
{
	log_entry_t *l = log_phase ? logi : logj;
	if (nlog >= LOG_MAX) return;
	l[nlog].pa = pa;
	l[nlog].size = (uint8_t)size;
	memcpy(l[nlog].old, host, size);
	nlog++;
}

extern void cpu_interp_replay(uint64_t until);

#ifdef KI_TEST
// div divu dmult dmultu ddiv ddivu ldl ldr lwl-or-lwr mfc0-of-cause branch-in-a-delay-slot
static uint64_t verified_kind[11];
void jit_verified_report(void)
{
	printf("verified by kind: div %llu divu %llu dmult %llu dmultu %llu ddiv %llu ddivu %llu ldl %llu ldr %llu lwl/lwr %llu mfc0 cause %llu branch in slot %llu\n",
		(unsigned long long)verified_kind[0], (unsigned long long)verified_kind[1], (unsigned long long)verified_kind[2], (unsigned long long)verified_kind[3],
		(unsigned long long)verified_kind[4], (unsigned long long)verified_kind[5], (unsigned long long)verified_kind[6], (unsigned long long)verified_kind[7],
		(unsigned long long)verified_kind[8], (unsigned long long)verified_kind[9], (unsigned long long)verified_kind[10]);
}
#endif

void jit_verify_run(void *code)
{
	uint32_t pc0 = cpu.pc;
	static cpu_t s0, sj;
	s0 = cpu;
	uint8_t cnt = 0;
	uint8_t *vc = pc0 - MAP_BASE < MAP_BYTES ? &g.vcount[(pc0 - MAP_BASE) >> 2] : NULL;
	if (vc) cnt = *vc;
	bool idle0 = cpu_idle;

	g.saw_io = false;
	nlog = 0; log_phase = 0; jit_logging = true;
	cpu_exc = false;
	rec_deadline = 0;
	jit_enter(code);
	jit_logging = false;
	int nj = nlog;
	bool exc = cpu_exc;
	cpu_exc = false;
	if (g.saw_io || exc || cnt >= 3) {
		jit_stats.skipped++;
		return;
	}
	if (vc) (*vc)++;
	sj = cpu;
	bool idle_j = cpu_idle;
	// What the translated code stored, then back to how memory was.
	for (int i = 0; i < nj; i++) {
		uint8_t *p = mem_ptr(logj[i].pa);
		if (p) memcpy(logj[i].val, p, logj[i].size);
	}
	for (int i = nj - 1; i >= 0; i--) {
		uint8_t *p = mem_ptr(logj[i].pa);
		if (p) memcpy(p, logj[i].old, logj[i].size);
	}
	cpu = s0;
	cpu_idle = idle0;
	nlog = 0; log_phase = 1; jit_logging = true;
	cpu_interp_replay(sj.cycles);
	jit_logging = false;
	int ni = nlog;

	bool bad = false;
	char what[256] = "";
	for (int r = 1; r < 32 && !bad; r++)
		if (cpu.r[r] != sj.r[r]) { bad = true; snprintf(what, sizeof what, "r%d jit %016llx interp %016llx", r, (unsigned long long)sj.r[r], (unsigned long long)cpu.r[r]); }
	if (!bad && cpu.hi != sj.hi) { bad = true; snprintf(what, sizeof what, "hi"); }
	if (!bad && cpu.lo != sj.lo) { bad = true; snprintf(what, sizeof what, "lo"); }
	if (!bad && cpu.pc != sj.pc) { bad = true; snprintf(what, sizeof what, "pc jit %08x interp %08x", (unsigned)sj.pc, (unsigned)cpu.pc); }
	for (int i = 0; i < nj && !bad; i++) {
		uint8_t *p = mem_ptr(logj[i].pa);
		// the last store to a byte counts: compare only where no later store of the list covers it
		bool later = false;
		for (int k = i + 1; k < nj; k++) if (logj[k].pa < logj[i].pa + logj[i].size && logj[i].pa < logj[k].pa + logj[k].size) later = true;
		if (p && !later && memcmp(p, logj[i].val, logj[i].size)) {
			bad = true;
			snprintf(what, sizeof what, "store at %08x", (unsigned)logj[i].pa);
		}
	}
	// Every store the interpreter made, the translated code made too.
	for (int i = 0; i < ni && !bad; i++) {
		for (unsigned b = 0; b < logi[i].size; b++) {
			uint32_t pa = logi[i].pa + b;
			uint8_t *now = mem_ptr(pa);
			if (now && *now == logi[i].old[b]) continue;
			bool found = false;
			for (int k = 0; k < nj; k++) if (pa >= logj[k].pa && pa < logj[k].pa + logj[k].size) found = true;
			if (!found) { bad = true; snprintf(what, sizeof what, "store missing at %08x", (unsigned)pa); break; }
		}
	}
	(void)idle_j;
	jit_stats.verified++;
#ifdef KI_TEST
	// What the comparisons covered, by kinds of instruction: a block's, up to its branch and delay slot.
	for (uint32_t k = 0; k < MAX_OPS; k++) {
		const uint32_t word = guest_word(pc0 + 4 * k);
		const unsigned o = word >> 26, f = word & 63;
		if (o == 0 && f >= 0x1a && f <= 0x1f) verified_kind[f - 0x1a]++;
		if (o == 0x1a || o == 0x1b) verified_kind[6 + (o - 0x1a)]++;
		if (o == 0x22 || o == 0x26) verified_kind[8]++;
		if (o == 0x10 && ((word >> 21) & 31) == 0 && ((word >> 11) & 31) == CP0_CAUSE) verified_kind[9]++;
		if (kind_of(word)) {
			const uint32_t next = guest_word(pc0 + 4 * k + 4);
			if (kind_of(next)) verified_kind[10]++;
			if ((next >> 26) == 0x1a || (next >> 26) == 0x1b) verified_kind[6 + ((next >> 26) - 0x1a)]++;
			break;
		}
	}
#endif
	if (bad) {
		jit_stats.mismatches++;
		if (jit_stats.mismatches <= 60) {
			xsdk_log_write("jit: MISMATCH block %08x: %s (%d stores, %d)", (unsigned)pc0, what, nj, ni);
			for (uint32_t k = 0; k < 8; k++) {
				char dis[96];
				uint32_t op = guest_word(pc0 + 4 * k);
				xsdk_log_write("   %08x: %08x %s", (unsigned)(pc0 + 4 * k), (unsigned)op, cpu_disasm(pc0 + 4 * k, op, dis));
			}
		}
	}
}
