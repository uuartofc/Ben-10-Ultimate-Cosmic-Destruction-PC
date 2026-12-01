/* Experimental Ben 10 call-profile adapter, not a generic cellSpursJq HLE.
 *
 * Export identities are verified by NID hashes. Register positions and accepted
 * constants come from this title's generated callers (E0660/E0ACC/E0B00).
 * The meanings of the last flags are not documented: only the observed profile
 * is supported, and every other combination fails explicitly. Opaque guest
 * queue/port/attribute interiors are not invented or modified.
 */
#include "ppu_context.h"
#include "spu_workload.h"
#include "ps3emu/error_codes.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#ifdef BEN10_HAS_MATRIX_AVX2
#include <windows.h>
#endif

extern "C" {
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
void ppu_register_function(uint64_t, void (*)(ppu_context*));
void ben10_matrix_job_register_all(void);
#ifdef BEN10_HAS_BINK_AOT
void ben10_bink_register_all(void);
#endif
void ben10_matrix_job_spu_func_00000000(spu_context*);
#ifdef BEN10_HAS_MATRIX_AVX2
void ben10_matrix_job_avx2_spu_func_00000000(spu_context*);
void ben10_matrix_job_avx2_register_all(void);
#endif
}

void func_000C9130(ppu_context*);
void ben10_register_ultimate_qte();

namespace {
constexpr uint64_t matrix_fingerprint = 0x9C5F04DC2D09D696ULL;
constexpr uint64_t movie_task_fingerprint = 0xEC7B4506F3710AF8ULL;
constexpr uint32_t matrix_size = 0x9EC0;
struct Attribute { uint32_t configured = 0; };
struct Queue { bool shutdown = false; uint32_t error = 0; uint64_t completed = 0; };
struct Port { uint32_t queue, buffer, next = 0; uint64_t completed = 0; };
std::map<uint32_t, Attribute> attributes;
std::map<uint32_t, Queue> queues;
std::map<uint32_t, Port> ports;
std::mutex adapter_mutex;

spu_lifted_entry_fn matrix_entry()
{
#ifdef BEN10_HAS_MATRIX_AVX2
    static const spu_lifted_entry_fn entry = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)
        ? ben10_matrix_job_avx2_spu_func_00000000 : ben10_matrix_job_spu_func_00000000;
    return entry;
#else
    return ben10_matrix_job_spu_func_00000000;
#endif
}

/* Called with adapter_mutex held. Check every submitted image against the
 * verified snapshot without hashing the same 40 KiB on every queue push. */
bool is_original_matrix_image(const uint8_t* binary)
{
    static uint8_t original[matrix_size];
    static bool verified;
    if (verified) return std::memcmp(original, binary, sizeof original) == 0;
    std::memcpy(original, binary, sizeof original);
    verified = spu_workload_fingerprint(original, sizeof original) == matrix_fingerprint;
    return verified;
}

