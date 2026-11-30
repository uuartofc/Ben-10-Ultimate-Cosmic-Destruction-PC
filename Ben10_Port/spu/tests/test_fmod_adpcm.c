/* Generate ben10_fmod_blocks.inc from a local BLUS30663 EBOOT.elf with
 * Ben10_Port/spu/prepare_fmod_blocks.py. From the x64 Visual Studio shell,
 * compile this fixture with clang-cl /O2 /clang:-mavx2 and include paths
 * ps3recomp/runtime/spu, Ben10_Port/spu, and the generated include directory.
 * The fixture uses generated LS bytes and synthetic compressed audio. */

#define PS3RECOMP_SPU_INTERP_AVX2_STEP
#define BEN10_FMOD_BLOCKS
#define BEN10_FMOD_ADPCM
#include "spu_interp.c"

int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t a, int w, const uint8_t* p, uint32_t pc, uint32_t r0) {}
void spu_trace_call(uint32_t a, uint32_t b) {}
void spu_trace_dump(uint32_t at) {}
u128 spu_rdch(spu_context* c, uint32_t ch) { abort(); }
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { abort(); }
uint32_t spu_rchcnt(spu_context* c, uint32_t ch) { abort(); }

enum { INPUT = 0x1cc00, OUTPUT = 0x29000 };
static spu_context fast, slow, before;
static spu_decode_entry cache[SPU_DECODE_CACHE_SIZE];
static uint32_t seed = 13;

static uint32_t next_word(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static void prepare(spu_context* ctx, uint32_t pc, uint32_t link,
                    unsigned frames, unsigned stride, unsigned alignment)
{
    memset(ctx, 0, sizeof *ctx);
    ctx->ls = ctx->ls_store;
    ctx->image_id = -1;
    ctx->pc = pc;
    memcpy(ctx->ls + BEN10_ADPCM_STEREO, ben10_fmod_adpcm_code,
           sizeof ben10_fmod_adpcm_code);
    memcpy(ctx->ls + BEN10_ADPCM_TABLES, ben10_fmod_adpcm_tables,
           sizeof ben10_fmod_adpcm_tables);
    memcpy(ctx->ls + BEN10_ADPCM_CALLERS, ben10_fmod_adpcm_callers,
           sizeof ben10_fmod_adpcm_callers);

    uint8_t* packet = ctx->ls + INPUT + 4 * alignment;
    for (unsigned i = 0; i < 72; ++i) packet[i] = (uint8_t)next_word();
    packet[2] = (uint8_t)(next_word() % 89);
    packet[6] = pc == BEN10_ADPCM_STEREO ? (uint8_t)(next_word() % 89) : packet[6];
    memset(ctx->ls + OUTPUT, 0xA5, 256 + 16);
    for (unsigned r = 0; r < 128; ++r)
        for (unsigned lane = 0; lane < 4; ++lane) ctx->gpr[r]._u32[lane] = next_word();
    ctx->gpr[0] = spu_link(link);
    ctx->gpr[3] = spu_link(INPUT + 4 * alignment);
    ctx->gpr[4] = spu_link(OUTPUT + 2 * alignment);
    ctx->gpr[5] = spu_link(1);
    ctx->gpr[6] = spu_link(pc == BEN10_ADPCM_STEREO ? 72 : 36);
    ctx->gpr[7] = spu_link(frames);
    ctx->gpr[8] = spu_link(stride);
}

static bool compare(uint32_t link)
{
    slow = fast;
    slow.ls = slow.ls_store;
    for (unsigned i = 0; slow.pc != link && i < 30000; ++i)
        if (spu_step(&slow, cache)) return false;
    if (slow.pc != link || ben10_fmod_block(&fast, 1) != 1 || fast.pc != slow.pc ||
        fast.int_enable != slow.int_enable || fast.status != slow.status ||
        memcmp(fast.ls, slow.ls, SPU_LS_SIZE) ||
        memcmp(&fast.gpr[3], &slow.gpr[3], sizeof fast.gpr[3]) ||
        memcmp(fast.gpr, slow.gpr, 2 * sizeof fast.gpr[0]) ||
        memcmp(fast.gpr + 80, slow.gpr + 80, 48 * sizeof fast.gpr[0]))
        return false;
    return true;
}

static bool rejects_without_writes(unsigned limit)
{
    before = fast;
    return !ben10_fmod_adpcm_decode(&fast, limit) && !memcmp(&before, &fast, sizeof fast);
}

int main(void)
{
    static const struct { uint32_t pc, link; } cases[] = {
        {BEN10_ADPCM_MONO, 0x13808}, {BEN10_ADPCM_MONO, 0x13b00},
        {BEN10_ADPCM_MONO, 0x13bac}, {BEN10_ADPCM_MONO, 0x13c1c},
        {BEN10_ADPCM_STEREO, 0x13be4}, {BEN10_ADPCM_STEREO, 0x13c54},
    };
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
        for (unsigned frames = 1; frames <= 64; ++frames) {
            for (unsigned alignment = 0; alignment < 4; ++alignment) {
                prepare(&fast, cases[c].pc, cases[c].link, frames, 1 + alignment % 2,
                        alignment);
                if (!compare(cases[c].link)) {
                    fprintf(stderr, "ADPCM mismatch pc=%#x link=%#x frames=%u offset=%u\n",
                            cases[c].pc, cases[c].link, frames, alignment);
                    return 1;
                }
            }
        }
    }

    prepare(&fast, BEN10_ADPCM_MONO, 0x13808, 64, 1, 0);
    if (!rejects_without_writes(0)) return 2;
    const uint32_t guards[] = {BEN10_ADPCM_MONO, BEN10_ADPCM_TABLES, BEN10_ADPCM_CALLERS};
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; ++i) {
        fast.ls[guards[i]] ^= 1;
        if (!rejects_without_writes(1)) return 3;
        fast.ls[guards[i]] ^= 1;
    }
    const uint32_t outputs[] = {INPUT + 4, SPU_LS_SIZE - 2, BEN10_ADPCM_CALLERS};
    for (unsigned i = 0; i < sizeof outputs / sizeof outputs[0]; ++i) {
        fast.gpr[4] = spu_link(outputs[i]);
        if (!rejects_without_writes(1)) return 4;
    }
    fast.gpr[4] = spu_link(OUTPUT);
    fast.gpr[3] = spu_link(INPUT + 2);
    if (!rejects_without_writes(1)) return 5;
    fast.gpr[3] = spu_link(INPUT);
    fast.gpr[0] = spu_link(0x13be4);
    if (!rejects_without_writes(1)) return 6;
    fast.gpr[0] = spu_link(0x13808);
    fast.ls[INPUT + 2] = 89;
    if (!rejects_without_writes(1)) return 7;
    fast.ls[INPUT + 2] = 88;
    const int32_t cancelled = 1;
    fast.interp_stop_requested = &cancelled;
    if (!rejects_without_writes(1)) return 8;
    fast.interp_stop_requested = NULL;
    fast.int_enable = 1;
    if (!rejects_without_writes(1)) return 9;
    puts("1536 ADPCM cases and fallback guards passed");
    return 0;
}
