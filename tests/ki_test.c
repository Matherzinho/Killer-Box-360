// ki360's translator on a PC: the machine and the translator built for big-endian Linux and run under qemu-ppc64, which runs
// the PowerPC it writes exactly. Xenia can't: it won't let a title write its executable pages.
//   ki_test ki1|ki2 RUN_DIR DISK FRAMES SCRIPT_FILE [verify] [interp] [nochain]
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#include "cpu.h"
#include "game.h"
#include "ide.h"
#include "jit.h"
#include "mem.h"
#include "rec.h"
#include "sound.h"

void xsdk_log_write(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

#define POOL_BYTES (16u << 20)
void xsdk_jit_pool(void **base, size_t *bytes)
{
	void *p = mmap((void *)0x60000000, POOL_BYTES, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	if (p == MAP_FAILED) { perror("mmap"); exit(1); }
	*base = p;
	*bytes = POOL_BYTES;
}
void xsdk_code_flush(const void *start, size_t bytes) { __builtin___clear_cache((char *)start, (char *)start + bytes); }
void MmSetAddressProtect(void *base, uint32_t size, uint32_t protect) { (void)base; (void)size; (void)protect; }

static const char *run_dir;
bool ki_load_rom(const char *name, uint8_t *buf, size_t size)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", run_dir, name);
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	size_t n = fread(buf, 1, size, f);
	fclose(f);
	return n == size;
}

enum { IN_HQ = 1, IN_HM = 2, IN_HF = 4, IN_LQ = 8, IN_LM = 0x10, IN_LF = 0x20, IN_UP = 0x40, IN_DOWN = 0x80, IN_LEFT = 0x100, IN_RIGHT = 0x200, IN_START = 0x400, IN_COIN = 0x800, IN_TEST = 0x1000 };
typedef struct { const char *name; int port; uint32_t bit; } button_t;
static const button_t buttons[] = {
	{ "p1hq", 0, IN_HQ }, { "p1hm", 0, IN_HM }, { "p1hf", 0, IN_HF }, { "p1lq", 0, IN_LQ }, { "p1lm", 0, IN_LM }, { "p1lf", 0, IN_LF },
	{ "p1up", 0, IN_UP }, { "p1down", 0, IN_DOWN }, { "p1left", 0, IN_LEFT }, { "p1right", 0, IN_RIGHT }, { "start1", 0, IN_START },
	{ "coin1", 0, IN_COIN }, { "test", 0, IN_TEST },
	{ "p2hq", 1, IN_HQ }, { "p2hm", 1, IN_HM }, { "p2hf", 1, IN_HF }, { "p2lq", 1, IN_LQ }, { "p2lm", 1, IN_LM }, { "p2lf", 1, IN_LF },
	{ "p2up", 1, IN_UP }, { "p2down", 1, IN_DOWN }, { "p2left", 1, IN_LEFT }, { "p2right", 1, IN_RIGHT }, { "start2", 1, IN_START },
	{ "coin2", 1, IN_COIN },
};
typedef struct { int frame, len; const button_t *b; } ev_t;
static ev_t script[512];
static int nscript;

static void load_script(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) return;
	static char text[16384];
	size_t n = fread(text, 1, sizeof text - 1, f);
	fclose(f);
	text[n] = 0;
	for (char *t = strtok(text, ",\r\n "); t && nscript < 512; t = strtok(NULL, ",\r\n ")) {
		int frame, len;
		char name[16];
		if (sscanf(t, "%d:%15[^:]:%d", &frame, name, &len) != 3) continue;
		for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; i++)
			if (!strcmp(name, buttons[i].name)) script[nscript++] = (ev_t){ frame, len, &buttons[i] };
	}
}

#define LINES 261
#define VISIBLE_LINES 240
#define CYCLES_PER_LINE ((int)(100000000.0 / 58.9634 / LINES))
static int sound_acc, slice_cycles = 256;

static void run_frame(void)
{
	for (int line = 0; line < LINES; line++) {
		if (line == VISIBLE_LINES) cpu_set_irq(0, true);
		if (line == 0) cpu_set_irq(0, false);
		int remaining = CYCLES_PER_LINE;
		while (remaining > 0) {
			int slice = remaining < slice_cycles ? remaining : slice_cycles;
			int ran = (int)cpu_run((uint64_t)slice);
			if (cpu_idle) {
				cpu_skip((uint64_t)(remaining - ran));
				slice = remaining;
			}
			ide_tick(slice);
			sound_acc += slice;
			sound_run(sound_acc / 10);
			sound_acc %= 10;
			remaining -= slice;
		}
	}
}

static volatile bool ide_stop;
static void *ide_thread(void *unused) { (void)unused; ide_thread_run(&ide_stop); return NULL; }
static volatile bool dsp_stop;
static void *dsp_thread(void *unused) { (void)unused; sound_thread_run(&dsp_stop); return NULL; }

