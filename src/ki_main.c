// ki360: Killer Instinct and Killer Instinct 2 on the Xbox 360, from the player's own files.
// Port para Xbox 360 feito por Matherzin, baseado no UltraCombo (MIT).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "game.h"
#include "ide.h"
#include "jit.h"
#include "KillerInstinct_shaders.h"
#include "mem.h"
#include "rec.h"
#include "sound.h"
#include "xsdk/audio.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"
#include "xsdk/thread.h"

#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ARCHIVE_WRITING_APIS
#include "third_party/libchdr/deps/miniz-3.1.2/miniz.h"

#define CPU_HZ 100000000.0
#define FRAME_HZ_ARCADE 58.9634
#define LINES 261
#define VISIBLE_LINES 240
#define CYCLES_PER_LINE ((int)(CPU_HZ / FRAME_HZ_ARCADE / LINES))

static inline uint64_t ticks(void) { return __builtin_ppc_get_timebase(); }
#define TICKS_MS (49875.0)

static bool file_there(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f) fclose(f);
	return f != NULL;
}

// A flag file beside the .xex: for tests.
static int flag_file(const char *name, int if_absent)
{
	char path[128];
	snprintf(path, sizeof path, "game:\\%s", name);
	FILE *f = fopen(path, "rb");
	if (!f) return if_absent;
	int v = 1;
	if (fscanf(f, "%d", &v) != 1) v = 1;
	fclose(f);
	return v;
}

// ---- the player's files: loose, in a folder named after MAME's set, or in MAME's zip, found by CRC whatever their names ----
static uint32_t crc32_bytes(const uint8_t *p, size_t n)
{
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	uint32_t c = ~0u;
	for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
	return ~c;
}

static uint8_t *zip_data;
static size_t zip_bytes;
static mz_zip_archive zip;
static bool zip_open;

static void zip_close(void)
{
	if (zip_open) mz_zip_reader_end(&zip);
	free(zip_data);
	zip_data = NULL;
	zip_open = false;
}

static bool open_zip(const game_t *g)
{
	zip_close();
	char path[128];
	snprintf(path, sizeof path, "game:\\%s.zip", g->set);
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	zip_bytes = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	zip_data = malloc(zip_bytes);
	if (!zip_data || fread(zip_data, 1, zip_bytes, f) != zip_bytes) { fclose(f); free(zip_data); zip_data = NULL; return false; }
	fclose(f);
	memset(&zip, 0, sizeof zip);
	zip_open = mz_zip_reader_init_mem(&zip, zip_data, zip_bytes, 0);
	if (!zip_open) { free(zip_data); zip_data = NULL; }
	return zip_open;
}

static bool load_loose(const game_t *g, const char *name, uint32_t crc, uint8_t *buf, size_t size)
{
	char path[160];
	snprintf(path, sizeof path, "game:\\%s\\%s", g->set, name);
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(path, sizeof path, "game:\\%s", name);
		f = fopen(path, "rb");
	}
	if (!f) return false;
	size_t n = fread(buf, 1, size, f);
	fclose(f);
	return n == size && (!crc || crc32_bytes(buf, size) == crc);
}

static bool load_by_crc(const game_t *g, const char *name, uint32_t crc, uint8_t *buf, size_t size)
{
	if (load_loose(g, name, crc, buf, size)) return true;
	if (!zip_open) return false;
	for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); i++) {
		mz_zip_archive_file_stat st;
		if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_uncomp_size != size || st.m_crc32 != crc) continue;
		return mz_zip_reader_extract_to_mem(&zip, i, buf, size, 0);
	}
	return false;
}

// dcs.c's way to its ROMs.
bool ki_load_rom(const char *name, uint8_t *buf, size_t size)
{
	for (int i = 0; i < 8; i++)
		if (!strcmp(name, game.sound_roms[i])) return load_by_crc(&game, name, game.sound_crc[i], buf, size);
	return false;
}

static int found_version(const game_t *g, uint8_t *buf)
{
	for (int v = 0; v < 4 && g->versions[v].label; v++)
		if (load_by_crc(g, g->versions[v].rom, g->versions[v].crc, buf, ROM_SIZE)) return v;
	return -1;
}

static const char *find_disk(const game_t *g, char *path, size_t n)
{
	snprintf(path, n, "game:\\%s\\%s", g->set, g->disk);
	if (file_there(path)) return path;
	snprintf(path, n, "game:\\%s", g->disk);
	if (file_there(path)) return path;
	snprintf(path, n, "game:\\%s\\%s", g->set, g->chd);
	if (file_there(path)) return path;
	snprintf(path, n, "game:\\%s", g->chd);
	if (file_there(path)) return path;
	return NULL;
}

// ---- pads ----
enum {
	IN_HQ = 0x0001, IN_HM = 0x0002, IN_HF = 0x0004, IN_LQ = 0x0008, IN_LM = 0x0010, IN_LF = 0x0020,
	IN_UP = 0x0040, IN_DOWN = 0x0080, IN_LEFT = 0x0100, IN_RIGHT = 0x0200, IN_START = 0x0400, IN_COIN = 0x0800,
	IN_TEST = 0x1000,
};

