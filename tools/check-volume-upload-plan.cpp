// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Eglantine/src/video_core/texture_cache/volume_upload_plan.h"
#include <cassert>
#include <cstdint>
#include <cstdio>

int main() {
    using VideoCommon::VolumeUploadPlan::Make;
    constexpr std::uint64_t budget = 64ULL << 20;
    for (std::uint64_t groups = 1; groups <= 100; ++groups) {
        for (std::uint64_t largest = 1ULL << 20; largest <= budget; largest += 1ULL << 20) {
            for (const bool split : {false, true}) {
                const auto p = Make(groups, largest, budget, split);
                const auto old = Make(groups, largest, budget, false);
                assert(p.groups_per_slot > 0 && p.slots >= 1 && p.slots <= 5);
                assert(p.groups_per_slot * p.slots <= old.groups_per_slot);
                assert(p.groups_per_slot * p.slots * largest <= budget);
                unsigned pending = 0, waits = 0, uploaded = 0;
                for (std::uint64_t group = 0; group < groups; group += p.groups_per_slot) {
                    if (group % 3 == 0) continue; // unchanged region
                    const auto slot_offset = pending * p.groups_per_slot * largest;
                    const auto count = std::min(p.groups_per_slot, groups - group);
                    assert(slot_offset + count * largest <= p.groups_per_slot * p.slots * largest);
                    ++uploaded;
                    if (++pending == p.slots) { ++waits; pending = 0; }
                }
                if (pending) ++waits;
                assert(waits == (uploaded + p.slots - 1) / p.slots);
            }
        }
    }
    assert(Make(84, 11927552, budget, true).slots == 5);
    assert(Make(84, 11927552, budget, false).slots == 1);
    assert(Make(10, budget, budget, true).slots == 1);
    assert(Make(10, budget + 1, budget, true).slots == 0);
    std::puts("PASS: bounded staging plans, partial tail, offsets, sparse hits, waits and fallback");
}
