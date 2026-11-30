/* Standalone test for the DMA trace filter. No guest image is needed. */
#define _POSIX_C_SOURCE 200809L
#include "ps3emu/ps3_bink_trace.h"

int main(void)
{
    const uint8_t bytes[] = {0x12, 0x34, 0x56, 0x78, 0, 0, 0, 2};
    ps3_bink_trace_put(0x1000, sizeof(bytes), bytes, 0x3050, 0x3100, 0x20, 3);
    if (g_ps3_bink_watch.sequence != 0)
        return 1;

    __atomic_store_n(&g_ps3_bink_watch.addresses, (0x1004ull << 32) | 0x1000u, __ATOMIC_RELEASE);
    ps3_bink_trace_put(0x1001, 3, bytes, 0x3050, 0x3100, 0x20, 3);
    ps3_bink_trace_put(0x0ff8, sizeof(bytes), bytes, 0x3050, 0x3100, 0x20, 3);
    if (g_ps3_bink_watch.sequence != 0)
        return 2;

    ps3_bink_trace_put(0x1000, 7, bytes, 0x3050, 0x3100, 0x20, 3);
    if (g_ps3_bink_watch.sequence != 1)
        return 3;
    ps3_bink_trace_put(0x1000, sizeof(bytes), bytes, 0x3050, 0x3100, 0x20, 3);
    if (g_ps3_bink_watch.sequence != 3)
        return 4;
    return 0;
}
