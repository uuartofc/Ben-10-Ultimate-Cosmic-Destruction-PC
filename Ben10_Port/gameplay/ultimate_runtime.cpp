#ifdef _WIN32
#include "ultimate_qte.h"
#include "ppu_recomp.h"
#include "ps3emu/guest_call.h"
#include "../../ps3recomp/libs/input/cellPad.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" int32_t cellSysutilCheckCallback(void);
extern "C" void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
extern "C" void ppu_fs_set_sdata_override(const char*, const char*);
extern "C" void rsx_set_button_prompt(unsigned symbol);
extern "C" uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);

namespace {
using ben10::UltimateQte;

constexpr uint32_t lookup_opd = 0x008ae7e8;
constexpr uint32_t invoke_opd = 0x008ad760;
constexpr uint32_t camera_opd = 0x0089af20;
constexpr uint32_t vm_globals = 0x009576c0;
constexpr uint32_t manager_global = 0x008d65e0;
constexpr uint32_t main_callback_lr = 0x000110f0;
constexpr uint8_t fixed_camera = 2, follow_camera = 4;
constexpr float stamina_cost = 0.35f;

enum class State { Idle, Loading, Prompt, Transforming };
State state = State::Idle;
const ben10::UltimateForm* form;
uint32_t camera_manager, camera_player, original_camera;
uint32_t qte_camera;
constexpr unsigned first_fixed_offset = 0x74;
/* Left, up, forward, then the aim offsets in the same order, and lag. */
constexpr float close_up[] = {0.8f, 1.45f, -2.5f, 0.0f, 1.05f, 0.0f, 0.12f};
uint32_t camera_offsets[sizeof close_up / sizeof close_up[0]];
uint64_t timeout;
uint16_t buttons, previous_buttons;
bool consume_buttons, in_update;
float energy_at_switch;
unsigned last_prompt;

uint64_t milliseconds()
{
    using namespace std::chrono;
    return duration_cast<std::chrono::milliseconds>(steady_clock::now().time_since_epoch()).count();
}

uint32_t id(const char* name)
{
    uint32_t crc = ~0u;
    for (; *name; ++name) {
        const unsigned char byte = *name >= 'A' && *name <= 'Z' ? *name + ('a' - 'A') : *name;
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320);
    }
    return ~crc;
}

uint32_t lookup(uint32_t name)
{
    if (!vm_read32(vm_globals)) return 0;
    return static_cast<uint32_t>(ppu_guest_call(lookup_opd, name, 0, 0, 0, 0, 0, 0, 0));
}

uint32_t lookup(const char* name)
{
    return lookup(id(name));
}

bool run(uint32_t name)
{
    const uint32_t typed = lookup(name);
    if (!typed || vm_read16(typed) != 5) return false;
    const uint32_t closure = vm_read32(typed + 4);
    if (!closure) return false;
    ppu_guest_call(invoke_opd, closure, 0, UINT64_MAX, 0, 0, 0, 0, 0);
    return true;
}

bool run(const char* name)
{
    return run(id(name));
}

bool number(const char* name, float& out)
{
    const uint32_t typed = lookup(name);
    if (!typed || vm_read16(typed) != 2) return false;
    const uint32_t bits = vm_read32(typed + 4);
    std::memcpy(&out, &bits, sizeof out);
    return std::isfinite(out);
}

bool flag(const char* name, bool wanted)
{
    const uint32_t typed = lookup(name);
    return typed && vm_read16(typed) == 1 && ((vm_read32(typed + 4) != 0) == wanted);
}

unsigned current_form()
{
    float current;
    if (!number("gCurrentCharacter", current) || current < 1 || current > 17 ||
        std::floor(current) != current) return 0;
    return static_cast<unsigned>(current);
}

std::string name_for(const char* prefix)
{
    return std::string("ben10_ultimate_") + prefix + "_" + std::to_string(form->base_form);
}

bool resources_ready()
{
    float model, attack;
    return number((name_for("model") + "_ready").c_str(), model) && model == 1 &&
           number((name_for("attack") + "_ready").c_str(), attack) && attack == 1;
}

bool eligible(float& energy)
{
    return run("ben10_ultimate_probe") && flag("ben10_ultimate_allowed", true) &&
           flag("ben10_ultimate_dead", false) && flag("ben10_ultimate_paused", false) &&
           number("ben10_ultimate_energy", energy) && energy >= stamina_cost;
}

uint32_t player_at(uint32_t manager)
{
    const uint32_t slot = manager ? vm_read32(manager + 0x58) : 0;
    return slot ? vm_read32(slot + 0x34) : 0;
}

