#!/usr/bin/env python3
# ki360: the changes to UltraCombo's emulated machine: big-endian host, the console's translator, a hash independent of the
# host's byte order. All compile to what they were on a little-endian PC but for the hash report.
import sys, os
U = sys.argv[1]
def sub(f, old, new, count=1):
    p = os.path.join(U, f)
    s = open(p, encoding="utf-8", newline="").read()
    if new in s and old not in s:
        return
    if s.count(old) != count:
        raise SystemExit(f"{f}: {s.count(old)} of {old[:70]!r}")
    open(p, "w", encoding="utf-8", newline="").write(s.replace(old, new))

sub("src/mem.h", '#include "rec_abi.h"     // RAM0_SIZE, RAM2_SIZE, ROM_SIZE, RAM_SIZE, RAM_PAGES\n',
'''#include "rec_abi.h"     // RAM0_SIZE, RAM2_SIZE, ROM_SIZE, RAM_SIZE, RAM_PAGES

// ki360: guest memory keeps the guest's byte order (little-endian) on any host; these turn its values to the host's.
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
static inline uint16_t le16(uint16_t v) { return __builtin_bswap16(v); }
static inline uint32_t le32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint64_t le64(uint64_t v) { return __builtin_bswap64(v); }
#else
static inline uint16_t le16(uint16_t v) { return v; }
static inline uint32_t le32(uint32_t v) { return v; }
static inline uint64_t le64(uint64_t v) { return v; }
#endif
#define LE_ANY(v, size) ((size) == 1 ? (v) : (size) == 2 ? le16((uint16_t)(v)) : (size) == 4 ? le32((uint32_t)(v)) : le64((uint64_t)(v)))
// A hash of the machine that doesn't depend on the host's byte order, to compare hosts.
uint64_t ki_hash(void);
''')
sub("src/mem.c", 'uint8_t ram[RAM_SIZE];\n', '''__attribute__((aligned(4096))) uint8_t ram[RAM_SIZE];
''')
sub("src/mem.c", 'uint8_t rom[ROM_SIZE];\n', '''__attribute__((aligned(4096))) uint8_t rom[ROM_SIZE];
''')
sub("src/mem.c", 'const uint16_t *video_base(void)\n', '''uint64_t ki_audio_hash;
uint64_t ki_hash(void)
{
    uint64_t h = 0xcbf29ce484222325ull;
    (void)sound_rate();                  // runs the DSP's queued slices, so the output hash is up to date
    for (size_t i = 0; i < RAM_SIZE; i++) { h ^= ram[i]; h *= 0x100000001b3ull; }
    for (int i = 0; i < 32; i++) { h ^= cpu.r[i]; h *= 0x100000001b3ull; }
    h ^= cpu.hi; h *= 0x100000001b3ull;
    h ^= cpu.lo; h *= 0x100000001b3ull;
    h ^= cpu.pc; h *= 0x100000001b3ull;
    h ^= cpu.cycles; h *= 0x100000001b3ull;
    h ^= ki_audio_hash; h *= 0x100000001b3ull;
    return h;
}

const uint16_t *video_base(void)
''')
# the interpreter's memory
sub("src/cpu.c", '#include "rec.h"\n#include <math.h>\n', '''#include "rec.h"
#ifdef KI_JIT
#include "jit.h"
#endif
#include <math.h>
''')
sub("src/cpu.c", '        memcpy(w, p, sizeof w);\n', '        memcpy(w, p, sizeof w);\n        for (int i = 0; i < 5; i++) w[i] = le32(w[i]);\n')
sub("src/cpu.c", '        if (p) { type v; memcpy(&v, p, size); return v; }                   \\\n',
    '        if (p) { type v; memcpy(&v, p, size); return (type)LE_ANY(v, size); } \\\n')
