#pragma once

#include "genjam_types.h"

#include <cstddef>
#include <cstdint>

namespace genjam {

// Real-time 48 kHz stereo synthetic musical generator for --demo mode.
// Produces synchronized guitar and backing-band stems at 118 BPM over a
// 4-bar A min -> F maj -> C maj -> G maj progression with zero heap
// allocations per block.
class DemoSynth {
public:
    static constexpr double kBpm = 118.0;
    static constexpr int kSampleRateHz = kSampleRate;

    DemoSynth();

    void reset() noexcept;

    // Generates `num_frames` interleaved stereo float32 samples into
    // `guitar_stereo` and `band_stereo` (each sized >= num_frames * 2).
    // `target_role` follows MRT3 role codes (-1..6).
    void generate_block(size_t num_frames,
                        float * guitar_stereo,
                        float * band_stereo,
                        int32_t target_role = 3) noexcept;

    [[nodiscard]] uint64_t samples_generated() const noexcept { return sample_index_; }

private:
    float next_noise() noexcept;

    uint64_t sample_index_ = 0;
    uint32_t rng_state_ = 0x5A17C39Du;

    // 1-pole DC blockers for asymmetric overdrive guitar channels
    float dc_x_l_ = 0.0f;
    float dc_y_l_ = 0.0f;
    float dc_x_r_ = 0.0f;
    float dc_y_r_ = 0.0f;

    // Simple 1-pole high-pass states for crisp snare/hi-hat shaping
    float prev_noise_snare_ = 0.0f;
    float prev_noise_hat_ = 0.0f;
    float prev_noise_pick_ = 0.0f;
};

}  // namespace genjam