static uint32_t pad_bits(uint32_t index, uint32_t *buttons_out)
{
	INPUT_STATE s;
	memset(&s, 0, sizeof s);
	if (XamInputGetState(index, 0, &s) != ERROR_SUCCESS) { *buttons_out = 0; return 0; }
	uint32_t b = s.gamepad.buttons, v = 0;
	*buttons_out = b;
	const int dead = 12000;
	if ((b & INPUT_GAMEPAD_DPAD_UP) || s.gamepad.thumb_ly > dead) v |= IN_UP;
	if ((b & INPUT_GAMEPAD_DPAD_DOWN) || s.gamepad.thumb_ly < -dead) v |= IN_DOWN;
	if ((b & INPUT_GAMEPAD_DPAD_LEFT) || s.gamepad.thumb_lx < -dead) v |= IN_LEFT;
	if ((b & INPUT_GAMEPAD_DPAD_RIGHT) || s.gamepad.thumb_lx > dead) v |= IN_RIGHT;
	// Punches on top, kicks below, from quick to fierce: X Y RB and A B RT.
	if (b & INPUT_GAMEPAD_X) v |= IN_HQ;
	if (b & INPUT_GAMEPAD_Y) v |= IN_HM;
	if (b & INPUT_GAMEPAD_RIGHT_SHOULDER) v |= IN_HF;
	if (b & INPUT_GAMEPAD_A) v |= IN_LQ;
	if (b & INPUT_GAMEPAD_B) v |= IN_LM;
	if (s.gamepad.right_trigger > 80) v |= IN_LF;
	if (b & INPUT_GAMEPAD_START) v |= IN_START;
	if (b & INPUT_GAMEPAD_BACK) v |= IN_COIN;
	return v;
}

// ---- scripted input, for tests: the regression's "frame:button:duration,..." ----
typedef struct { const char *name; int port; uint32_t bit; } button_t;
static const button_t script_buttons[] = {
	{ "p1hq", 0, IN_HQ }, { "p1hm", 0, IN_HM }, { "p1hf", 0, IN_HF }, { "p1lq", 0, IN_LQ }, { "p1lm", 0, IN_LM }, { "p1lf", 0, IN_LF },
	{ "p1up", 0, IN_UP }, { "p1down", 0, IN_DOWN }, { "p1left", 0, IN_LEFT }, { "p1right", 0, IN_RIGHT }, { "start1", 0, IN_START },
	{ "coin1", 0, IN_COIN }, { "test", 0, IN_TEST },
	{ "p2hq", 1, IN_HQ }, { "p2hm", 1, IN_HM }, { "p2hf", 1, IN_HF }, { "p2lq", 1, IN_LQ }, { "p2lm", 1, IN_LM }, { "p2lf", 1, IN_LF },
	{ "p2up", 1, IN_UP }, { "p2down", 1, IN_DOWN }, { "p2left", 1, IN_LEFT }, { "p2right", 1, IN_RIGHT }, { "start2", 1, IN_START },
	{ "coin2", 1, IN_COIN },
};
typedef struct { int frame, len; const button_t *b; } script_ev_t;
static script_ev_t script[512];
static int nscript;
static bool scripted;

static void load_script(void)
{
	FILE *f = fopen("game:\\ki_script.txt", "rb");
	if (!f) return;
	static char text[16384];
	size_t n = fread(text, 1, sizeof text - 1, f);
	fclose(f);
	text[n] = 0;
	scripted = true;
	for (char *t = strtok(text, ",\r\n "); t && nscript < 512; t = strtok(NULL, ",\r\n ")) {
		int frame, len;
		char name[16];
		if (sscanf(t, "%d:%15[^:]:%d", &frame, name, &len) != 3) continue;
		for (size_t i = 0; i < sizeof script_buttons / sizeof script_buttons[0]; i++)
			if (!strcmp(name, script_buttons[i].name)) script[nscript++] = (script_ev_t){ frame, len, &script_buttons[i] };
	}
	xsdk_log_write("ki360: script with %d events", nscript);
}

static void apply_script(int frame)
{
	uint32_t v[2] = { 0, 0 };
	for (int i = 0; i < nscript; i++)
		if (frame >= script[i].frame && frame < script[i].frame + script[i].len) v[script[i].b->port] |= script[i].b->bit;
	hw.p1 = ~v[0];
	hw.p2 = ~v[1];
}

// ---- sound: DCS's output through a ring to a thread feeding the kernel at 48 kHz ----
#define AUDIO_RING 32768u
static int16_t audio_ring[AUDIO_RING];
static volatile uint32_t audio_w, audio_r;
static volatile float audio_rate = 31250.0f;
static volatile bool audio_stop;
static uint32_t audio_underruns;

