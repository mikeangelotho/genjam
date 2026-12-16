#include "demo_synth.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace genjam {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kBeatSec = 60.0 / DemoSynth::kBpm;
constexpr double kBarSec = 4.0 * kBeatSec;
constexpr double kLoopSec = 4.0 * kBarSec;

inline double midi_to_hz(int midi) noexcept {
    return 440.0 * std::pow(2.0, static_cast<double>(midi - 69) / 12.0);
}

struct ChordVoicing {
    // 6-string guitar voicing (low to high)
    std::array<double, 6> guitar_hz;
    // 8-step melodic arpeggio sequence (eighth notes)
    std::array<double, 8> arp_hz;
    // Bass tones: root, fifth, octave
    double bass_root_hz;
    double bass_fifth_hz;
    double bass_oct_hz;
    // Rhodes 3-note triad
    std::array<double, 3> pad_hz;
};

const std::array<ChordVoicing, 4> & progression_voicings() {
    static const std::array<ChordVoicing, 4> kProg = {{
        // Bar 0: A min (A, C, E)
        {
            {midi_to_hz(45), midi_to_hz(52), midi_to_hz(57), midi_to_hz(60), midi_to_hz(64), midi_to_hz(69)},
            {midi_to_hz(57), midi_to_hz(60), midi_to_hz(64), midi_to_hz(69), midi_to_hz(64), midi_to_hz(60), midi_to_hz(57), midi_to_hz(64)},
            midi_to_hz(33), midi_to_hz(40), midi_to_hz(45),
            {midi_to_hz(57), midi_to_hz(60), midi_to_hz(64)}
        },
        // Bar 1: F maj (F, A, C)
        {
            {midi_to_hz(41), midi_to_hz(48), midi_to_hz(53), midi_to_hz(57), midi_to_hz(60), midi_to_hz(65)},
            {midi_to_hz(53), midi_to_hz(57), midi_to_hz(60), midi_to_hz(65), midi_to_hz(60), midi_to_hz(57), midi_to_hz(53), midi_to_hz(60)},
            midi_to_hz(29), midi_to_hz(36), midi_to_hz(41),
            {midi_to_hz(53), midi_to_hz(57), midi_to_hz(60)}
        },
        // Bar 2: C maj (C, E, G)
        {
            {midi_to_hz(48), midi_to_hz(55), midi_to_hz(60), midi_to_hz(64), midi_to_hz(67), midi_to_hz(72)},
            {midi_to_hz(60), midi_to_hz(64), midi_to_hz(67), midi_to_hz(72), midi_to_hz(67), midi_to_hz(64), midi_to_hz(60), midi_to_hz(67)},
            midi_to_hz(36), midi_to_hz(43), midi_to_hz(48),
            {midi_to_hz(60), midi_to_hz(64), midi_to_hz(67)}
        },
        // Bar 3: G maj (G, B, D)
        {
            {midi_to_hz(43), midi_to_hz(50), midi_to_hz(55), midi_to_hz(59), midi_to_hz(62), midi_to_hz(67)},
            {midi_to_hz(55), midi_to_hz(59), midi_to_hz(62), midi_to_hz(67), midi_to_hz(62), midi_to_hz(59), midi_to_hz(55), midi_to_hz(62)},
            midi_to_hz(31), midi_to_hz(38), midi_to_hz(43),
            {midi_to_hz(55), midi_to_hz(59), midi_to_hz(62)}
        },
    }};
    return kProg;
}

// Funky syncopated bass events inside a 4-beat bar: {beat_offset, tone_kind (0=root, 1=fifth, 2=oct), duration_beats, accent}
struct BassEvent {
    double beat_start;
    int tone;
    double dur_beats;
    float accent;
};

constexpr std::array<BassEvent, 7> kBassPattern = {{
    {0.00, 0, 0.65, 1.00f},
    {0.75, 2, 0.35, 0.72f},
    {1.50, 1, 0.45, 0.80f},
    {2.00, 0, 0.55, 0.95f},
    {2.50, 2, 0.40, 0.78f},
    {3.00, 1, 0.45, 0.82f},
    {3.50, 0, 0.45, 0.76f},
}};

// Swung 8th-note hi-hat positions in beats (58% swing on offbeats)
constexpr std::array<double, 8> kHatBeats = {
    0.00, 0.58, 1.00, 1.58, 2.00, 2.58, 3.00, 3.58
};

inline float warm_guitar_overdrive(float x) noexcept {
    // Asymmetric warm tube saturation (even + odd harmonics)
    const float driven = 1.65f * x + 0.11f * x * x;
    return std::tanh(driven) * 0.74f;
}

}  // namespace

DemoSynth::DemoSynth() {
    reset();
}

