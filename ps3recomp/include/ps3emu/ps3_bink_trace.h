#ifndef PS3EMU_PS3_BINK_TRACE_H
#define PS3EMU_PS3_BINK_TRACE_H

#include "ps3_ftrace.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t addresses; /* completion EA in the low word, read cursor EA in the high word */
    uint32_t sequence;
    uint32_t enabled;
} ps3_bink_watch;

PS3_FT_SHARED ps3_bink_watch g_ps3_bink_watch = {0};

static inline int ps3_bink_trace_enabled(void)
{
    uint32_t enabled = __atomic_load_n(&g_ps3_bink_watch.enabled, __ATOMIC_RELAXED);
    if (!enabled) {
        const char* flag = getenv("BEN10_BINK_TRACE");
        enabled = (flag && flag[0] == '1' && flag[1] == '\0') ? 2u : 1u;
        __atomic_store_n(&g_ps3_bink_watch.enabled, enabled, __ATOMIC_RELAXED);
    }
    return enabled == 2;
}

static inline uint32_t ps3_bink_trace_next(void)
{
    return __atomic_add_fetch(&g_ps3_bink_watch.sequence, 1u, __ATOMIC_RELAXED);
}

static inline unsigned ps3_bink_trace_host_thread(void)
{
#ifdef _WIN32
    return (unsigned)GetCurrentThreadId();
#else
    return 0;
#endif
}

/* Trace a full word only when it lies inside this committed DMA. Read the
 * authored bytes from local store so a later guest write cannot change them. */
static inline void ps3_bink_trace_put(uint32_t ea, uint32_t size, const uint8_t* source,
                                     uint32_t pc, uint32_t lr, uint32_t cmd, uint32_t tag)
{
    const uint64_t watch = __atomic_load_n(&g_ps3_bink_watch.addresses, __ATOMIC_ACQUIRE);
    if (!watch || size < 4)
        return;
    for (unsigned slot = 0; slot < 2; ++slot) {
        const uint32_t address = (uint32_t)(watch >> (slot * 32));
        if (address < ea || address - ea > size - 4)
            continue;
        const uint8_t* value = source + (address - ea);
        const uint32_t word = ((uint32_t)value[0] << 24) | ((uint32_t)value[1] << 16) |
                              ((uint32_t)value[2] << 8) | value[3];
        const uint32_t seq = ps3_bink_trace_next();
        if (seq <= 8192)
            fprintf(stderr, "[bink-progress] seq=%u tick_us=%llu event=spu_write host_tid=%u "
                "pc=0x%05X lr=0x%05X cmd=0x%02X tag=%u ea=0x%08X field=%s value=%u\n",
                seq, (unsigned long long)(ps3_ft_now() / 1000u), ps3_bink_trace_host_thread(),
                pc, lr, cmd, tag, address, slot ? "cursor" : "completion", word);
    }
}

#ifdef __cplusplus
}
#endif
#endif