static uint32_t audio_thread(void *unused)
{
	(void)unused;
	double pos = 0.0;
	float last = 0.0f, next = 0.0f;
	const uint32_t target = 1536;
	for (;;) {
		float *frame;
		NTSTATUS st = xsdk_audio_next_frame(1000, &frame);
		if (audio_stop) return 0;
		if (st == (NTSTATUS)0xC00000B5L) continue;
		if (!NT_SUCCESS(st)) return 1;
		memset(frame, 0, XSDK_AUDIO_FRAME_FLOATS * sizeof(float));
		uint32_t fill = audio_w - audio_r;
		// Keeps the ring near its target by nudging the rate: the screen's 60 Hz isn't the arcade's 58.96.
		double adj = 1.0 + ((double)fill - (double)target) / (double)target * 0.02;
		if (adj < 0.97) adj = 0.97;
		if (adj > 1.03) adj = 1.03;
		const double step = (double)audio_rate / XSDK_AUDIO_RATE_HZ * adj;
		for (int i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
			pos += step;
			while (pos >= 1.0) {
				pos -= 1.0;
				last = next;
				if (audio_w != audio_r) {
					next = audio_ring[audio_r % AUDIO_RING] / 32768.0f;
					__asm__ volatile("lwsync");
					audio_r = audio_r + 1;
				} else audio_underruns++;
			}
			const float s = last + (next - last) * (float)pos;
			frame[XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES + i] = s;
			frame[XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES + i] = s;
		}
		xsdk_audio_queue_frame();
	}
}

static void feed_audio(void)
{
	static int16_t tmp[8192];
	audio_rate = (float)sound_rate_now();
	int n = sound_fetch(tmp, 8192);
	for (int i = 0; i < n; i++) {
		if (audio_w - audio_r >= AUDIO_RING) break;
		audio_ring[audio_w % AUDIO_RING] = tmp[i];
		__asm__ volatile("lwsync");
		audio_w = audio_w + 1;
	}
}

// ---- the picture ----
enum { SCREEN_TEXTURES = 3 };
static XsdkTexture screen_tex[SCREEN_TEXTURES];
static XsdkSamplerState sampler_near, sampler_soft;
static XsdkShader vs, ps, ps_cubic;
static volatile uint32_t *quad;
static uint32_t present_w, present_h;
static bool have_screen, wide;
// The picture's filter, LB + Back: whole pixels, bilinear, Catmull-Rom.
enum { FILTER_NEAREST, FILTER_SOFT, FILTER_CUBIC, FILTERS };
static int filter;
static XsdkTexture offscreen;
static bool have_offscreen;
enum { QUAD_FLOATS = 4, QUAD_VERTS = 4 };

static const XsdkVertexElement quad_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8 },
};

static bool video_open(void)
{
	NTSTATUS st = xsdk_gpu_open();
	if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: xsdk_gpu_open failed: 0x%08X", (unsigned)st); return false; }
	st = xsdk_present_open(XSDK_DISPLAY_720P, 3, 1, &present_w, &present_h);
	const bool display = NT_SUCCESS(st);
	if (!display) {
		xsdk_log_write("ki360: no display (0x%08X): Xenia, drawing into a texture instead", (unsigned)st);
		present_w = 1280;
		present_h = 720;
		st = xsdk_texture_create(&offscreen, XSDK_FORMAT_A8R8G8B8, present_w, present_h, 1, true);
		if (!NT_SUCCESS(st)) return false;
		xsdk_texture_base_at_corner(&offscreen);
		have_offscreen = true;
	}
	st = xsdk_shader_load(&vs, blit_vert.container, blit_vert.container_bytes);
	if (NT_SUCCESS(st)) st = xsdk_shader_load(&ps, blit_frag.container, blit_frag.container_bytes);
	if (NT_SUCCESS(st)) st = xsdk_shader_load(&ps_cubic, blit_cubic_frag.container, blit_cubic_frag.container_bytes);
	if (NT_SUCCESS(st))
		st = xsdk_shader_set_vertex_layout(&vs, quad_layout, 2, (const uint32_t[]){ QUAD_FLOATS * 4 });
	if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: shaders failed: 0x%08X", (unsigned)st); return false; }
	for (int i = 0; i < SCREEN_TEXTURES; i++) {
		st = xsdk_texture_create(&screen_tex[i], XSDK_FORMAT_A1R5G5B5, 320, 240, 1, false);
		if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: texture failed: 0x%08X", (unsigned)st); return false; }
		// The game's words have blue at the top: blue and red swapped, alpha always 1.
		const uint32_t channels[4] = { XSDK_CHANNEL_BLUE, XSDK_CHANNEL_GREEN, XSDK_CHANNEL_RED, XSDK_CHANNEL_ONE };
		xsdk_texture_swizzle(&screen_tex[i], channels);
	}
	XsdkSampler s = { .mag_filter = XSDK_FILTER_POINT, .min_filter = XSDK_FILTER_POINT, .mip_filter = XSDK_FILTER_POINT,
		.address_u = XSDK_ADDRESS_CLAMP, .address_v = XSDK_ADDRESS_CLAMP };
	xsdk_texture_sampler_state(&sampler_near, &s);
	s.mag_filter = s.min_filter = XSDK_FILTER_LINEAR;
	xsdk_texture_sampler_state(&sampler_soft, &s);
	quad = xsdk_gpu_alloc(2 * QUAD_FLOATS * QUAD_VERTS * 4);
	if (!quad) return false;
	// 320x240 three times over is 960x720: whole pixels, centred, black at the sides.
	const float x = 960.0f / (float)present_w;
	// The second: the whole screen, stretched to 16:9.
	const float verts[2 * QUAD_VERTS][QUAD_FLOATS] = {
		{ -x, 1.0f, 0.0f, 0.0f }, { x, 1.0f, 1.0f, 0.0f }, { -x, -1.0f, 0.0f, 1.0f }, { x, -1.0f, 1.0f, 1.0f },
		{ -1.0f, 1.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 0.0f }, { -1.0f, -1.0f, 0.0f, 1.0f }, { 1.0f, -1.0f, 1.0f, 1.0f },
	};
	uint32_t words[2 * QUAD_FLOATS * QUAD_VERTS];
	memcpy(words, verts, sizeof verts);
	for (int i = 0; i < 2 * QUAD_FLOATS * QUAD_VERTS; i++) quad[i] = words[i];
	xsdk_gpu_invalidate(xsdk_gpu_address(quad), 2 * QUAD_FLOATS * QUAD_VERTS * 4);
	st = xsdk_text_open();
	if (!NT_SUCCESS(st)) xsdk_log_write("ki360: text failed: 0x%08X", (unsigned)st);
	have_screen = true;
	return display;
}

