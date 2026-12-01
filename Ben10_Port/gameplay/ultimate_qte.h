#ifndef BEN10_ULTIMATE_QTE_H
#define BEN10_ULTIMATE_QTE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>

namespace ben10 {

enum class UltimatePrompt : uint8_t { Cross, Circle, Square, Triangle };

struct UltimateForm {
    uint8_t base_form;
    uint8_t ultimate_form;
    uint32_t transform_script;
};

/* The game's gCurrentCharacter indices and switch script IDs in BLUS30663. */
inline const UltimateForm* ultimate_form_for(uint32_t current_form)
{
    static constexpr UltimateForm forms[] = {
        {4, 12, 0x9d32ddf9},  // Swampfire
        {2, 13, 0xd322606e},  // Humungousaur
        {3, 14, 0xd12b0644},  // Echo Echo
        {5, 16, 0x18d05cf7},  // Big Chill
        {1, 15, 0x29a1fb23},  // Spidermonkey
    };
    for (const auto& form : forms)
        if (form.base_form == current_form) return &form;
    return nullptr;
}

/* The bridge supplies the four face buttons as bits in UltimatePrompt order.
 * It owns the guest's camera, stamina and actual form change. */
class UltimateQte {
public:
    enum class Result { Inactive, Waiting, Advanced, Completed, Failed, Cancelled };
    static constexpr std::size_t step_count = 4;
    static constexpr uint64_t camera_lead_ms = 900;
    static constexpr uint64_t step_time_ms = 1400;

    explicit UltimateQte(uint32_t seed) : random(seed) {}

    bool start(uint64_t now, uint8_t held_buttons)
    {
        if (active) return false;
        const auto previous_sequence = sequence;
        do {
            sequence[0] = static_cast<UltimatePrompt>(pick(random));
            for (std::size_t i = 1; i < sequence.size(); ++i) {
                const auto previous = static_cast<unsigned>(sequence[i - 1]);
                const auto other = pick_other(random);
                sequence[i] = static_cast<UltimatePrompt>(other + (other >= previous));
            }
        } while (attempted && sequence == previous_sequence);
        attempted = active = true;
        step = 0;
        previous_buttons = held_buttons & 0xf;
        prompt_at = now + camera_lead_ms;
        deadline = prompt_at + step_time_ms;
        return true;
    }

    Result update(uint64_t now, uint8_t held_buttons, bool still_eligible)
    {
        if (!active) return Result::Inactive;
        if (!still_eligible) return finish(Result::Cancelled);
        if (now >= deadline) return finish(Result::Failed);
        held_buttons &= 0xf;
        const unsigned pressed = held_buttons & ~previous_buttons;
        previous_buttons = held_buttons;
        if (now < prompt_at || !pressed) return Result::Waiting;
        if (pressed != (1u << static_cast<unsigned>(sequence[step]))) return finish(Result::Failed);
        if (step + 1 == sequence.size()) return finish(Result::Completed);
        ++step;
        deadline = now + step_time_ms;
        return Result::Advanced;
    }

    bool prompt_visible(uint64_t now) const { return active && now >= prompt_at; }
    UltimatePrompt prompt() const { return sequence[step]; }
    std::size_t completed_steps() const { return step; }
    uint64_t remaining_ms(uint64_t now) const { return prompt_visible(now) && now < deadline ? deadline - now : 0; }

private:
    Result finish(Result result)
    {
        active = false;
        return result;
    }

    std::mt19937 random;
    std::uniform_int_distribution<unsigned> pick{0, 3};
    std::uniform_int_distribution<unsigned> pick_other{0, 2};
    std::array<UltimatePrompt, step_count> sequence{};
    std::size_t step = 0;
    uint64_t prompt_at = 0;
    uint64_t deadline = 0;
    uint8_t previous_buttons = 0;
    bool attempted = false;
    bool active = false;
};

}  // namespace ben10

#endif
