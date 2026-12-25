// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace VideoCommon::VolumeUploadPlan {
struct Plan {
    std::uint64_t groups_per_slot;
    unsigned slots;
};

// Split the old bounded allocation into up to five equal slots. Prefer a plan
// that fills the previous staging budget best, then the fewest slots on ties.
// This keeps full uploads close to the old number of drains while giving hashes
// finer granularity. Never increase the old memory budget.
constexpr Plan Make(std::uint64_t groups, std::uint64_t largest_group,
                    std::uint64_t budget, bool split) {
    if (!groups || !largest_group || largest_group > budget) return {};
    const auto old_groups = std::min(groups, budget / largest_group);
    Plan best{old_groups, 1};
    if (!split || old_groups < 2) return best;
    for (unsigned slots = 2; slots <= 5 && slots <= old_groups; ++slots) {
        const auto per_slot = old_groups / slots;
        if (best.slots == 1 || per_slot * slots > best.groups_per_slot * best.slots) {
            best = {per_slot, slots};
        }
    }
    return best;
}
} // namespace VideoCommon::VolumeUploadPlan