// BGR555 words in the guest's byte order, in RAM, straight into the texture in the CPU's order, two at a time: write-combined
// memory takes 32-bit stores far faster than a copy.
static void convert_frame(XsdkTexture *tex)
{
	const uint32_t *src = (const uint32_t *)video_base();
	for (int y = 0; y < 240; y++) {
		volatile uint32_t *dst = tex->texels + (uint32_t)y * tex->pitch / 2;
		for (int x = 0; x < 160; x++) {
			if (!(x & 7)) __builtin_prefetch(src + x + 32);
			const uint32_t w = src[x];
			dst[x] = (w & 0x00ff00ffu) << 8 | (w >> 8 & 0x00ff00ffu);
		}
		src += 160;
	}
	__asm__ volatile("sync");
}

static void draw_text_frame(const char *text, uint32_t argb, int x, int y, uint32_t scale)
{
	if (have_screen) xsdk_text_draw(x, y, scale, argb, text);
}

static void show_frame(uint32_t frame, const char *osd, uint64_t *upload_ticks)
{
	uint32_t address = offscreen.address;
	if (!have_offscreen) {
		NTSTATUS st = xsdk_present_begin(&address, 5000);
		if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: present failed: 0x%08X", (unsigned)st); return; }
	}
	const uint64_t t0 = ticks();
	XsdkTexture *tex = &screen_tex[frame % SCREEN_TEXTURES];
	// One draw a frame reads the last one's: this texture is two frames old, so no wait, whose sleep cost 2 ms a frame on the
	// console. Xenia has no present to pace it.
	if (have_offscreen) xsdk_gpu_wait(xsdk_gpu_fence(), 100);
	convert_frame(tex);
	xsdk_gpu_invalidate(tex->address, tex->size_bytes);
	*upload_ticks += ticks() - t0;
	xsdk_gpu_set_target(present_w, present_h);
	xsdk_gpu_set_shaders(&vs, filter == FILTER_CUBIC ? &ps_cubic : &ps);
	xsdk_built_shader_set_literals(&blit_vert);
	xsdk_built_shader_set_literals(filter == FILTER_CUBIC ? &blit_cubic_frag : &blit_frag);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(quad) + (wide ? QUAD_FLOATS * QUAD_VERTS * 4 : 0), QUAD_FLOATS * QUAD_VERTS * 4);
	xsdk_gpu_set_texture(filter == FILTER_CUBIC ? BLIT_CUBIC_FRAG_SAMPLER_0_0 : BLIT_FRAG_SAMPLER_0_0, tex,
		filter == FILTER_NEAREST ? &sampler_near : &sampler_soft);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTS);
	if (osd && *osd) draw_text_frame(osd, 0xffffff00, 170, 40, 1);
	xsdk_gpu_resolve(address, present_w, present_h, 0xff000000);
	if (!have_offscreen) xsdk_present_end();
}

static void show_message(const char *text)
{
	if (!have_screen) return;
	uint32_t address = offscreen.address;
	if (!have_offscreen && !NT_SUCCESS(xsdk_present_begin(&address, 5000))) return;
	xsdk_gpu_set_target(present_w, present_h);
	xsdk_text_draw(100, 80, 2, 0xffffffff, text);
	xsdk_gpu_resolve(address, present_w, present_h, 0xff101018);
	if (!have_offscreen) xsdk_present_end();
}

// ---- the machine ----
static int sound_acc, slice_cycles = 256;
uint64_t dsp_ticks;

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

