#ifndef BEN10_FMOD_ADPCM_H
#define BEN10_FMOD_ADPCM_H

#include <stdbool.h>

/* Included after the verified LS code and tables in ben10_fmod_blocks.inc. */
enum {
    BEN10_ADPCM_STEREO = 0x15068,
    BEN10_ADPCM_MONO = 0x15680,
    BEN10_ADPCM_CALLERS = 0x13310,
    BEN10_ADPCM_TABLES = 0x181c0,
    BEN10_ADPCM_BLOCK_FRAMES = 64,
    BEN10_ADPCM_CHANNEL_BYTES = 36,
};

static inline bool ben10_adpcm_overlaps(uint32_t a, uint32_t a_size,
                                       uint32_t b, uint32_t b_size)
{
    return a < b + b_size && b < a + a_size;
}

static inline int ben10_adpcm_clamp(int value, int min, int max)
{
    if (value < min) return min;
    return value > max ? max : value;
}

static void ben10_adpcm_decode_channel(const uint8_t* source, uint8_t* destination,
                                      unsigned frames, unsigned stride,
                                      bool stereo, unsigned channel)
{
    static const int index_delta[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    const uint8_t* header = source + channel * 4;
    int sample = header[0] + 256 * header[1];
    if (sample >= 32768) sample -= 65536;
    int index = header[2];

    /* The first frame is the predictor. Nibbles are decoded low first.
     * Stereo payloads alternate four bytes of left and right channel data. */
    for (unsigned frame = 0; frame < frames; ++frame) {
        if (frame) {
            const unsigned code = frame - 1;
            unsigned byte = 4 + (code >> 1);
            if (stereo) byte = 8 + (code & ~7u) + channel * 4 + ((code >> 1) & 3u);
            const unsigned nibble = (source[byte] >> ((code & 1u) * 4)) & 15u;
            const uint8_t* step_bytes = ben10_fmod_adpcm_tables + 2 * index;
            const int step = 256 * step_bytes[0] + step_bytes[1];
            int diff = step >> 3;
            if (nibble & 1u) diff += step >> 2;
            if (nibble & 2u) diff += step >> 1;
            if (nibble & 4u) diff += step;
            sample = ben10_adpcm_clamp(sample + ((nibble & 8u) ? -diff : diff),
                                       -32768, 32767);
            index = ben10_adpcm_clamp(index + index_delta[nibble & 7u], 0, 88);
        }
        const uint16_t word = (uint16_t)sample;
        destination[frame * stride] = (uint8_t)(word >> 8);
        destination[frame * stride + 1] = (uint8_t)word;
    }
}

static bool ben10_fmod_adpcm_decode(spu_context* ctx, unsigned limit)
{
    const bool stereo = ctx->pc == BEN10_ADPCM_STEREO;
    if ((!stereo && ctx->pc != BEN10_ADPCM_MONO) || !limit ||
        ctx->int_enable || ctx->irq_saved || g_spu_ls_watch_n > 0 || g_spu_smc_watch > 0)
        return false;

    /* These callers use the PCM and return status. The decoder only writes
     * caller-saved r2..r79. The caller byte guard covers subsequent control
     * flow that either overwrites those registers or returns to its caller. */
    const uint32_t link = ctx->gpr[0]._u32[0];
    switch (link) {
    case 0x13be4: case 0x13c54:
        if (!stereo) return false;
        break;
    case 0x13808: case 0x13b00: case 0x13bac: case 0x13c1c:
        if (stereo) return false;
        break;
    default:
        return false;
    }

    const uint32_t input = ctx->gpr[3]._u32[0];
    const uint32_t output = ctx->gpr[4]._u32[0];
    const uint32_t frames = ctx->gpr[7]._u32[0];
    const uint32_t stride = stereo ? 2 : ctx->gpr[8]._u32[0];
    if (ctx->gpr[5]._u32[0] != 1 || !frames || frames > BEN10_ADPCM_BLOCK_FRAMES ||
        !stride || stride > 2 || (input & 3u) || (output & 1u))
        return false;

    const uint32_t channels = stereo ? 2 : 1;
    const uint32_t input_size = BEN10_ADPCM_CHANNEL_BYTES * channels;
    const uint32_t output_size = 2 * ((frames - 1) * stride + channels);
    if (input > SPU_LS_SIZE - input_size || output > SPU_LS_SIZE - output_size ||
        ben10_adpcm_overlaps(input, input_size, output, output_size) ||
        ben10_adpcm_overlaps(output, output_size, BEN10_ADPCM_CALLERS,
                             sizeof ben10_fmod_adpcm_callers) ||
        ben10_adpcm_overlaps(output, output_size, BEN10_ADPCM_STEREO,
                             sizeof ben10_fmod_adpcm_code) ||
        ben10_adpcm_overlaps(output, output_size, BEN10_ADPCM_TABLES,
                             sizeof ben10_fmod_adpcm_tables))
        return false;

    const uint8_t* source = ctx->ls + input;
    if (source[2] > 88 || (stereo && source[6] > 88) ||
        memcmp(ctx->ls + BEN10_ADPCM_CALLERS, ben10_fmod_adpcm_callers,
               sizeof ben10_fmod_adpcm_callers) ||
        memcmp(ctx->ls + BEN10_ADPCM_STEREO, ben10_fmod_adpcm_code,
               sizeof ben10_fmod_adpcm_code) ||
        memcmp(ctx->ls + BEN10_ADPCM_TABLES, ben10_fmod_adpcm_tables,
               sizeof ben10_fmod_adpcm_tables) ||
        (ctx->interp_stop_requested &&
         __atomic_load_n(ctx->interp_stop_requested, __ATOMIC_ACQUIRE)))
        return false;

    uint8_t* destination = ctx->ls + output;
    for (unsigned channel = 0; channel < channels; ++channel)
        ben10_adpcm_decode_channel(source, destination + 2 * channel,
                                  frames, stride * 2, stereo, channel);
    ctx->gpr[3] = spu_il(0);
    ctx->pc = link;
    return true;
}
#endif