bool valid(uint64_t ea, uint64_t size, uint32_t align = 1)
{
    const uint64_t limit = ppu_vm_size ? ppu_vm_size : 0x100000000ULL;
    return vm_base && ea >= 0x10000 && !(ea % align) && size <= limit && ea <= limit - size;
}
uint32_t read32(uint64_t ea)
{
    const auto* p = vm_base + ea;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
uint64_t read64(uint64_t ea) { return (uint64_t(read32(ea)) << 32) | read32(ea + 4); }
void write32(uint32_t ea, uint32_t value)
{
    auto* p = vm_base + ea;
    p[0] = uint8_t(value >> 24); p[1] = uint8_t(value >> 16);
    p[2] = uint8_t(value >> 8); p[3] = uint8_t(value);
}
uint32_t arg(const ppu_context* c, unsigned index) { return uint32_t(c->gpr[3 + index]); }
void update_startup_logos(ppu_context* c)
{
    const uint32_t state = arg(c, 0);
    // Substate 1 precedes creation of the first Bink player. Substate 3
    // releases the intro subsystem and lets the game select the next state.
    if (valid(state, 0x4a8, 4) && read32(state + 0x100) == 1 &&
        read32(state + 0x4a4) == 0 && read32(state + 0xdc) == 0) {
        write32(state + 0x100, 3);
        std::fprintf(stderr, "[ben10] Skipping startup logos\n");
    }
    func_000C9130(c);
}

void result(ppu_context* c, uint32_t code, const char* name)
{
    c->gpr[3] = code;
    if (code) std::fprintf(stderr, "[ben10-jq] %s FAILED 0x%08X\n", name, code);
}

void attribute_initialize(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    uint32_t ea = arg(c, 0);
    if (!valid(ea, 1, 8)) return result(c, CELL_EFAULT, "AttributeInitialize");
    attributes[ea] = {};
    result(c, CELL_OK, "AttributeInitialize");
}
void configure(ppu_context* c, uint32_t bit, const char* name, bool observed)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    auto it = attributes.find(arg(c, 0));
    if (it == attributes.end()) return result(c, CELL_ESTAT, name);
    if (!observed) return result(c, CELL_ENOSYS, name);
    it->second.configured |= bit;
    result(c, CELL_OK, name);
}
void grab(ppu_context* c) { configure(c, 1, "SetGrabParameters", arg(c, 1) == 0xFF && arg(c, 2) == 4); }
void maximum(ppu_context* c) { configure(c, 2, "SetMaxSizeJobDescriptor", arg(c, 1) == 256); }
void entry_lock(ppu_context* c) { configure(c, 4, "SetSubmitWithEntryLock", arg(c, 1) == 0); }
void busy_wait(ppu_context* c) { configure(c, 8, "SetDoBusyWaiting", arg(c, 1) == 0); }
void halt_error(ppu_context* c) { configure(c, 16, "SetIsHaltOnError", arg(c, 1) == 0); }
void memory_check(ppu_context* c) { configure(c, 32, "SetIsJobTypeMemoryCheck", arg(c, 1) == 0); }

void create(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    const uint64_t sp = c->gpr[1];
    const uint32_t queue = arg(c, 3), attr = arg(c, 4);
    if (!valid(sp + 0x70, 16, 8) || !valid(arg(c, 2), 1, 128) ||
        !valid(queue, 0x2000, 128) || !valid(arg(c, 5), 1))
        return result(c, CELL_EFAULT, "CreateJobQueue");
    const uint64_t ninth = read64(sp + 0x70), priorities = read64(sp + 0x78);
    if (arg(c, 0) != 2 || arg(c, 1) != 0x330000 || arg(c, 6) != queue + 0x1000 ||
        arg(c, 7) != 256 || ninth != 1)
        return result(c, CELL_ENOSYS, "CreateJobQueue unobserved profile");
    auto it = attributes.find(attr);
    if (it == attributes.end() || it->second.configured != 63)
        return result(c, CELL_ESTAT, "CreateJobQueue attributes");
    if (!valid(priorities, 8)) return result(c, CELL_EFAULT, "CreateJobQueue priorities");
    for (unsigned i = 0; i < 8; ++i)
        if (vm_base[priorities + i] != 8) return result(c, CELL_ENOSYS, "CreateJobQueue priorities");
    if (queues.count(queue)) return result(c, CELL_EEXIST, "CreateJobQueue");
    queues[queue] = {};
    std::fprintf(stderr, "[ben10-jq] queue initialized EA=0x%08X (observed ten-argument profile)\n", queue);
    result(c, CELL_OK, "CreateJobQueue");
}

