/* Exercise the real mixer across ring wraps, without starting a device/thread.
 * macOS: clang -std=gnu17 -I include -I /opt/homebrew/include
 *   libs/audio/tests/test_audio_ring.c -L /opt/homebrew/lib -lSDL2
 *   -Wl,-dead_strip -o /tmp/test_audio_ring && /tmp/test_audio_ring
 */
#include "../cellAudio.c"
#include <assert.h>

uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}

static uint64_t notify_key;
static unsigned notify_count;

uint32_t sys_event_queue_create_direct(uint64_t key, int32_t size)
{
    assert(size == 8);
    notify_key = key;
    return 5;
}

uint32_t sys_event_find_queue_by_key(uint64_t key)
{
    return key == notify_key ? 5 : 0;
}

int sys_event_queue_push_by_id(uint32_t id, uint64_t source, uint64_t data1,
                              uint64_t data2, uint64_t data3)
{
    assert(id == 5 && source == notify_key && !data1 && !data2 && !data3);
    notify_count++;
    return 0;
}

static void test_notify_queue(void)
{
    assert(cellAudioCreateNotifyEventQueue((void*)0x400, (void*)0x408) == CELL_OK);
    assert(vm_read32(0x400) == 5 && vm_read64(0x408) == notify_key);
    assert(cellAudioSetNotifyEventQueue(notify_key) == CELL_OK);
    audio_notify_event_queues();
    assert(notify_count == 1);
    assert(cellAudioRemoveNotifyEventQueue(notify_key) == CELL_OK);
    audio_notify_event_queues();
    assert(notify_count == 1);
}

static void test_silence_edges(void)
{
    for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * 2; i += 2) {
        s_mix_buffer[i] = 0.5f;
        s_mix_buffer[i + 1] = -0.25f;
    }
    audio_smooth_silence_edge(1);
    assert(s_mix_buffer[0] == 0.0f && s_mix_buffer[1] == 0.0f);
    assert(s_mix_buffer[64] == 0.5f && s_mix_buffer[65] == -0.25f);

    memset(s_mix_buffer, 0, sizeof(s_mix_buffer));
    audio_smooth_silence_edge(0);
    assert(s_mix_buffer[0] == 0.5f && s_mix_buffer[1] == -0.25f);
    assert(s_mix_buffer[64] == 0.0f && s_mix_buffer[65] == 0.0f);
    memset(s_mix_buffer, 0, sizeof(s_mix_buffer));
    audio_smooth_silence_edge(0);
    assert(s_mix_buffer[0] == 0.0f && s_mix_buffer[1] == 0.0f);
}

static void test_dma_order(void)
{
#ifdef _WIN32
    assert(_putenv_s("BEN10_AUDIO_DMA_FIFO", "1") == 0);
#else
    assert(setenv("BEN10_AUDIO_DMA_FIFO", "1", 1) == 0);
#endif
    const AudioPortSlot* port = &s_ports[0];
    const u32 base = (u32)port->port_addr;
    float mixed[AUDIO_DMA_BLOCK_SAMPLES] = {0};
    float actual[AUDIO_DMA_BLOCK_SAMPLES];
    const u32 bytes = sizeof(mixed);
    assert(cellAudioPortStop(0) == CELL_OK);
    assert(cellAudioPortStart(0) == CELL_OK);
    assert(audio_dma_take(0, actual, 1) == -1);
    assert(!cellAudioDmaPut(base + 16, vm_base + base + 16, mixed, bytes));
    const u32 slots[] = {7, 1, 7};
    for (u32 i = 0; i < sizeof(slots) / sizeof(slots[0]); ++i) {
        const u32 ea = base + slots[i] * bytes;
        mixed[0] = (float)(i + 1);
        assert(cellAudioDmaPut(ea, vm_base + ea, mixed, bytes));
    }
    for (u32 i = 0; i < 3; ++i) {
        assert(audio_dma_take(0, actual, 1) == 1);
        assert(actual[0] == (float)(i + 1));
        if (i < 2) assert(((float*)(vm_base + base + 7 * bytes))[0] == 3.0f);
    }
    assert(((float*)(vm_base + base + 7 * bytes))[0] == 0.0f);
    assert(audio_dma_take(0, actual, 1) == -1);
    for (u32 i = 0; i < AUDIO_DMA_QUEUE_BLOCKS + 2; ++i) {
        const u32 ea = base + i * bytes;
        mixed[0] = (float)i;
        assert(cellAudioDmaPut(ea, vm_base + ea, mixed, bytes));
    }
    assert(s_dma_ports[0].overflow == 2);
    assert(audio_dma_take(0, actual, 1) == 1 && actual[0] == 2.0f);
    assert(cellAudioPortStop(0) == CELL_OK);
    assert(audio_dma_take(0, actual, 1) == 0);
    assert(!cellAudioDmaPut(base, vm_base + base, mixed, bytes));
}

