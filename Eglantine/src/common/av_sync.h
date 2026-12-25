// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace Eden::AvSync {

// Host-side, bounded latency compensation. The timestamps measure guest composite requests
// through Vulkan present submission, not the physical display's scanout or guest media PTS.
using Clock = std::chrono::steady_clock;
using Stamp = Clock::time_point;
constexpr std::uint32_t SampleRate = 48000;
constexpr std::uint32_t MaxDelayMs = 500;
constexpr std::uint32_t MaxFrames = SampleRate * MaxDelayMs / 1000;
constexpr std::uint32_t Fraction = 256;
constexpr std::uint32_t Slew = 8; // < 3.2% rate change while adjusting the delay.

inline std::atomic<bool> enabled{false};
inline std::atomic<int> manual_ms{-1}; // -1: automatic, 0: off, positive: calibration
inline std::atomic<std::uint32_t> target_frames{0};
inline thread_local Stamp composite_request{};

inline void Reset(bool vulkan) {
    int manual = -1;
    // Optional developer override: milliseconds, 0 disables, absent = automatic.
    if (const char* value = std::getenv("EDEN_AV_SYNC_DELAY_MS"); value && *value) {
        char* end{};
        const long parsed = std::strtol(value, &end, 10);
        if (end != value && *end == '\0' && parsed >= 0 && parsed <= static_cast<long>(MaxDelayMs)) {
            manual = static_cast<int>(parsed);
        }
    }
    manual_ms.store(manual, std::memory_order_relaxed);
    target_frames.store(vulkan && manual > 0 ? static_cast<std::uint32_t>(manual) * 48 : 0,
                        std::memory_order_relaxed);
    enabled.store(vulkan && manual != 0, std::memory_order_release);
}

inline bool Enabled() {
    return enabled.load(std::memory_order_acquire);
}

inline std::uint32_t TargetFrames() {
    return target_frames.load(std::memory_order_relaxed);
}

inline Stamp CaptureRequest() {
    return Enabled() ? Clock::now() : Stamp{};
}

// Scope only the actual renderer invocation, including the deferred fence callback.
class CompositeScope {
public:
    explicit CompositeScope(Stamp stamp) : previous{composite_request} {
        composite_request = stamp;
    }
    ~CompositeScope() {
        composite_request = previous;
    }
    CompositeScope(const CompositeScope&) = delete;
    CompositeScope& operator=(const CompositeScope&) = delete;
private:
    Stamp previous;
};

inline Stamp CurrentRequest() {
    return composite_request != Stamp{} ? composite_request : CaptureRequest();
}

constexpr std::uint32_t DelayFromUs(std::int64_t elapsed_us) {
    // One 256-frame hardware grain is already in the audio path. Don't add it twice.
    if (elapsed_us <= 0 || elapsed_us > static_cast<std::int64_t>(MaxDelayMs) * 1000) {
        return 0;
    }
    const auto frames = static_cast<std::uint32_t>(elapsed_us * SampleRate / 1000000);
    return frames > 256 ? frames - 256 : 0;
}

constexpr std::uint32_t Smooth(std::uint32_t current, std::uint32_t requested) {
    if (requested > current) {
        return current + std::max(1u, (requested - current) / 16);
    }
    if (requested < current) {
        return current - std::max(1u, (current - requested) / 16);
    }
    return current;
}

// A single present thread publishes the estimate; audio streams only read it.
// Ignore loading/pause outliers instead of causing a large audible delay jump.
inline bool Observe(std::int64_t elapsed_us) {
    if (!Enabled() || elapsed_us <= 0 ||
        elapsed_us > static_cast<std::int64_t>(MaxDelayMs) * 1000) {
        return false;
    }
    if (manual_ms.load(std::memory_order_relaxed) < 0) {
        const auto current = TargetFrames();
        target_frames.store(Smooth(current, DelayFromUs(elapsed_us)), std::memory_order_relaxed);
    }
    return true;
}

constexpr std::uint32_t StepDelay(std::uint32_t current, std::uint32_t target) {
    if (target > current) {
        return current + std::min(Slew, target - current);
    }
    return current - std::min(Slew, current - target);
}

static_assert(MaxFrames == 24000);
static_assert(DelayFromUs(0) == 0);
static_assert(DelayFromUs(5333) == 0);
static_assert(DelayFromUs(100000) == 4544);
static_assert(DelayFromUs(500001) == 0);
static_assert(Smooth(0, 1600) == 100);
static_assert(Smooth(1, 0) == 0);
static_assert(StepDelay(0, 3) == 3 && StepDelay(3, 0) == 0);

// Stereo PCM history, applied AFTER guest audio consumption but BEFORE AudioOut.
// No blocking, no growth, no changes to guest sample counters or the hardware rate.
// Slew the read tap with linear interpolation to avoid jumping entire PCM blocks.
class DelayLine {
public:
    void Reset() {
        write = 0;
        valid = 0;
        delay = 0;
        initialized = false;
    }

    std::uint32_t AppliedFrames() const {
        return delay / Fraction;
    }

    void Apply(std::span<std::int16_t> pcm, std::uint32_t frames) {
        const auto target = std::min(frames, MaxFrames) * Fraction;
        if (!initialized) {
            delay = target;
            initialized = true;
        }
        for (std::size_t n = 0; n + 1 < pcm.size(); n += 2) {
            history[write] = {pcm[n], pcm[n + 1]};
            valid = std::min(valid + 1, Capacity);
            delay = StepDelay(delay, target);
            const auto older = delay / Fraction;
            const auto weight = delay % Fraction;
            const auto a = Past(older);
            const auto b = weight ? Past(older + 1) : a;
            for (std::size_t c = 0; c < 2; ++c) {
                const auto mixed = static_cast<std::int32_t>(a[c]) *
                                       static_cast<std::int32_t>(Fraction - weight) +
                                   static_cast<std::int32_t>(b[c]) *
                                       static_cast<std::int32_t>(weight);
                pcm[n + c] = static_cast<std::int16_t>(mixed / static_cast<std::int32_t>(Fraction));
            }
            if (++write == Capacity) {
                write = 0;
            }
        }
    }

private:
    using Stereo = std::array<std::int16_t, 2>;
    static constexpr std::size_t Capacity = MaxFrames + 2;
    Stereo Past(std::size_t age) const {
        if (age >= valid) {
            return {};
        }
        return history[(write + Capacity - age) % Capacity];
    }

    std::array<Stereo, Capacity> history{};
    std::size_t write{};
    std::size_t valid{};
    std::uint32_t delay{};
    bool initialized{};
};

} // namespace Eden::AvSync