int main(int argc, char **argv)
{
	if (argc < 6) return 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	mallopt(M_MMAP_MAX, 0);           // everything low, as on the console: the translator keeps 32-bit addresses
	const bool ki1 = !strcmp(argv[1], "ki1");
	run_dir = argv[2];
	const int frames = atoi(argv[4]);
	bool verify = false, interp = false, nochain = false, async = false, selftest = false;
	int slice = 0;
	int dump_every = 0;
	const char *dump_dir = ".";
	for (int i = 6; i < argc; i++) {
		if (!strcmp(argv[i], "verify")) verify = true;
		if (!strcmp(argv[i], "interp")) interp = true;
		if (!strcmp(argv[i], "nochain")) nochain = true;
		if (!strcmp(argv[i], "async")) async = true;
		if (!strcmp(argv[i], "nobulk")) jit_bulk = false;
		if (!strcmp(argv[i], "selftest")) selftest = true;
		if (!strncmp(argv[i], "slice=", 6)) slice = atoi(argv[i] + 6);
		if (!strncmp(argv[i], "dump=", 5)) { dump_every = atoi(argv[i] + 5); dump_dir = argv[i + 1]; i++; }
	}
	game_select(ki1 ? &game_ki1 : &game_ki2);
	const char *rom_name = ki1 ? "ki-l14.u98" : "ki2-l14.u98";
	if (!ki_load_rom(rom_name, rom, ROM_SIZE)) { printf("no boot ROM\n"); return 1; }
	if (!ide_open(argv[3], NULL, game.cyls, game.heads, game.secs, game.serial_offset)) { printf("no disk\n"); return 1; }
	if (!sound_init("")) printf("no sound\n");
	hw.dsw = 0xfffff1ff;
	for (int i = 6; i < argc; i++)
		if (!strncmp(argv[i], "difficulty=", 11)) {
			extern int adjust_difficulty(void);
			extern bool adjust_set_difficulty(int);
			const int was = adjust_difficulty();
			printf("difficulty was %d, set %d: %d, now %d\n", was, atoi(argv[i] + 11), adjust_set_difficulty(atoi(argv[i] + 11)), adjust_difficulty());
		}
	jit_verify = verify;
	jit_chain = !nochain;
	if (!interp) jit_init();
	if (slice) slice_cycles = slice;
	cpu_reset();
	rec_init();
	load_script(argv[5]);
	if (selftest) {
		extern void jit_selftest(void);
		jit_selftest();
		return 0;
	}
	if (async) {
		pthread_t t, u;
		sound_async = true;
		pthread_create(&t, NULL, dsp_thread, NULL);
		if (ide_async_begin()) pthread_create(&u, NULL, ide_thread, NULL);
	}
	const uint64_t start = (uint64_t)clock();
	for (int f = 1; f <= frames; f++) {
		uint32_t v[2] = { 0, 0 };
		for (int i = 0; i < nscript; i++)
			if (f >= script[i].frame && f < script[i].frame + script[i].len) v[script[i].b->port] |= script[i].b->bit;
		hw.p1 = ~v[0];
		hw.p2 = ~v[1];
		run_frame();
		if (f % 20 == 0) {
			const uint64_t h = ki_hash();
			printf("ki360 hash %d: %016llx audio 0 cycles %llu pc %08x\n", f, (unsigned long long)h, (unsigned long long)cpu.cycles, (unsigned)cpu.pc);
			if (game.health_p1)
				printf("ki360 health %d: %u %u, clock %u%u\n", f, ram2[game.health_p1], ram2[game.health_p1 + game.health_step],
					ram2[game.timer_tens], ram2[game.timer_ones]);
		}
		if (dump_every && f % dump_every == 0) {
			char path[128];
			snprintf(path, sizeof path, "%s/f%d.ppm", dump_dir, f);
			FILE *o = fopen(path, "wb");
			if (o) {
				fprintf(o, "P6\n320 240\n255\n");
				const uint16_t *src = video_base();
				for (int i = 0; i < 320 * 240; i++) {
					uint32_t p = le16(src[i]);
					uint8_t c[3] = { (uint8_t)((p & 31) << 3), (uint8_t)(((p >> 5) & 31) << 3), (uint8_t)(((p >> 10) & 31) << 3) };
					fwrite(c, 1, 3, o);
				}
				fclose(o);
			}
		}
		if (f % 200 == 0)
			printf("stats %d: %.1f s, blocks %llu, %llu KB, flushes %llu, enters %llu, slow loads %llu, slow stores %llu, disk words %llu, ops %llu, verified %llu, skipped %llu, mismatches %llu\n",
				f, (double)((uint64_t)clock() - start) / CLOCKS_PER_SEC, (unsigned long long)jit_stats.blocks, (unsigned long long)(jit_stats.code_bytes >> 10), (unsigned long long)jit_stats.flushes,
				(unsigned long long)jit_stats.enters, (unsigned long long)jit_stats.slow_loads, (unsigned long long)jit_stats.slow_stores, (unsigned long long)jit_stats.disk_words, (unsigned long long)jit_stats.ops,
				(unsigned long long)jit_stats.verified, (unsigned long long)jit_stats.skipped, (unsigned long long)jit_stats.mismatches);
	}
	char ops[512] = "";
	int n = 0;
	for (int i = 0; i < 64; i++)
		if (jit_stats.op_count[i]) n += snprintf(ops + n, sizeof ops - (size_t)n, " %02x:%llu", i, (unsigned long long)jit_stats.op_count[i]);
	printf("interpreted by opcode:%s\n", ops);
	printf("status %08llx\n", (unsigned long long)cpu.cp0[CP0_STATUS]);
	extern volatile int ide_preload_state;
	extern volatile uint32_t ide_preload_mb;
	printf("preload state %d, %u MB\n", ide_preload_state, (unsigned)ide_preload_mb);
	extern void jit_hot_report(void);
	jit_hot_report();
	extern void jit_verified_report(void);
	jit_verified_report();
	return 0;
}