sub("src/cpu.c", '            memcpy(p, &v, size); ram_touch(p); return;                      \\\n',
    '''            v = (type)LE_ANY(v, size);                                      \\
            STORE_HOOK(pa, p, v, size);                                     \\
            memcpy(p, &v, size); ram_touch(p); return;                      \\
''')
sub("src/cpu.c", '#define DEF_STORE(name, type, size)  ', '''#ifdef KI_JIT
// A store over translated code that changes it throws the translations away; the verifier logs stores.
#define STORE_HOOK(pa, p, v, size) do {                                     \\
        if (jit_logging) jit_log_store(pa, p, size);                        \\
        if (jit_is_code(pa) && memcmp(p, &v, size)) jit_code_written();     \\
    } while (0)
#else
#define STORE_HOOK(pa, p, v, size) do { } while (0)
#endif

#define DEF_STORE(name, type, size)  ''')
sub("src/cpu.c", '    uint32_t v; memcpy(&v, p, 4); return v;\n}\n', '    uint32_t v; memcpy(&v, p, 4); return le32(v);\n}\n')
sub("src/cpu.c", '''        if (!cpu.in_delay && rec_enabled) {
            rec_fn_t f = rec_lookup(cpu.pc);
''', '''#ifdef KI_JIT
        if (!cpu.in_delay && jit_enabled) {
            void *code = jit_lookup(cpu.pc);
            if (code) {
                rec_deadline = end < cpu.next_compare ? end : cpu.next_compare;
                if (jit_verify) jit_verify_run(code); else jit_enter(code);
                compare_check();
                continue;
            }
        }
#endif
        if (!cpu.in_delay && rec_enabled) {
            rec_fn_t f = rec_lookup(cpu.pc);
''')
sub("src/cpu.c", 'uint64_t cpu_run(uint64_t n)\n{\n', '''// ki360's verifier: the instructions of one translated block, plainly, with nothing checked between them.
void cpu_interp_replay(uint64_t until)
{
    bool idle = cpu_idle;
    while (cpu.cycles < until || cpu.next_delay) {
        cpu.cur_pc = cpu.pc;
        cpu.in_delay = cpu.next_delay;
        exc_raised = false;
        cpu.next_delay = false;
        uint32_t op = fetch(cpu.pc);
        if (exc_raised) break;
        cpu.pc = cpu.npc;
        cpu.npc += 4;
        exec(op);
        cpu.cycles++;
        if (exc_raised) break;
    }
    cpu_idle = idle;
}

uint64_t cpu_run(uint64_t n)
{
''')
# no 128-bit integers on this compiler's target
sub("src/cpu.c", '''    case 0x1c: { __int128 p = (__int128)(int64_t)rs * (int64_t)rt;             // DMULT
        cpu.lo = (uint64_t)p; cpu.hi = (uint64_t)(p >> 64); break; }
    case 0x1d: { unsigned __int128 p = (unsigned __int128)rs * rt;             // DMULTU
        cpu.lo = (uint64_t)p; cpu.hi = (uint64_t)(p >> 64); break; }
''', '''    case 0x1c: mul64(rs, rt, &cpu.hi, &cpu.lo);                                // DMULT
        if ((int64_t)rs < 0) cpu.hi -= rt;
        if ((int64_t)rt < 0) cpu.hi -= rs;
        break;
    case 0x1d: mul64(rs, rt, &cpu.hi, &cpu.lo); break;                         // DMULTU
''')
sub("src/cpu.c", '#define RS ((op >> 21) & 31)\n', '''static void mul64(uint64_t a, uint64_t b, uint64_t *hi, uint64_t *lo)
{
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    *lo = (mid << 32) | (uint32_t)ll;
    *hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}

#define RS ((op >> 21) & 31)
''')
sub("src/cpu.c", 'static void tlbc_flush(void) { memset(tlbc, 0, sizeof tlbc); }\n', """#ifdef KI_JIT
static void tlbc_flush(void) { memset(tlbc, 0, sizeof tlbc); jit_tlb_changed(); }
#else
static void tlbc_flush(void) { memset(tlbc, 0, sizeof tlbc); }
#endif
""")
# the disk holds the guest's bytes; the data port's values are the host's
sub("src/ide.c", '    uint16_t v = d.buf[d.buf_pos++];\n', '    uint16_t v = le16(d.buf[d.buf_pos++]);\n')
sub("src/ide.c", '    d.buf[d.buf_pos++] = v;\n', '    d.buf[d.buf_pos++] = le16(v);\n')
sub("src/ide.c", '        memcpy(d.buf, d.identify, 512);\n', '        for (int i = 0; i < 256; i++) d.buf[i] = le16(d.identify[i]);\n')
if os.path.exists(os.path.join(U, "src/ide.c")):
    s = open(os.path.join(U, "src/ide.c"), encoding="utf-8", newline="").read()
    if '"mem.h"' not in s:
        s = s.replace('#include "ide.h"\n', '#include "ide.h"\n#include "mem.h"\n', 1)
        open(os.path.join(U, "src/ide.c"), "w", encoding="utf-8", newline="").write(s)