// PPM of the guest's frame, for tests without a display.
static void dump_frame(int frame)
{
	char path[64];
	snprintf(path, sizeof path, "cache:\\ki_frame_%d.ppm", frame);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n320 240\n255\n");
	const uint16_t *src = video_base();
	static uint8_t row[960];
	for (int y = 0; y < 240; y++) {
		for (int x = 0; x < 320; x++) {
			uint32_t p = le16(src[y * 320 + x]);
			row[x * 3] = (uint8_t)((p & 31) << 3);
			row[x * 3 + 1] = (uint8_t)(((p >> 5) & 31) << 3);
			row[x * 3 + 2] = (uint8_t)(((p >> 10) & 31) << 3);
		}
		fwrite(row, 1, 960, f);
	}
	fclose(f);
}

// What the GPU drew, for tests without a display.
static void dump_gpu_frame(int frame)
{
	xsdk_gpu_wait(xsdk_gpu_fence(), 2000);
	char path[64];
	snprintf(path, sizeof path, "cache:\\ki_gpu_%d.ppm", frame);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%u %u\n255\n", (unsigned)present_w, (unsigned)present_h);
	static uint32_t row[1280];
	static uint8_t out[1280 * 3];
	for (uint32_t y = 0; y < present_h; y++) {
		xsdk_texture_download_rows(&offscreen, 0, y, 1, row, sizeof row);
		for (uint32_t x = 0; x < present_w; x++) {
			const uint32_t p = __builtin_bswap32(row[x]);
			out[x * 3] = (uint8_t)(p >> 16);
			out[x * 3 + 1] = (uint8_t)(p >> 8);
			out[x * 3 + 2] = (uint8_t)p;
		}
		fwrite(out, 1, present_w * 3, f);
	}
	fclose(f);
}

// ---- choosing a game ----
// The picture menu: ki_menu.bin beside the .xex, 1280x720 of RGB bytes, from tools/make_menu.py, the player's own and never in the
// .xex. Without it, the menu in text. One texture for each choice, the chosen cabinet brighter, the other darker.
enum { MENU_W = 1280, MENU_H = 720, MENU_EDGE = 24, MENU_BRIGHT = 290, MENU_DIM = 80 };
static const struct { int x0, x1, y0, y1; } menu_cabinet[2] = { { 150, 600, 95, 680 }, { 705, 1125, 95, 680 } };

// How far inside a span, from 0 at its edge to 256 past MENU_EDGE.
static int menu_ramp(int at, int from, int to)
{
	int d = at - from < to - at ? at - from : to - at;
	if (d <= 0) return 0;
	return d >= MENU_EDGE ? 256 : d * 256 / MENU_EDGE;
}

static void menu_fill(XsdkTexture *tex, const uint8_t *rgb, int chosen)
{
	const int other = 1 - chosen;
	for (int y = 0; y < MENU_H; y++) {
		volatile uint32_t *dst = tex->texels + (uint32_t)y * tex->pitch;
		const int ry_c = menu_ramp(y, menu_cabinet[chosen].y0, menu_cabinet[chosen].y1);
		const int ry_o = menu_ramp(y, menu_cabinet[other].y0, menu_cabinet[other].y1);
		for (int x = 0; x < MENU_W; x++, rgb += 3) {
			const int c = menu_ramp(x, menu_cabinet[chosen].x0, menu_cabinet[chosen].x1) * ry_c >> 8;
			const int o = menu_ramp(x, menu_cabinet[other].x0, menu_cabinet[other].x1) * ry_o >> 8;
			const int k = 256 + ((MENU_BRIGHT - 256) * c >> 8) + ((MENU_DIM - 256) * o >> 8);
			int r = rgb[0] * k >> 8, g = rgb[1] * k >> 8, b = rgb[2] * k >> 8;
			if (r > 255) r = 255;
			if (g > 255) g = 255;
			if (b > 255) b = 255;
			dst[x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
		}
	}
	__asm__ volatile("sync");
	xsdk_gpu_invalidate(tex->address, tex->size_bytes);
}

static void menu_draw(XsdkTexture *tex)
{
	uint32_t address = offscreen.address;
	if (!have_offscreen && !NT_SUCCESS(xsdk_present_begin(&address, 5000))) return;
	xsdk_gpu_set_target(present_w, present_h);
	xsdk_gpu_set_shaders(&vs, &ps);
	xsdk_built_shader_set_literals(&blit_vert);
	xsdk_built_shader_set_literals(&blit_frag);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(quad) + QUAD_FLOATS * QUAD_VERTS * 4, QUAD_FLOATS * QUAD_VERTS * 4);
	xsdk_gpu_set_texture(BLIT_FRAG_SAMPLER_0_0, tex, &sampler_near);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTS);
	xsdk_text_draw(390, 8, 1, 0xffffffff, "Port feito por Matherzin, baseado no UltraCombo");
	xsdk_gpu_resolve(address, present_w, present_h, 0xff000000);
	if (!have_offscreen) xsdk_present_end();
}

