#ifndef PS3RECOMP_AUDIO_STRETCH_H
#define PS3RECOMP_AUDIO_STRETCH_H

#include <math.h>
#include <stdint.h>
#include <string.h>

/* Windows output remains at 48 kHz. Overlap-add adjusts the tempo of the
 * completed guest audio when the producer briefly falls behind. */
enum { STRETCH_HOP = 512, STRETCH_SEARCH = 160, STRETCH_INPUT = 2 * STRETCH_HOP + 2 * STRETCH_SEARCH + 512 };

typedef struct {
    float input[STRETCH_INPUT * 2];
    float tail[STRETCH_HOP * 2];
    float output[STRETCH_HOP * 2];
    unsigned input_frames, output_frames;
    float next, rate;
    unsigned ticks;
    unsigned starved_blocks;
    uint64_t last_submitted;
    int has_tail;
} AudioStretch;

static inline void audio_stretch_reset(AudioStretch* stretch)
{
    stretch->input_frames = stretch->output_frames = 0;
    stretch->next = 0;
    stretch->rate = 1;
    stretch->ticks = 0;
    stretch->starved_blocks = 0;
    stretch->last_submitted = 0;
    stretch->has_tail = 0;
}

static inline unsigned audio_stretch_match(const AudioStretch* stretch, unsigned first, unsigned last,
                                           unsigned expected)
{
    unsigned best = expected;
    float best_score = -2;
    float tail_power = 0;
    for (unsigned i = 0; i < STRETCH_HOP; i += 8) {
        const float l = stretch->tail[i * 2], r = stretch->tail[i * 2 + 1];
        tail_power += l * l + r * r;
    }
    if (tail_power < 1e-7f) return expected;

    for (unsigned offset = first; offset <= last; offset += 4) {
        const float* input = stretch->input + offset * 2;
        float product = 0, power = 0;
        for (unsigned i = 0; i < STRETCH_HOP; i += 8) {
            const float l = input[i * 2], r = input[i * 2 + 1];
            product += stretch->tail[i * 2] * l + stretch->tail[i * 2 + 1] * r;
            power += l * l + r * r;
        }
        const float distance = fabsf((float)offset - (float)expected);
        const float score = product / sqrtf(tail_power * power + 1e-15f) - distance * 0.00012f;
        if (score > best_score) {
            best_score = score;
            best = offset;
        }
    }
    return best;
}

static inline int audio_stretch_render(AudioStretch* stretch)
{
    const unsigned window = STRETCH_HOP * 2;
    if (stretch->input_frames < window) return 0;
    const unsigned available = stretch->input_frames - window;
    const unsigned expected = (unsigned)(stretch->next + 0.5f);
    /* Give the next completed block time to arrive instead of reusing the
     * same source window indefinitely. */
    if (expected > available) return 0;
    const unsigned first = expected > STRETCH_SEARCH ? expected - STRETCH_SEARCH : 0;
    const unsigned last = expected + STRETCH_SEARCH < available ? expected + STRETCH_SEARCH : available;
    const unsigned start = stretch->has_tail ? audio_stretch_match(stretch, first, last, expected) : expected;
    const float* input = stretch->input + start * 2;

    if (stretch->has_tail) {
        for (unsigned i = 0; i < STRETCH_HOP; ++i) {
            const float weight = (float)(i + 1) / (float)STRETCH_HOP;
            for (unsigned c = 0; c < 2; ++c) {
                const unsigned sample = i * 2 + c;
                stretch->output[sample] = stretch->tail[sample] * (1 - weight) + input[sample] * weight;
            }
        }
    } else {
        memcpy(stretch->output, input, sizeof stretch->output);
        stretch->has_tail = 1;
    }
    memcpy(stretch->tail, input + STRETCH_HOP * 2, sizeof stretch->tail);
    stretch->output_frames = STRETCH_HOP;
    stretch->next += STRETCH_HOP * stretch->rate;
    const unsigned trim = stretch->next > STRETCH_SEARCH ? (unsigned)stretch->next - STRETCH_SEARCH : 0;
    if (trim) {
        stretch->input_frames -= trim;
        stretch->next -= (float)trim;
        memmove(stretch->input, stretch->input + trim * 2, stretch->input_frames * 2 * sizeof(float));
    }
    return 1;
}

#endif