# the sound board: its ROMs from wherever the console's front end finds them; the output hashed
sub("src/dcs.c", '''    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return false; }
    uint8_t *buf = malloc(0x80000);
    size_t n = fread(buf, 1, 0x80000, f);
    fclose(f);
''', '''#ifdef KI_XBOX
    extern bool ki_load_rom(const char *name, uint8_t *buf, size_t size);
    uint8_t *buf = malloc(0x80000);
    size_t n = ki_load_rom(name, buf, 0x80000) ? 0x80000 : 0;
    (void)dir;
#else
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return false; }
    uint8_t *buf = malloc(0x80000);
    size_t n = fread(buf, 1, 0x80000, f);
    fclose(f);
#endif
''')
sub("src/dcs.c", '''    output.ring[output.wpos++ % RING] = s;
''', '''    extern uint64_t ki_audio_hash;
    ki_audio_hash = (ki_audio_hash ^ (uint16_t)s) * 0x100000001b3ull;
    output.ring[output.wpos++ % RING] = s;
''')
# the sound board on a core of its own: the same slices in the same order, and whatever looks at the board waits for it to
# catch up, so the machine stays what it was, hash included
sub("src/dcs.c", '''    output.ring[output.wpos++ % RING] = s;
    if (output.wpos - output.rpos > RING)''', '''    output.ring[output.wpos % RING] = s;
#ifdef KI_XBOX
    __asm__ volatile("lwsync");
#endif
    output.wpos++;
    if (output.wpos - output.rpos > RING)''')