void port_initialize(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    const uint32_t port = arg(c, 0), queue = arg(c, 1), buffer = arg(c, 2);
    if (arg(c, 3) != 256 || arg(c, 4) != 256 || arg(c, 5) != 1 || buffer != port + 128)
        return result(c, CELL_ENOSYS, "PortInitialize unobserved profile");
    if (!valid(port, 128, 128) || !valid(buffer, 65536, 128))
        return result(c, CELL_EFAULT, "PortInitialize");
    auto q = queues.find(queue);
    if (q == queues.end() || q->second.shutdown) return result(c, CELL_ESTAT, "PortInitialize");
    if (ports.count(port)) return result(c, CELL_EEXIST, "PortInitialize");
    ports.emplace(port, Port{queue, buffer});
    result(c, CELL_OK, "PortInitialize");
}

void copy_push(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    const uint32_t port = arg(c, 0), descriptor = arg(c, 1);
    if (arg(c, 2) != 256 || arg(c, 3) != 1 || arg(c, 4) != 1)
        return result(c, CELL_ENOSYS, "CopyPushBody unobserved flags");
    auto p = ports.find(port);
    if (p == ports.end()) return result(c, CELL_ESTAT, "CopyPushBody port");
    auto q = queues.find(p->second.queue);
    if (q == queues.end() || q->second.shutdown) return result(c, CELL_ESTAT, "CopyPushBody queue");
    if (q->second.error) return result(c, q->second.error, "CopyPushBody previous job");
    if (!valid(descriptor, 256, 16)) return result(c, CELL_EFAULT, "CopyPushBody descriptor");
    const uint64_t binary = read64(descriptor);
    const uint32_t binary_size = (read32(descriptor + 8) >> 16) << 4;
    const uint64_t userdata = read64(descriptor + 0x30);
    if (binary_size != matrix_size || !valid(binary, binary_size, 16) ||
        !valid(userdata, 128, 16) || read64(descriptor + 0x38) != 128 ||
        read32(descriptor + 8) != 0x09EC0000)
        return result(c, CELL_ENOSYS, "CopyPushBody unsupported descriptor");
    for (unsigned offset = 12; offset < 0x30; offset += 4)
        if (read32(descriptor + offset)) return result(c, CELL_ENOSYS, "CopyPushBody descriptor features");
    const auto entry = matrix_entry();
    if (!is_original_matrix_image(vm_base + binary) || spu_workload_find(matrix_fingerprint) != entry)
        return result(c, CELL_ENOEXEC, "CopyPushBody original matrix image");

    const uint32_t copied = p->second.buffer + p->second.next * 256;
    std::memmove(vm_base + copied, vm_base + descriptor, 256);
    /* Run the original registered SPU program. A failed/partial execution is
     * retained as an error; later Sync must not fabricate its completion. */
    const int ran = spu_run_spurs_job_checked(entry, 1, copied, 256);
    if (ran < 0) {
        q->second.error = CELL_EABORT;
        return result(c, CELL_EABORT, "CopyPushBody SPU execution");
    }
    p->second.next = (p->second.next + 1) % 256;
    ++p->second.completed; ++q->second.completed;
    result(c, CELL_OK, "CopyPushBody");
}

void sync(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    auto p = ports.find(arg(c, 0));
    if (p == ports.end()) return result(c, CELL_ESTAT, "PortSync");
    auto q = queues.find(p->second.queue);
    if (q == queues.end()) return result(c, CELL_ESTAT, "PortSync queue");
    result(c, q->second.error, "PortSync");
}
void finalize(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    auto p = ports.find(arg(c, 0));
    if (p == ports.end()) return result(c, CELL_ESTAT, "PortFinalize");
    const uint32_t error = queues[p->second.queue].error;
    ports.erase(p);
    result(c, error, "PortFinalize");
}
void shutdown(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    auto q = queues.find(arg(c, 0));
    if (q == queues.end()) return result(c, CELL_ESTAT, "ShutdownJobQueue");
    q->second.shutdown = true;
    result(c, q->second.error, "ShutdownJobQueue");
}
void join(ppu_context* c)
{
    std::lock_guard<std::mutex> lock(adapter_mutex);
    auto q = queues.find(arg(c, 0));
    if (q == queues.end() || !q->second.shutdown) return result(c, CELL_ESTAT, "JoinJobQueue");
    if (!valid(arg(c, 1), 4, 4)) return result(c, CELL_EFAULT, "JoinJobQueue result");
    write32(arg(c, 1), q->second.error);
    const uint32_t error = q->second.error;
    for (const auto& p : ports)
        if (p.second.queue == q->first) return result(c, CELL_EBUSY, "JoinJobQueue live port");
    queues.erase(q);
    result(c, error, "JoinJobQueue");
}
}