// 0 or 1, the game chosen; -1 to leave; -2 if there's no picture to show.
static int menu_picture(void)
{
	FILE *f = fopen("game:\\ki_menu.bin", "rb");
	if (!f) return -2;
	const size_t bytes = MENU_W * MENU_H * 3;
	uint8_t *rgb = malloc(bytes);
	const bool read_ok = rgb && fread(rgb, 1, bytes, f) == bytes;
	fclose(f);
	static XsdkTexture tex[2];
	if (!read_ok || !NT_SUCCESS(xsdk_texture_create(&tex[0], XSDK_FORMAT_A8R8G8B8, MENU_W, MENU_H, 1, false)) ||
		!NT_SUCCESS(xsdk_texture_create(&tex[1], XSDK_FORMAT_A8R8G8B8, MENU_W, MENU_H, 1, false))) {
		xsdk_log_write("ki360: ki_menu.bin can't be used: it must be %u bytes", (unsigned)bytes);
		free(rgb);
		return -2;
	}
	menu_fill(&tex[0], rgb, 0);
	menu_fill(&tex[1], rgb, 1);
	free(rgb);
	const int test = flag_file("ki_menutest.txt", 0);
	int chosen = test == 2 ? 1 : 0, result = -3;
	bool released = false;
	uint32_t last_v = 0, last_b = 0;
	while (result == -3) {
		menu_draw(&tex[chosen]);
		if (test) {
			dump_gpu_frame(test);
			result = -1;
			break;
		}
		uint32_t b = 0;
		const uint32_t v = pad_bits(0, &b);
		if (!b && !v) released = true;
		if (released) {
			if ((v & IN_LEFT) && !(last_v & IN_LEFT)) chosen = 0;
			if ((v & IN_RIGHT) && !(last_v & IN_RIGHT)) chosen = 1;
			if ((b & INPUT_GAMEPAD_BACK) && (b & INPUT_GAMEPAD_START)) result = -1;
			else if ((b & INPUT_GAMEPAD_A) && !(last_b & INPUT_GAMEPAD_A)) result = chosen;
			else if ((b & INPUT_GAMEPAD_START) && !(last_b & INPUT_GAMEPAD_START)) result = chosen;
			else if ((b & INPUT_GAMEPAD_B) && !(last_b & INPUT_GAMEPAD_B)) result = -1;
		}
		last_v = v;
		last_b = b;
	}
	xsdk_gpu_wait(xsdk_gpu_fence(), 1000);
	xsdk_texture_free(&tex[0]);
	xsdk_texture_free(&tex[1]);
	return result;
}

static const game_t *choose_game(bool have[2])
{
	int forced = flag_file("ki_game.txt", 0);
	if (forced == 1 && have[0]) return &game_ki1;
	if (forced == 2 && have[1]) return &game_ki2;
	if (have[0] && !have[1]) return &game_ki1;
	if (have[1] && !have[0]) return &game_ki2;
	if (!have_screen) return &game_ki2;
	const int picked = menu_picture();
	if (picked == 0) return &game_ki1;
	if (picked == 1) return &game_ki2;
	if (picked == -1) return NULL;
	bool released = false;
	for (;;) {
		show_message("Killer Instinct no Xbox 360\n"
			"Port feito por Matherzin, baseado no UltraCombo\n\n"
			"A  Killer Instinct\n"
			"X  Killer Instinct 2\n\n"
			"Back + Start: sair");
		uint32_t b = 0;
		pad_bits(0, &b);
		if (!b) released = true;
		if (!released) continue;
		if (b & INPUT_GAMEPAD_A) return &game_ki1;
		if (b & INPUT_GAMEPAD_X) return &game_ki2;
		if ((b & INPUT_GAMEPAD_BACK) && (b & INPUT_GAMEPAD_START)) return NULL;
	}
}

static uint8_t rom_buf[ROM_SIZE];

// The disk's reading and unpacking on a core of its own.
static volatile bool ide_stop;
static uint32_t ide_thread(void *unused)
{
	(void)unused;
	ide_thread_run(&ide_stop);
	return 0;
}

// The sound board on a core of its own.
static volatile bool dsp_stop;
static uint32_t dsp_thread(void *unused)
{
	(void)unused;
	sound_thread_run(&dsp_stop);
	return 0;
}