sub("src/dcs.c", '''static void catch_up(void)
{
''', '''#ifdef KI_XBOX
#define SLICE_RING (sizeof queued.cycles / sizeof *queued.cycles)
bool sound_async;
uint64_t sound_busy;
static volatile uint32_t slice_w, slice_r;
#endif

static void catch_up(void)
{
#ifdef KI_XBOX
    if (sound_async) {
        while (slice_r != slice_w) __asm__ volatile("or 31,31,31");
        __asm__ volatile("sync");
        return;
    }
#endif
''')
sub("src/dcs.c", '''    if (cycles <= 0) return;
''', '''    if (cycles <= 0) return;
#ifdef KI_XBOX
    if (sound_async) {
        const uint32_t w = slice_w;
        while (w - slice_r >= SLICE_RING) __asm__ volatile("or 31,31,31");
        queued.cycles[w % SLICE_RING] = (uint16_t)cycles;
        __asm__ volatile("lwsync");
        slice_w = w + 1;
        return;
    }
#endif
''')
sub("src/dcs.c", '''double sound_rate(void) { catch_up(); return d.rate; }
''', '''double sound_rate(void) { catch_up(); return d.rate; }

#ifdef KI_XBOX
double sound_rate_now(void) { return d.rate; }

// Runs the slices as they come, until told to stop.
void sound_thread_run(volatile bool *stop)
{
    for (;;) {
        const uint32_t r = slice_r;
        if (r == slice_w) {
            if (*stop) return;
            __asm__ volatile("or 31,31,31");
            continue;
        }
        __asm__ volatile("lwsync");
        const uint64_t t0 = __builtin_ppc_get_timebase();
        if (!d.held) adsp_run(queued.cycles[r % SLICE_RING]);
        sound_busy += __builtin_ppc_get_timebase() - t0;
        __asm__ volatile("lwsync");
        slice_r = r + 1;
    }
}
#endif
''')
sub("src/dcs.c", '''int sound_fetch(int16_t *out, int max)
{
    catch_up();
''', '''int sound_fetch(int16_t *out, int max)
{
#ifdef KI_XBOX
    if (sound_async) {
        const unsigned w = *(volatile unsigned *)&output.wpos;
        __asm__ volatile("lwsync");
        int got = 0;
        while (got < max && output.rpos != w) out[got++] = output.ring[output.rpos++ % RING];
        return got;
    }
#endif
    catch_up();
''')
sub("src/sound.h", '''int    sound_code_images(adsprec_image_t *out, int max);   // to translate; 0 without the ROMs
''', '''int    sound_code_images(adsprec_image_t *out, int max);   // to translate; 0 without the ROMs
#ifdef KI_XBOX
extern bool     sound_async;           // the board runs on another thread, in sound_thread_run
extern uint64_t sound_busy;            // timebase ticks it spent working
void   sound_thread_run(volatile bool *stop);
double sound_rate_now(void);           // the rate without waiting for the board
#endif
''')
# the disk on a core of its own: blocks read and unpacked ahead of a sequential read, the same bytes as ever. The game's thread
# only takes them, or waits for one
sub("src/ide.c", '''static const uint8_t *image_block(uint64_t blk)
{
    int slot = (int)(blk % CACHE_SLOTS);
    if (cache[slot].at == blk) return cache[slot].data;
''', '''#ifdef KI_XBOX
#define PF_SLOTS 64
#define PF_AHEAD 32
#define PF_SPIN() __asm__ volatile("or 31,31,31")
enum { PF_FREE, PF_ASKED, PF_READY };
static struct { volatile uint64_t at; volatile int state; uint8_t *data; } pf[PF_SLOTS];
static uint8_t pf_queue[128];
static volatile uint32_t pf_w, pf_r;
static uint64_t pf_last = ~0ull;
static bool ide_async;
uint64_t ide_wait_ticks;

static void fetch_block(uint64_t blk, uint8_t *b)
{
    memset(b, 0, block_bytes);                  // unreadable: zeros
    if (chd) chd_read(chd, (uint32_t)blk, b);
    else if (fseek64(raw, (long long)(blk * block_bytes), SEEK_SET) == 0 && fread(b, 1, block_bytes, raw) > 0) {}
}

static void pf_ask(uint64_t blk)
{
    const int i = (int)(blk % PF_SLOTS);
    while (pf[i].state == PF_ASKED) PF_SPIN();
    pf[i].at = blk;
    __asm__ volatile("lwsync");
    pf[i].state = PF_ASKED;
    pf_queue[pf_w % sizeof pf_queue] = (uint8_t)i;
    __asm__ volatile("lwsync");
    pf_w = pf_w + 1;
}

// The block into the cache's slot, by swapping buffers with the thread's.
static void pf_take(int slot, uint64_t blk)
{
    const int i = (int)(blk % PF_SLOTS);
    const uint64_t t0 = __builtin_ppc_get_timebase();
    if (pf[i].at != blk || pf[i].state == PF_FREE) pf_ask(blk);
    while (pf[i].state != PF_READY) PF_SPIN();
    __asm__ volatile("lwsync");
    uint8_t *b = cache[slot].data;
    cache[slot].data = pf[i].data;
    cache[slot].at = blk;
    pf[i].data = b;
    pf[i].at = ~0ull;
    pf[i].state = PF_FREE;
    ide_wait_ticks += __builtin_ppc_get_timebase() - t0;
    if (blk == pf_last + 1)
        for (uint64_t next = blk + 1; next <= blk + PF_AHEAD && next * block_bytes < d.size; next++) {
            const int k = (int)(next % PF_SLOTS);
            if (pf[k].at == next || cache[next % CACHE_SLOTS].at == next || pf[k].state == PF_ASKED) continue;
            pf_ask(next);
        }
    pf_last = blk;
}

bool ide_async_begin(void)
{
    for (int i = 0; i < PF_SLOTS; i++) {
        pf[i].at = ~0ull;
        pf[i].state = PF_FREE;
        pf[i].data = malloc(block_bytes);
        if (!pf[i].data) return false;
    }
    ide_async = true;
    return true;
}
void ide_async_end(void) { ide_async = false; }
bool ide_is_async(void) { return ide_async; }
uint32_t ide_block_size(void) { return block_bytes; }

void ide_thread_run(volatile bool *stop)
{
    for (;;) {
        const uint32_t r = pf_r;
        if (r == pf_w) {
            if (*stop) return;
            PF_SPIN();
            continue;
        }
        __asm__ volatile("lwsync");
        const int i = pf_queue[r % sizeof pf_queue];
        fetch_block(pf[i].at, pf[i].data);
        __asm__ volatile("lwsync");
        pf[i].state = PF_READY;
        pf_r = r + 1;
    }
}
#endif

static const uint8_t *image_block(uint64_t blk)
{
    int slot = (int)(blk % CACHE_SLOTS);
    if (cache[slot].at == blk) return cache[slot].data;
#ifdef KI_XBOX
    if (ide_async) { pf_take(slot, blk); return cache[slot].data; }
#endif
''')
sub("src/ide.c", '''void ide_tick(int cycles)
{
''', '''#ifdef KI_XBOX
// Words of the sector being read straight to dst, in the guest's order, as the data port would give them one by one. Up to
// max_words, but never the last of the sector or of those asked for: that one goes through the port, and does what ending does.
int ide_read_bulk(uint8_t *dst, int max_words)
{
    if (!d.reading || !(d.status & ST_DRQ)) return 0;
    int n = 256 - d.buf_pos;
    if (n > max_words) n = max_words;
    n--;
    if (n <= 0) return 0;
    memcpy(dst, &d.buf[d.buf_pos], (size_t)n * 2);
    d.buf_pos += n;
    return n;
}
#endif

void ide_tick(int cycles)
{
''')
_p = os.path.join(U, "src/ide.h")
_s = open(_p, encoding="utf-8", newline="").read()
if "ide_read_bulk" not in _s:
    open(_p, "w", encoding="utf-8", newline="").write(_s + '''
#ifdef KI_XBOX
int  ide_read_bulk(uint8_t *dst, int max_words);
bool ide_async_begin(void);            // from now on another thread reads, in ide_thread_run
void ide_async_end(void);
bool ide_is_async(void);
uint32_t ide_block_size(void);
void ide_thread_run(volatile bool *stop);
extern uint64_t ide_wait_ticks;        // timebase ticks the game's thread waited for blocks
#endif
''')
# the settings on disk are the guest's little-endian words, whatever the host
sub("src/adjust.c", '''static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); ide_dirty[(p - ide_tracked()) >> 12] = 1; }
''', '''static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
    ide_dirty[(p - ide_tracked()) >> 12] = 1;
}
''')
# the PC build reports the hash the console's is compared with
sub("src/main.c", '''            sound_acc %= 10;
            remaining -= slice;
        }
    }
}
''', '''            sound_acc %= 10;
            remaining -= slice;
        }
    }
    if (m.frame % 20 == 0 && getenv("KI_HASH")) {
        extern uint64_t ki_audio_hash;
        fprintf(stderr, "ki360 hash %llu: %016llx audio %016llx cycles %llu pc %08x\\n", (unsigned long long)m.frame, (unsigned long long)ki_hash(),
                (unsigned long long)ki_audio_hash, (unsigned long long)cpu.cycles, (unsigned)cpu.pc);
        if (getenv("KI_RAM_AT") && (int)m.frame == atoi(getenv("KI_RAM_AT"))) { FILE *o = fopen("ki_ram.bin", "wb"); fwrite(ram, 1, RAM_SIZE, o); fclose(o); }
    }
}
''')

