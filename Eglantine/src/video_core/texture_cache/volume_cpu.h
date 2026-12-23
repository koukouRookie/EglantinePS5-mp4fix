// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace VideoCommon::VolumeCpu {
using Byte = std::uint8_t;
struct Layout {
    std::size_t pitch{}, slice{}, x_stride{}, y_band{}, z_group{}, guest_bytes{}, host_bytes{};
    unsigned height{}, depth{}, block_height{}, block_depth{};
    bool native{};

    // Specialized for full 64-byte GOB rows of bounded BC volumes. The caller has
    // validated the mip geometry; reject unsupported or inconsistent layouts.
    static constexpr Layout Make(unsigned width, unsigned height, unsigned depth, unsigned bpp,
                                 unsigned bh, unsigned bd, unsigned align, bool native,
                                 std::size_t input, std::size_t output) noexcept {
        constexpr std::size_t limit = 64ULL << 20;
        if (!width || !height || !depth || (bpp != 8 && bpp != 16) ||
            bh >= 8 || bd >= 8 || align >= 16 || input > limit || output > limit ||
            width > 16384 || height > 16384 || depth > 16384) return {};
        const std::size_t pitch = std::size_t{width} * bpp;
        if (pitch % 64 != 0) return {};
        const std::size_t aligned = (std::size_t{width} + (std::size_t{1} << align) - 1) &
                                    ~((std::size_t{1} << align) - 1);
        const std::size_t gobs = (aligned * bpp + 63) / 64;
        const std::size_t x_stride = std::size_t{512} << (bh + bd);
        const std::size_t y_band = gobs * x_stride;
        const std::size_t z_group = ((height + (8U << bh) - 1) / (8U << bh)) * y_band;
        const std::size_t groups = (depth + (1U << bd) - 1) / (1U << bd);
        const std::size_t slice = pitch * height;
        if (z_group > limit || groups > limit / z_group || slice > limit ||
            depth > limit / slice || groups * z_group != input || slice * depth != output)
            return {};
        return {pitch, slice, x_stride, y_band, z_group, input, output, height, depth, bh, bd, native};
    }
    explicit constexpr operator bool() const noexcept { return pitch != 0; }
};

constexpr unsigned UnitOffset(unsigned row, unsigned unit, bool native) noexcept {
    const unsigned x = unit * 16;
    unsigned off = ((x & 32) << 3) | ((x & 16) << 1) |
                   ((row & 6) << 5) | ((row & 1) << 4);
    if (native) {
        const unsigned bit = ((off >> 5) ^ (off >> 6)) & 1;
        off ^= (bit << 5) | (bit << 6);
    }
    return off;
}

// Decode disjoint linear slices from a shared immutable snapshot. The range may
// begin in the middle of a Z group: source addressing remains absolute.
inline void DecodeSlices(const Layout& l, std::span<Byte> out, std::span<const Byte> in,
                         unsigned first, unsigned end) noexcept {
    std::array<std::array<unsigned, 4>, 8> offsets{};
    for (unsigned row = 0; row < 8; ++row)
        for (unsigned unit = 0; unit < 4; ++unit)
            offsets[row][unit] = UnitOffset(row, unit, l.native);
    for (unsigned z = first; z < end; ++z) {
        const auto z_off = (z >> l.block_depth) * l.z_group +
            (std::size_t{z & ((1U << l.block_depth) - 1)} << (9 + l.block_height));
        for (unsigned y = 0; y < l.height; ++y) {
            const unsigned by = y >> 3;
            const auto y_off = (by >> l.block_height) * l.y_band +
                (std::size_t{by & ((1U << l.block_height) - 1)} << 9);
            const auto& o = offsets[y & 7];
            auto* dst = out.data() + z * l.slice + y * l.pitch;
            const auto* row_src = in.data() + z_off + y_off;
            // Each whole GOB row has exactly four contiguous 16-byte units.
            // Fixed copies let the compiler emit vector loads/stores with no
            // inner-loop bounds check and contiguous output writes.
            for (std::size_t x = 0; x < l.pitch / 64; ++x) {
                const auto* src = row_src + x * l.x_stride;
                std::memcpy(dst,      src + o[0], 16);
                std::memcpy(dst + 16, src + o[1], 16);
                std::memcpy(dst + 32, src + o[2], 16);
                std::memcpy(dst + 48, src + o[3], 16);
                dst += 64;
            }
        }
    }
}
} // namespace VideoCommon::VolumeCpu