static void test_stretch_pitch(void)
{
    AudioStretch stretch;
    audio_stretch_reset(&stretch);
    stretch.rate = 0.55f;
    const float step = 6.283185307f * 440.0f / 48000.0f;
    unsigned supplied = 0, crossings = 0;
    float previous = 0;
    for (unsigned output = 0; output < 64; ++output) {
        while (stretch.input_frames < 1600) {
            const float sample = sinf((float)supplied++ * step);
            const unsigned frame = stretch.input_frames++;
            stretch.input[frame * 2] = sample;
            stretch.input[frame * 2 + 1] = -sample;
        }
        assert(audio_stretch_render(&stretch));
        for (unsigned i = 0; i < STRETCH_HOP; ++i) {
            const float value = stretch.output[i * 2];
            crossings += previous < 0 && value >= 0;
            assert(fabsf(value + stretch.output[i * 2 + 1]) < 1e-6f);
            assert(fabsf(value - previous) < 0.12f);
            previous = value;
        }
    }
    assert(crossings > 285 && crossings < 315);
    assert(supplied > 18000 && supplied < 20000);
}

int main(void)
{
#ifdef _WIN32
    vm_base = VirtualAlloc(NULL, (SIZE_T)VM_TOTAL_SIZE, MEM_RESERVE, PAGE_NOACCESS);
    assert(vm_base);
    assert(vm_commit(0, VM_PAGE_SIZE) == CELL_OK);
    assert(vm_commit(0x60000000u, VM_PAGE_SIZE) == CELL_OK);
#else
    vm_base = mmap(NULL, 0x100000000ULL, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(vm_base != MAP_FAILED);
#endif
    mutex_init(&s_audio_mutex);
    for (unsigned blocks = 8; blocks <= 32; blocks *= 2) {
        AudioPortSlot* port = &s_ports[0];
        memset(port, 0, sizeof(*port));
        port->in_use = port->running = 1;
        port->param.nChannel = 8;
        port->param.nBlock = blocks;
        port->param.level = 1.0f;
        port->read_idx_addr = 16;
        port->buffer = calloc(blocks * CELL_AUDIO_BLOCK_SAMPLES * 8, sizeof(float));
        assert(port->buffer);
        for (unsigned i = 1; i <= blocks * 3; ++i) {
            audio_mix_one_block();
            assert(port->read_index == i);
            assert(vm_read64(16) == i % blocks);
        }
        free(port->buffer);
    }
    memset(s_ports, 0, sizeof(s_ports));
    s_audio_initialized = 1;
    vm_write64(0x100, 8);
    vm_write64(0x108, 32);
    vm_write64(0x60000000, 0x123456789abcdef0ULL);
    for (unsigned i = 0; i < CELL_AUDIO_PORT_MAX; ++i) {
        assert(cellAudioPortOpen((void*)0x100, (void*)0x200) == CELL_OK);
        assert(vm_read32(0x200) == i);
        assert(s_ports[i].port_addr >= 0x58000000);
        assert(s_ports[i].read_idx_addr + 8 <= 0x59000000);
        if (i) assert(s_ports[i].port_addr > s_ports[i-1].read_idx_addr);
    }
    assert(vm_read64(0x60000000) == 0x123456789abcdef0ULL);
    u64 first = s_ports[0].port_addr;
    assert(cellAudioPortClose(0) == CELL_OK);
    assert(cellAudioPortOpen((void*)0x100, (void*)0x200) == CELL_OK);
    assert(s_ports[0].port_addr == first);
    assert(!s_ports[0].running);
    audio_mix_one_block();
    assert(vm_read64((u32)s_ports[0].read_idx_addr) == 0);
    assert(cellAudioPortStart(0) == CELL_OK);
    assert(cellAudioPortStart(0) == CELL_AUDIO_ERROR_PORT_ALREADY_RUN);
    s_ports[0].read_index = 35;
    s_audio_start_us = 1000000;
    assert(cellAudioGetPortBlockTag(0, 3, (void*)0x300) == CELL_OK);
    assert(vm_read64(0x300) == 35);
    assert(cellAudioGetPortTimestamp(0, 35, (void*)0x308) == CELL_OK);
    assert(vm_read64(0x308) == 1000000 + 35 * 256000000ULL / 48000);
    assert(cellAudioGetPortTimestamp(0, 36, (void*)0x308) == CELL_AUDIO_ERROR_TAG_NOT_FOUND);
    assert(cellAudioGetPortBlockTag(0, 32, (void*)0x300) == CELL_AUDIO_ERROR_PARAM);
    test_notify_queue();
    test_silence_edges();
    test_dma_order();
    test_stretch_pitch();
    vm_shutdown();
    puts("audio ring: wraps, ordered DMA playback and pitch conservation passed");
    return 0;
}