/* The template runner calls this per-game hook after loading the guest ELF. */
extern "C" void ps3_load_prx_modules(void)
{
    ben10_register_ultimate_qte();
    spu_workload_register_interpreted_async(movie_task_fingerprint, "Ben 10 Bink SPURS task");
#ifdef BEN10_HAS_BINK_AOT
    const char* bink_aot = std::getenv("BEN10_BINK_AOT");
    if (bink_aot && !std::strcmp(bink_aot, "1"))
        ben10_bink_register_all();
#endif
    const char* skip_logos = std::getenv("BEN10_SKIP_INTRO");
    if (skip_logos && !std::strcmp(skip_logos, "1"))
        ppu_register_function(0x000C9130, update_startup_logos);
    const char* enabled = std::getenv("BEN10_JQ_EXPERIMENTAL");
    if (!enabled || std::strcmp(enabled, "1")) return;
    const char* matrix_backend = "scalar";
#ifdef BEN10_HAS_MATRIX_AVX2
    if (matrix_entry() == ben10_matrix_job_avx2_spu_func_00000000) {
        /* Indirect branches use the image table, so register the entire
         * selected version before any of its jobs can run. */
        ben10_matrix_job_avx2_register_all();
        matrix_backend = "AVX2";
    } else
#endif
    {
        ben10_matrix_job_register_all();
    }
    struct Export { uint32_t nid; const char* name; void (*fn)(ppu_context*); };
    const Export exports[] = {
        {0x43DDAB4F, "ben10:cellSpursJobQueueAttributeInitialize", attribute_initialize},
        {0xE70F874E, "ben10:cellSpursJobQueueAttributeSetGrabParameters", grab},
        {0x1686957E, "ben10:cellSpursJobQueueAttributeSetMaxSizeJobDescriptor", maximum},
        {0x0F03F712, "ben10:cellSpursJobQueueAttributeSetSubmitWithEntryLock", entry_lock},
        {0x0582338A, "ben10:cellSpursJobQueueAttributeSetDoBusyWaiting", busy_wait},
        {0xFF03CC79, "ben10:cellSpursJobQueueAttributeSetIsHaltOnError", halt_error},
        {0x742CEC0D, "ben10:cellSpursJobQueueAttributeSetIsJobTypeMemoryCheck", memory_check},
        {0xF244E799, "ben10:_cellSpursCreateJobQueue", create},
        {0xF5DE6363, "ben10:cellSpursJobQueuePortInitializeWithDescriptorBuffer", port_initialize},
        {0x46C3FB5A, "ben10:_cellSpursJobQueuePortCopyPushBody", copy_push},
        {0x634B1502, "ben10:cellSpursJobQueuePortSync", sync},
        {0x26FA81B4, "ben10:cellSpursJobQueuePortFinalize", finalize},
        {0x8C97A96C, "ben10:cellSpursShutdownJobQueue", shutdown},
        {0x8CE4CFFA, "ben10:cellSpursJoinJobQueue", join},
    };
    for (const auto& ex : exports) ps3_hle_register_ctx(ex.nid, ex.name, ex.fn);
    std::fprintf(stderr, "[ben10-jq] EXPERIMENTAL job queue adapter registered (matrix: %s)\n", matrix_backend);
}
