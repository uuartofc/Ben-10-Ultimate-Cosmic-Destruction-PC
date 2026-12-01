#include "../ultimate_qte.h"
#include <cassert>

using ben10::UltimateQte;
using Result = UltimateQte::Result;

int main()
{
    static constexpr unsigned ultimate_forms[] = {0, 15, 13, 14, 12, 16};
    for (unsigned form = 0; form <= 17; ++form) {
        const auto* match = ben10::ultimate_form_for(form);
        if (form > 0 && form < 6) {
            assert(match && match->ultimate_form == ultimate_forms[form]);
            assert(match->transform_script != 0);
        } else {
            assert(!match);
        }
    }

    UltimateQte qte(10);
    unsigned previous = 256;
    uint64_t now = 0;
    for (unsigned attempt = 0; attempt < 800; ++attempt) {
        assert(qte.start(now, 0xf));
        assert(!qte.start(now, 0));
        assert(!qte.prompt_visible(now + UltimateQte::camera_lead_ms - 1));
        assert(qte.update(now + 1, 0xf, true) == Result::Waiting);
        now += UltimateQte::camera_lead_ms;
        assert(qte.prompt_visible(now));
        assert(qte.remaining_ms(now) == UltimateQte::step_time_ms);

        unsigned sequence = 0;
        unsigned previous_key = 4;
        for (std::size_t step = 0; step < UltimateQte::step_count; ++step) {
            const auto key = static_cast<unsigned>(qte.prompt());
            assert(key != previous_key);
            previous_key = key;
            sequence = sequence * 4 + key;
            assert(qte.completed_steps() == step);
            assert(qte.update(now + 30, 0, true) == Result::Waiting);
            now += 100;
            const auto result = qte.update(now, static_cast<uint8_t>(1u << key), true);
            assert(result == (step + 1 == UltimateQte::step_count ? Result::Completed : Result::Advanced));
        }
        assert(sequence != previous);
        assert(qte.update(now + 1, 0, true) == Result::Inactive);
        previous = sequence;
    }

    assert(qte.start(now, 0));
    assert(qte.update(now + UltimateQte::camera_lead_ms + UltimateQte::step_time_ms,
                      0, true) == Result::Failed);
    assert(qte.start(now, 0));
    assert(qte.update(now + UltimateQte::camera_lead_ms, 3, true) == Result::Failed);
    assert(qte.start(now, 0));
    assert(qte.update(now + 1, 0, false) == Result::Cancelled);
}