int main(void)
{
	xsdk_log_write("ki360: Killer Instinct no Xbox 360. Port feito por Matherzin, baseado no UltraCombo (MIT)");
	xsdk_thread_move(2);
	bool screen = video_open();

	// What's there?
	bool have[2] = { false, false };
	const game_t *const games[2] = { &game_ki1, &game_ki2 };
	static char disk[2][128];
	static int version[2] = { -1, -1 };
	for (int i = 0; i < 2; i++) {
		open_zip(games[i]);
		version[i] = found_version(games[i], rom_buf);
		const char *d = find_disk(games[i], disk[i], sizeof disk[i]);
		have[i] = version[i] >= 0 && d;
		xsdk_log_write("ki360: %s: boot ROM %s, disk %s", games[i]->title, version[i] >= 0 ? games[i]->versions[version[i]].label : "not found", d ? d : "not found");
	}
	if (!have[0] && !have[1]) {
		xsdk_log_write("ki360: no game found");
		for (;;) {
			show_message("Nenhum jogo encontrado nesta pasta.\n\n"
				"Coloque aqui, dos seus proprios arquivos do MAME:\n"
				"  kinst.zip  e  kinst\\kinst.chd   (Killer Instinct)\n"
				"  kinst2.zip e  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
				"Veja o LEIA-ME.  Back + Start: sair");
			uint32_t b = 0;
			pad_bits(0, &b);
			if (!screen || ((b & INPUT_GAMEPAD_BACK) && (b & INPUT_GAMEPAD_START))) return 1;
		}
	}
	const game_t *g = choose_game(have);
	if (!g) return 0;
	const int gi = g == &game_ki1 ? 0 : 1;
	game_select(g);
	open_zip(g);
	if (found_version(g, rom_buf) < 0) return 1;
	memcpy(rom, rom_buf, ROM_SIZE);
	const bool nosave = flag_file("ki_nosave.txt", 0) != 0;
	static char settings[64];
	snprintf(settings, sizeof settings, "game:\\%s.settings", g->id);
	xsdk_log_write("ki360: %s, version %s, disk %s", g->title, g->versions[version[gi]].label, disk[gi]);
	if (!ide_open(disk[gi], nosave ? NULL : settings, g->cyls, g->heads, g->secs, g->serial_offset)) {
		show_message("O disco do jogo nao pode ser lido. Veja o LEIA-ME.");
		xsdk_log_write("ki360: the disk can't be opened");
		return 1;
	}
	if (ide_chd_sha1() && strcmp(ide_chd_sha1(), g->chd_sha1)) xsdk_log_write("ki360: this CHD isn't MAME's (%s)", ide_chd_sha1());
	if (!sound_init("")) xsdk_log_write("ki360: sound ROMs missing, no sound");
	zip_close();
	hw.dsw = (uint32_t)flag_file("ki_dsw.txt", (int)0xfffff1ff);     // blood high, demo sounds, finishing moves, free play

	// Xenia won't let a title write its executable pages: the interpreter there. tests/ runs the translator under qemu.
	const int use_jit = screen && flag_file("ki_interp.txt", 0) == 0;
	jit_verify = flag_file("ki_verify.txt", 0) != 0;
	jit_chain = screen && flag_file("ki_nochain.txt", 0) == 0;
	jit_bulk = flag_file("ki_nobulk.txt", 0) == 0;
	if (use_jit) jit_init();
	slice_cycles = use_jit && !jit_verify && flag_file("ki_slice256.txt", 0) == 0 ? 1024 : 256;
	cpu_reset();
	rec_init();
	load_script();

	const int hash_stop = flag_file("ki_hash.txt", 0);
	const int dump_every = flag_file("ki_dump.txt", 0);
	const int stop_at = flag_file("ki_stop.txt", 0);
	const int ram_at = flag_file("ki_ramat.txt", 0);

	filter = flag_file("ki_filter.txt", FILTER_NEAREST) % FILTERS;
	wide = flag_file("ki_wide.txt", 0) != 0;
	HANDLE dsp_h = 0;
	if (flag_file("ki_dspsync.txt", 0) == 0) {
		sound_async = true;
		if (!NT_SUCCESS(xsdk_thread_create_on(&dsp_h, 0, dsp_thread, NULL, 4))) sound_async = false;
	}
	xsdk_log_write("ki360: sound board %s", sound_async ? "on its own core" : "on the game's thread");
	HANDLE ide_h = 0;
	if (flag_file("ki_idesync.txt", 0) == 0 && ide_async_begin() &&
		!NT_SUCCESS(xsdk_thread_create_on(&ide_h, 0, ide_thread, NULL, 1))) ide_async_end();
	xsdk_log_write("ki360: disk %s, blocks of %u bytes, copies of the data port %s", ide_is_async() ? "on its own core" : "on the game's thread",
		(unsigned)ide_block_size(), jit_bulk ? "on" : "off");
	HANDLE audio_h = 0;
	if (NT_SUCCESS(xsdk_audio_open(0))) xsdk_thread_create_on(&audio_h, 0, audio_thread, NULL, 5);

	uint32_t frame = 0;
	uint64_t run_t = 0, upload_t = 0, audio_t = 0, last_report = ticks(), flush_t = 0, show_t = 0, dsp_last = 0, disk_last = 0, run_longest = 0;
	uint32_t credit_frames = 480, exit_hold = 0, last_b = 0;
	jit_stats_t last = jit_stats;
	for (;;) {
		frame++;
		if (scripted) apply_script((int)frame);
		else {
			uint32_t b0, b1;
			const uint32_t p0 = pad_bits(0, &b0), p1 = pad_bits(1, &b1);
			hw.p1 = ~p0;
			hw.p2 = ~p1;
			if ((b0 & INPUT_GAMEPAD_BACK) && (b0 & INPUT_GAMEPAD_START)) {
				hw.p1 = 0xffffffffu;
				if (++exit_hold > 60) break;
			} else exit_hold = 0;
			// Left shoulder + Back goes through the filters, + Start through 4:3 and 16:9; a press, not a hold, unseen by the game.
			if (b0 & INPUT_GAMEPAD_LEFT_SHOULDER) {
				if ((b0 & INPUT_GAMEPAD_BACK) && !(last_b & INPUT_GAMEPAD_BACK)) filter = (filter + 1) % FILTERS;
				if ((b0 & INPUT_GAMEPAD_START) && !(last_b & INPUT_GAMEPAD_START)) wide = !wide;
				hw.p1 |= IN_COIN | IN_START;
			}
			last_b = b0;
		}
		const uint64_t t0 = ticks();
		run_frame();
		const uint64_t run_now = ticks() - t0;
		run_t += run_now;
		if (run_now > run_longest) run_longest = run_now;
		const uint64_t t1 = ticks();
		feed_audio();
		audio_t += ticks() - t1;
		const uint64_t t2 = ticks();
		if (have_screen) show_frame(frame, credit_frames ? "Port feito por Matherzin, baseado no UltraCombo" : NULL, &upload_t);
		show_t += ticks() - t2;
		if (credit_frames) credit_frames--;
		if (dump_every && frame % (uint32_t)dump_every == 0) {
			dump_frame((int)frame);
			if (have_offscreen) dump_gpu_frame((int)frame);
		}
		if (hash_stop && frame % 20 == 0) {
			extern uint64_t ki_audio_hash;
			xsdk_log_write("ki360 hash %u: %016llx audio %016llx cycles %llu pc %08x", (unsigned)frame, (unsigned long long)ki_hash(),
				(unsigned long long)ki_audio_hash, (unsigned long long)cpu.cycles, (unsigned)cpu.pc);
			if ((int)frame == ram_at) {
				FILE *o = fopen("cache:\ki_ram.bin", "wb");
				if (o) { fwrite(ram, 1, RAM_SIZE, o); fclose(o); }
			}
		}
		if ((frame % 600) == 0) {
			const uint64_t now = ticks();
			const double wall_ms = (double)(now - last_report) / TICKS_MS;
			XsdkPresentStats ps_st;
			memset(&ps_st, 0, sizeof ps_st);
			if (screen) xsdk_present_stats(&ps_st);
			xsdk_log_write("ki360: frame %u: %.1f fps, emulation %.2f ms, sound %.2f ms, picture %.2f ms, drawing and waiting for the screen %.2f ms a frame, sound board's core %.2f ms a frame, missed %u, audio underruns %u",
				(unsigned)frame, 600000.0 / wall_ms, (double)run_t / TICKS_MS / 600, (double)audio_t / TICKS_MS / 600,
				(double)upload_t / TICKS_MS / 600, (double)(show_t - upload_t) / TICKS_MS / 600, (double)(sound_busy - dsp_last) / TICKS_MS / 600,
				(unsigned)ps_st.missed, (unsigned)audio_underruns);
			dsp_last = sound_busy;
			show_t = 0;
			xsdk_log_write("ki360: longest emulation of a frame %.2f ms, waiting for the disk %.2f ms a frame, disk words copied %llu",
				(double)run_longest / TICKS_MS, (double)(ide_wait_ticks - disk_last) / TICKS_MS / 600, (unsigned long long)jit_stats.disk_words);
			disk_last = ide_wait_ticks;
			run_longest = 0;
			xsdk_log_write("ki360: jit blocks %llu, %llu KB, flushes %llu, enters %llu, slow loads %llu, slow stores %llu, interpreted ops %llu (%.0f, %.0f, %.0f a frame)",
				(unsigned long long)jit_stats.blocks, (unsigned long long)(jit_stats.code_bytes >> 10), (unsigned long long)jit_stats.flushes,
				(unsigned long long)jit_stats.enters, (unsigned long long)jit_stats.slow_loads, (unsigned long long)jit_stats.slow_stores,
				(unsigned long long)jit_stats.ops, (double)(jit_stats.slow_loads - last.slow_loads) / 600,
				(double)(jit_stats.slow_stores - last.slow_stores) / 600, (double)(jit_stats.ops - last.ops) / 600);
			if (jit_verify)
				xsdk_log_write("ki360: verifier: %llu blocks compared, %llu skipped, %llu mismatches", (unsigned long long)jit_stats.verified,
					(unsigned long long)jit_stats.skipped, (unsigned long long)jit_stats.mismatches);
			char ops[256] = "";
			int n = 0;
			for (int i = 0; i < 64; i++) {
				if (jit_stats.op_count[i] - last.op_count[i] > 600 && n < 200)
					n += snprintf(ops + n, sizeof ops - (size_t)n, " %02x:%llu", i, (unsigned long long)((jit_stats.op_count[i] - last.op_count[i]) / 600));
			}
			if (n) xsdk_log_write("ki360: interpreted by opcode, a frame:%s", ops);
			last = jit_stats;
			last_report = now;
			run_t = upload_t = audio_t = 0;
			if (!nosave) ide_flush();
		}
		if ((hash_stop && (int)frame >= hash_stop) || (stop_at && (int)frame >= stop_at)) break;
	}
	(void)flush_t;
	if (!nosave) ide_flush();
	audio_stop = true;
	dsp_stop = true;
	ide_stop = true;
	xsdk_log_write("ki360: leaving at frame %u", (unsigned)frame);
	return 0;
}