bool camera_available()
{
    const uint32_t manager = vm_read32(manager_global);
    const uint32_t player = player_at(manager);
    if (!player || !vm_read32(0x0092de20) || !vm_read32(player + 0x1c8) ||
        vm_read8(manager + 0x55) || !vm_read32(manager + 0x64) || !vm_read32(manager + 0x68) ||
        !vm_read32(manager + 0x6c)) return false;
    const uint32_t active = vm_read32(manager + 0x5c);
    if (!active || active != vm_read32(manager + 0x6c) || vm_read32(active + 0x64))
        return false;
    camera_manager = manager;
    camera_player = player;
    original_camera = active;
    qte_camera = vm_read32(manager + 0x64);
    return true;
}

void frame_player()
{
    for (unsigned i = 0; i < sizeof camera_offsets / sizeof camera_offsets[0]; ++i) {
        const uint32_t address = qte_camera + first_fixed_offset + i * 4;
        uint32_t bits;
        std::memcpy(&bits, &close_up[i], sizeof bits);
        camera_offsets[i] = vm_read32(address);
        vm_write32(address, bits);
    }
    ppu_guest_call(camera_opd, fixed_camera, 0, 0, 0, 0, 0, 0, 0);
}

void clear_prompt()
{
    if (!last_prompt) return;
    rsx_set_button_prompt(0);
    last_prompt = 0;
}

void reset()
{
    clear_prompt();
    if (camera_manager && camera_manager == vm_read32(manager_global) &&
        vm_read32(camera_manager + 0x6c) == original_camera &&
        vm_read32(camera_manager + 0x64) == qte_camera) {
        const uint32_t active = vm_read32(camera_manager + 0x5c);
        const bool pending = vm_read8(camera_manager + 0x55) != 0;
        if ((!pending && active == qte_camera && !vm_read32(active + 0x64)) ||
            (pending && vm_read8(camera_manager + 0x54) == fixed_camera)) {
            for (unsigned i = 0; i < sizeof camera_offsets / sizeof camera_offsets[0]; ++i)
                vm_write32(qte_camera + first_fixed_offset + i * 4, camera_offsets[i]);
            ppu_guest_call(camera_opd, follow_camera, 0, 0, 0, 0, 0, 0, 0);
        }
    }
    camera_manager = camera_player = original_camera = qte_camera = 0;
    state = State::Idle;
    consume_buttons = false;
}

uint8_t face_buttons()
{
    return (buttons & CELL_PAD_CTRL_CROSS ? 1 : 0) |
           (buttons & CELL_PAD_CTRL_CIRCLE ? 2 : 0) |
           (buttons & CELL_PAD_CTRL_SQUARE ? 4 : 0) |
           (buttons & CELL_PAD_CTRL_TRIANGLE ? 8 : 0);
}