void DemoSynth::reset() noexcept {
    sample_index_ = 0;
    rng_state_ = 0x5A17C39Du;
    dc_x_l_ = 0.0f;
    dc_y_l_ = 0.0f;
    dc_x_r_ = 0.0f;
    dc_y_r_ = 0.0f;
    prev_noise_snare_ = 0.0f;
    prev_noise_hat_ = 0.0f;
    prev_noise_pick_ = 0.0f;
}

float DemoSynth::next_noise() noexcept {
    uint32_t x = rng_state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state_ = x;
    return static_cast<float>(static_cast<int32_t>(x)) * (1.0f / 2147483648.0f);
}

void DemoSynth::generate_block(size_t num_frames,
                               float * guitar_stereo,
                               float * band_stereo,
                               int32_t target_role) noexcept {
    if (num_frames == 0 || guitar_stereo == nullptr || band_stereo == nullptr) {
        return;
    }

    const auto & prog = progression_voicings();

    // Role mix weights for backing band stem (matches MRT3 role semantics)
    float drum_mix = 1.0f;
    float bass_mix = 1.0f;
    float pad_mix = 0.36f;
    switch (target_role) {
        case -1: drum_mix = 0.18f; bass_mix = 0.25f; pad_mix = 0.50f; break;  // masked
        case 0:  drum_mix = 0.05f; bass_mix = 1.15f; pad_mix = 0.28f; break;  // bass
        case 1:  drum_mix = 1.15f; bass_mix = 0.08f; pad_mix = 0.12f; break;  // drums
        case 2:  drum_mix = 0.05f; bass_mix = 0.15f; pad_mix = 1.10f; break;  // other (Rhodes)
        case 3:  drum_mix = 1.00f; bass_mix = 1.00f; pad_mix = 0.36f; break;  // bass+drums (default)
        case 4:  drum_mix = 0.10f; bass_mix = 1.00f; pad_mix = 0.95f; break;  // bass+other
        case 5:  drum_mix = 1.00f; bass_mix = 0.15f; pad_mix = 0.95f; break;  // drums+other
        case 6:  drum_mix = 1.00f; bass_mix = 1.00f; pad_mix = 0.85f; break;  // bass+drums+other
        default: break;
    }

    constexpr double kInvSr = 1.0 / static_cast<double>(kSampleRateHz);
    constexpr float kDcCoeff = 0.9965f;

    for (size_t i = 0; i < num_frames; ++i) {
        const double t = static_cast<double>(sample_index_) * kInvSr;
        ++sample_index_;

        const double loop_t = std::fmod(t, kLoopSec);
        const int bar_idx = std::clamp(static_cast<int>(loop_t / kBarSec), 0, 3);
        const double bar_t = loop_t - static_cast<double>(bar_idx) * kBarSec;
        const double beat_in_bar = bar_t / kBeatSec;
        const int beat_idx = std::clamp(static_cast<int>(beat_in_bar), 0, 3);
        const double beat_t = bar_t - static_cast<double>(beat_idx) * kBeatSec;

        const ChordVoicing & chord = prog[static_cast<size_t>(bar_idx)];

        // Smooth bar-end fade (last 8 ms) to avoid any click on chord transition
        const double bar_rem = kBarSec - bar_t;
        const double bar_fade = (bar_rem < 0.008) ? (bar_rem / 0.008) : 1.0;

        // Shared white noise sample for this frame + high-pass variants
        const float wn = next_noise();
        const float hp_pick = wn - 0.82f * prev_noise_pick_;
        prev_noise_pick_ = wn;
        const float hp_snare = wn - 0.70f * prev_noise_snare_;
        prev_noise_snare_ = wn;
        const float hp_hat = wn - 0.93f * prev_noise_hat_;
        prev_noise_hat_ = wn;

        // =====================================================================
        // 1. ELECTRIC GUITAR STEM (chord strums + arpeggio + overdrive + chorus)
        // =====================================================================
        double g_l = 0.0;
        double g_r = 0.0;

        // Quarter-note rhythmic strums (beats 0..3; accented on 0 and 2)
        const double strum_accent = (beat_idx == 0) ? 1.00 : ((beat_idx == 2) ? 0.88 : 0.68);
        const double chorus_lfo = 0.0016 * std::sin(kTwoPi * 0.72 * t);
        const double vib_phase = std::sin(kTwoPi * 5.4 * t);

        for (size_t s = 0; s < 6; ++s) {
            const double stagger = static_cast<double>(s) * 0.0042;
            const double st = beat_t - stagger;
            if (st < 0.0) {
                continue;
            }
            const double atk = std::min(1.0, st / 0.0025);
            const double decay_tau = 0.36 - 0.032 * static_cast<double>(s);
            const double env = atk * std::exp(-st / decay_tau) * strum_accent * bar_fade;
            const double bright_env = std::exp(-st / 0.095);

            const double f0 = chord.guitar_hz[s];
            const double vib = 1.0 + 0.0015 * vib_phase * std::min(1.0, st / 0.14);
            const double ph_l = kTwoPi * f0 * (vib + chorus_lfo) * st;
            const double ph_r = kTwoPi * f0 * (vib - chorus_lfo) * st + 0.18 * static_cast<double>(s);

            const double h1_l = std::sin(ph_l);
            const double h2_l = 0.48 * std::sin(2.0 * ph_l) * (0.4 + 0.6 * bright_env);
            const double h3_l = 0.24 * std::sin(3.0 * ph_l) * bright_env;
            const double h4_l = 0.10 * std::sin(4.0 * ph_l) * bright_env;

            const double h1_r = std::sin(ph_r);
            const double h2_r = 0.48 * std::sin(2.0 * ph_r) * (0.4 + 0.6 * bright_env);
            const double h3_r = 0.24 * std::sin(3.0 * ph_r) * bright_env;
            const double h4_r = 0.10 * std::sin(4.0 * ph_r) * bright_env;

            const double string_w = (s < 3) ? 0.13 : 0.11;
            g_l += env * string_w * (h1_l + h2_l + h3_l + h4_l);
            g_r += env * string_w * (h1_r + h2_r + h3_r + h4_r);
        }

        // Crisp pick-attack transient on every strum downbeat (drives crisp SuperFlux spikes)
        if (beat_t < 0.022) {
            const double pick_env = std::min(1.0, beat_t / 0.0012) * std::exp(-beat_t / 0.0055) * strum_accent;
            const double pick_sig = 0.18 * pick_env * static_cast<double>(hp_pick);
            g_l += pick_sig;
            g_r += pick_sig * 0.92;
        }

        // Plucked eighth-note arpeggio voice with expressive vibrato
        const double eighth_sec = 0.5 * kBeatSec;
        const int arp_idx = std::clamp(static_cast<int>(bar_t / eighth_sec), 0, 7);
        const double arp_t = bar_t - static_cast<double>(arp_idx) * eighth_sec;
        const double arp_f0 = chord.arp_hz[static_cast<size_t>(arp_idx)];
        const double arp_atk = std::min(1.0, arp_t / 0.002);
        const double arp_env = arp_atk * std::exp(-arp_t / 0.19) * bar_fade;
        const double arp_vib = 1.0 + 0.0040 * std::min(1.0, arp_t / 0.075) * std::sin(kTwoPi * 5.6 * arp_t);
        const double arp_ph = kTwoPi * arp_f0 * arp_vib * arp_t;
        const double arp_bright = std::exp(-arp_t / 0.07);
        const double arp_sig = 0.21 * arp_env * (
            std::sin(arp_ph) +
            0.52 * std::sin(2.0 * arp_ph) * (0.35 + 0.65 * arp_bright) +
            0.22 * std::sin(3.0 * arp_ph) * arp_bright);
        const double arp_pan = 0.5 + 0.22 * std::sin(kTwoPi * 0.45 * t);
        g_l += arp_sig * (1.0 - arp_pan) * 1.35;
        g_r += arp_sig * arp_pan * 1.35;

        // Warm tube overdrive + DC blocker
        const float od_l = warm_guitar_overdrive(static_cast<float>(g_l));
        const float od_r = warm_guitar_overdrive(static_cast<float>(g_r));
        const float clean_g_l = od_l - dc_x_l_ + kDcCoeff * dc_y_l_;
        dc_x_l_ = od_l;
        dc_y_l_ = clean_g_l;
        const float clean_g_r = od_r - dc_x_r_ + kDcCoeff * dc_y_r_;
        dc_x_r_ = od_r;
        dc_y_r_ = clean_g_r;

        guitar_stereo[2 * i] = soft_limit(clean_g_l);
        guitar_stereo[2 * i + 1] = soft_limit(clean_g_r);

        // =====================================================================
        // 2. BACKING BAND STEM (Kick + Snare + Swung Hats + Funk Bass + Rhodes)
        // =====================================================================
        double drum_l = 0.0;
        double drum_r = 0.0;

        // Kick on beats 0 & 2 (+ syncopated ghost kick on 2.75 in bars 1 & 3)
        auto eval_kick = [&](double kt, double gain) -> double {
            if (kt < 0.0 || kt > 0.28) return 0.0;
            const double atk = std::min(1.0, kt / 0.0012);
            const double env = atk * std::exp(-kt / 0.115);
            // Analytical integral of f(t) = 48 + 115 * exp(-t / 0.028)
            const double ph = kTwoPi * (48.0 * kt + 115.0 * 0.028 * (1.0 - std::exp(-kt / 0.028)));
            const double body = std::sin(ph);
            const double click = std::exp(-kt / 0.0035) * std::sin(kTwoPi * 1450.0 * kt);
            return gain * (0.58 * env * body + 0.18 * click);
        };
        double kick = eval_kick(bar_t, 1.0) + eval_kick(bar_t - 2.0 * kBeatSec, 0.96);
        if (bar_idx == 1 || bar_idx == 3) {
            kick += eval_kick(bar_t - 2.75 * kBeatSec, 0.62);
        }
        drum_l += kick;
        drum_r += kick;

        // Snare on beats 1 & 3
        auto eval_snare = [&](double st, double gain) -> double {
            if (st < 0.0 || st > 0.24) return 0.0;
            const double atk = std::min(1.0, st / 0.0012);
            const double body = std::sin(kTwoPi * 194.0 * st) * std::exp(-st / 0.048);
            const double wires = static_cast<double>(hp_snare) * std::exp(-st / 0.088);
            return gain * atk * (0.30 * body + 0.34 * wires);
        };
        const double snare = eval_snare(bar_t - 1.0 * kBeatSec, 1.0) +
                             eval_snare(bar_t - 3.0 * kBeatSec, 0.94);
        drum_l += snare * 0.96;
        drum_r += snare * 1.04;

        // Swung 8th-note hi-hats
        double hat = 0.0;
        for (size_t h = 0; h < kHatBeats.size(); ++h) {
            const double ht = bar_t - kHatBeats[h] * kBeatSec;
            if (ht >= 0.0 && ht < 0.09) {
                const bool downbeat = (h % 2 == 0);
                const bool open_lift = (h == 7);
                const double tau = open_lift ? 0.042 : (downbeat ? 0.022 : 0.016);
                const double accent = downbeat ? 0.16 : 0.11;
                const double atk = std::min(1.0, ht / 0.0008);
                const double metal = 0.55 * static_cast<double>(hp_hat) +
                                     0.25 * std::sin(kTwoPi * 5820.0 * ht) * std::sin(kTwoPi * 7390.0 * ht);
                hat += accent * atk * std::exp(-ht / tau) * metal;
            }
        }
        drum_l += hat * 1.12;
        drum_r += hat * 0.88;

        // Deep warm funky bassline
        double bass = 0.0;
        for (const auto & ev : kBassPattern) {
            const double bt = bar_t - ev.beat_start * kBeatSec;
            const double dur_sec = ev.dur_beats * kBeatSec;
            if (bt >= 0.0 && bt < dur_sec) {
                const double f = (ev.tone == 0) ? chord.bass_root_hz
                               : (ev.tone == 1) ? chord.bass_fifth_hz
                                                : chord.bass_oct_hz;
                const double atk = std::min(1.0, bt / 0.004);
                const double rel = (bt > dur_sec - 0.018) ? std::max(0.0, (dur_sec - bt) / 0.018) : 1.0;
                const double env = atk * rel * std::exp(-bt / 0.24) * static_cast<double>(ev.accent);
                const double ph = kTwoPi * f * bt;
                const double tone = std::sin(ph) +
                                    0.42 * std::sin(2.0 * ph) * std::exp(-bt / 0.14) +
                                    0.16 * std::sin(3.0 * ph) * std::exp(-bt / 0.07);
                bass += 0.34 * env * tone;
            }
        }
        bass = std::tanh(bass * 1.25) * 0.85;

        // Warm Rhodes / electric piano stereo pad
        double pad_l = 0.0;
        double pad_r = 0.0;
        const double pad_half_t = std::fmod(bar_t, 2.0 * kBeatSec);
        const double pad_atk = std::min(1.0, pad_half_t / 0.012);
        const double pad_env = pad_atk * std::exp(-pad_half_t / 1.15) * bar_fade;
        const double tine_env = pad_atk * std::exp(-pad_half_t / 0.055);
        const double trem_l = 0.85 + 0.15 * std::sin(kTwoPi * 2.9 * t);
        const double trem_r = 0.85 - 0.15 * std::sin(kTwoPi * 2.9 * t);

        for (size_t n = 0; n < 3; ++n) {
            const double f = chord.pad_hz[n];
            const double ph = kTwoPi * f * pad_half_t;
            const double voice = 0.15 * pad_env * (std::sin(ph) + 0.22 * std::sin(2.0 * ph)) +
                                 0.045 * tine_env * std::sin(4.0 * ph);
            pad_l += voice * trem_l;
            pad_r += voice * trem_r;
        }

        const float b_l = static_cast<float>(drum_l * drum_mix + bass * bass_mix + pad_l * pad_mix) * 0.56f;
        const float b_r = static_cast<float>(drum_r * drum_mix + bass * bass_mix + pad_r * pad_mix) * 0.56f;
        band_stereo[2 * i] = soft_limit(b_l);
        band_stereo[2 * i + 1] = soft_limit(b_r);
    }
}

}  // namespace genjam