# ki360 test 9: the whole CHD into memory, a megabyte at a time while the disk's core has nothing asked of it, so the loads
# before a fight stop waiting on the USB stick for each 4 KB hunk.
sub("src/third_party/libchdr/src/libchdr_chd.c", '''/*-------------------------------------------------
    chd_open - open a CHD file by
    filename
-------------------------------------------------*/
''', '''/* ki360: a copy of the whole file made elsewhere, from now on read in its place; the CHD frees it when closed */
CHD_EXPORT void chd_use_file_cache(chd_file *chd, uint8_t *cache, uint64_t size)
{
	if (chd->file_cache == NULL && size == chd->file_size)
		chd->file_cache = cache;
}

/*-------------------------------------------------
    chd_open - open a CHD file by
    filename
-------------------------------------------------*/
''')
sub("src/ide.c", '''        chd_error e = chd_open(path, CHD_OPEN_READ, NULL, &chd);
        if (e != CHDERR_NONE) { fprintf(stderr, "%s: %s\\n", path, chd_error_string(e)); chd = NULL; return false; }
''', '''        chd_error e = chd_open(path, CHD_OPEN_READ, NULL, &chd);
        if (e != CHDERR_NONE) { fprintf(stderr, "%s: %s\\n", path, chd_error_string(e)); chd = NULL; return false; }
#ifdef KI_XBOX
        snprintf(chd_path, sizeof chd_path, "%s", path);
#endif
''')
sub("src/ide.c", '''static bool ide_async;
uint64_t ide_wait_ticks;
''', '''static bool ide_async;
uint64_t ide_wait_ticks;
static char chd_path[4096];
void chd_use_file_cache(chd_file *chd, uint8_t *cache, uint64_t size);
bool ide_preload = true;                 // the whole CHD into memory, on the disk's core
volatile int ide_preload_state;          // 0 not begun, 1 reading, 2 all in memory, 3 not possible
volatile uint64_t ide_preload_ticks;     // timebase ticks it took
volatile uint32_t ide_preload_mb;
static struct { FILE *f; uint8_t *buf; uint64_t size, done, began; } pl;

// A megabyte more of the CHD into memory; true while there's more to read.
static bool preload_step(void)
{
    if (ide_preload_state >= 2) return false;
    if (ide_preload_state == 0) {
        ide_preload_state = 3;
        if (!chd || !ide_preload) return false;
        pl.f = fopen(chd_path, "rb");
        if (!pl.f) return false;
        fseek(pl.f, 0, SEEK_END);
        const long n = ftell(pl.f);
        fseek(pl.f, 0, SEEK_SET);
        pl.buf = n > 0 ? malloc((size_t)n) : NULL;
        if (!pl.buf) { fclose(pl.f); return false; }
        pl.size = (uint64_t)n;
        pl.done = 0;
        pl.began = __builtin_ppc_get_timebase();
        ide_preload_state = 1;
    }
    const uint64_t left = pl.size - pl.done, want = left < (1u << 20) ? left : (1u << 20);
    const size_t got = fread(pl.buf + pl.done, 1, (size_t)want, pl.f);
    pl.done += got;
    if (got == want && pl.done < pl.size) return true;
    fclose(pl.f);
    if (pl.done == pl.size) {
        chd_use_file_cache(chd, pl.buf, pl.size);     // read by this thread only, so nothing else sees the switch
        ide_preload_mb = (uint32_t)(pl.size >> 20);
        ide_preload_ticks = __builtin_ppc_get_timebase() - pl.began;
        ide_preload_state = 2;
    } else {
        free(pl.buf);
        ide_preload_state = 3;
    }
    return false;
}
''')
sub("src/ide.c", '''        const uint32_t r = pf_r;
        if (r == pf_w) {
            if (*stop) return;
            PF_SPIN();
            continue;
        }''', '''        const uint32_t r = pf_r;
        if (r == pf_w) {
            if (*stop) return;
            if (!preload_step()) PF_SPIN();
            continue;
        }''')
print("ok")