void update()
{
    const uint16_t pressed = buttons & ~previous_buttons;
    previous_buttons = buttons;
    if (state == State::Idle && !(pressed & CELL_PAD_CTRL_SELECT)) return;

    static UltimateQte qte(static_cast<uint32_t>(milliseconds()));
    const uint64_t now = milliseconds();
    const unsigned current = current_form();
    if (state == State::Idle) {
        form = ben10::ultimate_form_for(current);
        const bool trace = std::getenv("BEN10_ULTIMATE_TRACE") != nullptr;
        if (trace) std::fprintf(stderr, "[ultimate] Select with form %u\n", current);
        if (!form || !player_at(vm_read32(manager_global))) return;
        float energy;
        if (!eligible(energy)) {
            if (trace) std::fprintf(stderr, "[ultimate] gameplay or stamina requirement not met\n");
            return;
        }
        if (!run(name_for("load").c_str())) return;
        state = State::Loading;
        timeout = now + 10000;
        std::fprintf(stderr, "[ultimate] waiting for form %u resources\n", current);
    }
    if (state == State::Loading) {
        if (current != form->base_form || now >= timeout || (pressed & CELL_PAD_CTRL_START)) {
            std::fprintf(stderr, "[ultimate] load cancelled or timed out\n");
            return reset();
        }
        if (!resources_ready()) return;
        if (!camera_available()) {
            std::fprintf(stderr, "[ultimate] gameplay camera unavailable\n");
            return reset();
        }
        frame_player();
        qte.start(now, face_buttons());
        state = State::Prompt;
        consume_buttons = true;
        std::fprintf(stderr, "[ultimate] sequence started for form %u\n", current);
    }
    if (state == State::Prompt) {
        const bool valid = current == form->base_form && camera_manager == vm_read32(manager_global) &&
            camera_player == player_at(camera_manager) && !(pressed & CELL_PAD_CTRL_START);
        const auto result = qte.update(now, face_buttons(), valid);
        if (result == UltimateQte::Result::Cancelled || result == UltimateQte::Result::Failed) {
            std::fprintf(stderr, "[ultimate] sequence cancelled or missed\n");
            return reset();
        }
        if (result == UltimateQte::Result::Completed) {
            clear_prompt();
            float energy;
            if (!eligible(energy)) return reset();
            energy_at_switch = energy - stamina_cost;
            if (!run("ben10_ultimate_remember") || !run(form->transform_script)) return reset();
            state = State::Transforming;
            timeout = now + 2000;
        } else if (qte.prompt_visible(now)) {
            const unsigned symbol = static_cast<unsigned>(qte.prompt()) + 1;
            const unsigned progress = static_cast<unsigned>(qte.completed_steps());
            const unsigned prompt = symbol + progress * 8;
            if (last_prompt != prompt) {
                rsx_set_button_prompt(symbol);
                last_prompt = prompt;
                if (std::getenv("BEN10_ULTIMATE_TRACE"))
                    std::fprintf(stderr, "[ultimate] prompt %u step %u\n", symbol, progress);
            }
        }
    }
    if (state == State::Transforming) {
        if (current_form() == form->ultimate_form && player_at(vm_read32(manager_global))) {
            const uint32_t cost = lookup("ben10_ultimate_energy");
            if (cost && vm_read16(cost) == 2) {
                uint32_t bits;
                std::memcpy(&bits, &energy_at_switch, sizeof bits);
                vm_write32(cost + 4, bits);
                if (run("ben10_ultimate_charge"))
                    std::fprintf(stderr, "[ultimate] form %u activated, stamina=%.2f\n",
                                 form->ultimate_form, energy_at_switch);
            }
            reset();
        } else if (now >= timeout) {
            reset();
        }
    }
}

void poll_pad(ppu_context* ctx)
{
    const uint32_t port = static_cast<uint32_t>(ctx->gpr[3]);
    const uint32_t data = static_cast<uint32_t>(ctx->gpr[4]);
    const int32_t result = cellPadGetData(port, reinterpret_cast<CellPadData*>(static_cast<uintptr_t>(data)));
    ctx->gpr[3] = static_cast<uint64_t>(static_cast<int64_t>(result));
    if (result || port != 0 || ctx->thread_id != 1 || !data || vm_read32(data) < 8) return;
    const uint16_t low = vm_read16(data + 8), high = vm_read16(data + 10);
    buttons = static_cast<uint16_t>((low & 255) | ((high & 255) << 8));
    if (consume_buttons) {
        vm_write16(data + 10, high & 0xf);
        if (vm_read32(data) >= CELL_PAD_LEN_CHANGE_PRESS_ON)
            for (unsigned index = CELL_PAD_BTN_OFFSET_PRESS_TRIANGLE; index <= CELL_PAD_BTN_OFFSET_PRESS_SQUARE; ++index)
                vm_write16(data + 4 + index * 2, 0);
    }
}

void tick(ppu_context* ctx)
{
    const uint64_t caller = ctx->lr;
    ctx->gpr[3] = static_cast<uint64_t>(static_cast<int64_t>(cellSysutilCheckCallback()));
    if (caller != main_callback_lr || ctx->thread_id != 1 || in_update) return;
    in_update = true;
    update();
    in_update = false;
}
}

void ben10_register_ultimate_qte()
{
    const char* scripts = std::getenv("BEN10_ULTIMATE_SCRIPTS");
    if (!scripts || !*scripts || vm_read32(lookup_opd) != 0x00315900 ||
        vm_read32(invoke_opd) != 0x002ff3e4 || vm_read32(camera_opd) != 0x0007dfd0)
        return;
    ppu_fs_set_sdata_override("/dev_bdvd/PS3_GAME/USRDIR/global/scripts/globals.ds.sdat", scripts);
    ps3_hle_register_ctx(0x8b72cda1, "ben10:cellPadGetData", poll_pad);
    ps3_hle_register_ctx(0x189a74da, "ben10:cellSysutilCheckCallback", tick);
    std::fprintf(stderr, "[ultimate] optional transformation trial enabled\n");
}
#else
void ben10_register_ultimate_qte() {}
#endif
