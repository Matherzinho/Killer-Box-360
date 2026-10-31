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
print("ok")
