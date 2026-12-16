#include "dsp_analyzer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace genjam {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

// Musical key & triad correlation templates (Krumhansl-style major/minor profiles).
constexpr std::array<float, 12> kMajKey = {
    5.0f, 2.0f, 3.5f, 2.0f, 4.5f, 4.0f, 2.0f, 4.5f, 2.0f, 3.5f, 1.5f, 4.0f
};
constexpr std::array<float, 12> kMinKey = {
    5.0f, 2.0f, 3.5f, 4.5f, 2.0f, 4.0f, 2.0f, 4.5f, 3.5f, 2.0f, 1.5f, 4.0f
};
constexpr std::array<float, 12> kMajTriad = {
    1.0f, 0.0f, 0.0f, 0.0f, 0.85f, 0.0f, 0.0f, 0.9f, 0.0f, 0.0f, 0.0f, 0.0f
};
constexpr std::array<float, 12> kMinTriad = {
    1.0f, 0.0f, 0.0f, 0.85f, 0.0f, 0.0f, 0.0f, 0.9f, 0.0f, 0.0f, 0.0f, 0.0f
};

inline float sanitize_float(float v) noexcept {
    return std::isfinite(v) ? v : 0.0f;
}

struct ComplexF {
    float re = 0.0f;
    float im = 0.0f;
};

// Precomputed iterative in-place Radix-2 Cooley-Tukey forward FFT plan.
// Performs zero heap allocations and zero trig calls during forward().
class FftPlan {
public:
    explicit FftPlan(size_t n) : n_(n) {
        if (n_ < 2 || (n_ & (n_ - 1)) != 0) {
            n_ = 0;
            return;
        }

        size_t log2n = 0;
        for (size_t tmp = n_; tmp > 1; tmp >>= 1) {
            ++log2n;
        }

        bitrev_.resize(n_);
        for (size_t i = 0; i < n_; ++i) {
            size_t r = 0;
            size_t x = i;
            for (size_t b = 0; b < log2n; ++b) {
                r = (r << 1) | (x & 1u);
                x >>= 1;
            }
            bitrev_[i] = r;
        }

        // Flat contiguous twiddle table per stage:
        // stage with sub-DFT half-length `half` starts at offset `half - 1`.
        twiddles_.resize(n_ - 1);
        for (size_t half = 1; half < n_; half <<= 1) {
            const size_t len = half << 1;
            const size_t offset = half - 1;
            for (size_t j = 0; j < half; ++j) {
                const double angle = -kTwoPi * static_cast<double>(j) / static_cast<double>(len);
                twiddles_[offset + j] = ComplexF{
                    static_cast<float>(std::cos(angle)),
                    static_cast<float>(std::sin(angle))
                };
            }
        }
    }

    void forward(ComplexF * data) const noexcept {
        if (n_ == 0 || data == nullptr) {
            return;
        }

        for (size_t i = 0; i < n_; ++i) {
            const size_t j = bitrev_[i];
            if (i < j) {
                std::swap(data[i], data[j]);
            }
        }

        for (size_t half = 1; half < n_; half <<= 1) {
            const size_t len = half << 1;
            const ComplexF * tw = twiddles_.data() + (half - 1);
            for (size_t i = 0; i < n_; i += len) {
                for (size_t j = 0; j < half; ++j) {
                    const ComplexF w = tw[j];
                    const ComplexF t = data[i + j + half];
                    const float vr = w.re * t.re - w.im * t.im;
                    const float vi = w.re * t.im + w.im * t.re;
                    const ComplexF u = data[i + j];
                    data[i + j].re = u.re + vr;
                    data[i + j].im = u.im + vi;
                    data[i + j + half].re = u.re - vr;
                    data[i + j + half].im = u.im - vi;
                }
            }
        }
    }

private:
    size_t n_ = 0;
    std::vector<size_t> bitrev_;
    std::vector<ComplexF> twiddles_;
};

template <size_t N>
std::array<float, N> make_hann_window() noexcept {
    std::array<float, N> win{};
    for (size_t i = 0; i < N; ++i) {
        const double phase = kTwoPi * static_cast<double>(i) / static_cast<double>(N);
        win[i] = static_cast<float>(0.5 * (1.0 - std::cos(phase)));
    }
    return win;
}

// Normalized Shannon entropy of active chroma -> 0.0 (single note) .. 1.0 (full polyphonic chord).
float chroma_polyphony(const std::array<float, 12> & chroma) noexcept {
    float sum = 0.0f;
    for (float v : chroma) {
        sum += v;
    }
    if (sum < 1e-5f) {
        return 0.0f;
    }
    float h = 0.0f;
    for (float v : chroma) {
        const float p = v / sum;
        if (p > 1e-6f) {
            h -= p * std::log(p);
        }
    }
    static const float kLn12 = std::log(12.0f);
    const float norm_h = h / kLn12;
    return std::clamp((norm_h - 0.28f) / 0.58f, 0.0f, 1.0f);
}

bool normalize_l2(const std::array<float, 12> & v, std::array<float, 12> & out) noexcept {
    float sum_sq = 0.0f;
    for (float x : v) {
        sum_sq += x * x;
    }
    const float norm = std::sqrt(sum_sq);
    if (norm < 1e-5f) {
        return false;
    }
    const float inv = 1.0f / norm;
    for (size_t i = 0; i < 12; ++i) {
        out[i] = v[i] * inv;
    }
    return true;
}

struct TemplateMatch {
    int32_t code = -1;
    float score = 0.0f;
    float valence = 0.0f;
};

TemplateMatch match_templates_with_valence(const std::array<float, 12> & chroma,
                                           const std::array<float, 12> & maj,
                                           const std::array<float, 12> & min_tmpl) noexcept {
    bool all_zero = true;
    for (float v : chroma) {
        if (v != 0.0f) {
            all_zero = false;
            break;
        }
    }
    if (all_zero) {
        return TemplateMatch{-1, 0.0f, 0.0f};
    }

    float mc = 0.0f;
    for (float v : chroma) {
        mc += v;
    }
    mc /= 12.0f;

    auto corr = [&](const std::array<float, 12> & p, size_t shift) noexcept -> float {
        float mp = 0.0f;
        for (float v : p) {
            mp += v;
        }
        mp /= 12.0f;

        float num = 0.0f;
        float dc = 0.0f;
        float dp = 0.0f;
        for (size_t i = 0; i < 12; ++i) {
            const float a = chroma[(i + shift) % 12] - mc;
            const float b = p[i] - mp;
            num += a * b;
            dc += a * a;
            dp += b * b;
        }
        const float denom = std::max(std::sqrt(dc * dp), 1e-6f);
        return num / denom;
    };

    float best_score = -std::numeric_limits<float>::infinity();
    int32_t best_code = -1;
    float best_maj = -std::numeric_limits<float>::infinity();
    float best_min = -std::numeric_limits<float>::infinity();

    for (size_t root = 0; root < 12; ++root) {
        const float sm = corr(maj, root);
        if (sm > best_maj) {
            best_maj = sm;
        }
        if (sm > best_score) {
            best_score = sm;
            best_code = static_cast<int32_t>(root);
        }

        const float sn = corr(min_tmpl, root);
        if (sn > best_min) {
            best_min = sn;
        }
        if (sn > best_score) {
            best_score = sn;
            best_code = static_cast<int32_t>(root + 12);
        }
    }

    const float valence = std::clamp((best_maj - best_min) * 3.5f, -1.0f, 1.0f);
    return TemplateMatch{best_code, best_score, valence};
}

struct HighResSpectrum {
    std::array<float, 12> chroma{};
    float pitch_hz = 0.0f;
    float pitch_norm = 0.35f;
    float centroid = 0.3f;
    std::array<float, 32> spectrum{};
    std::array<float, 8> bands{};
};

struct BpmEstimate {
    float bpm = 0.0f;
    float conf = 0.0f;
};

}  // namespace

VizBinaryPacket pack_viz_packet(const VizTelemetry & t) noexcept {
    VizBinaryPacket p{};
    p.magic = kVizPacketMagic;
    p.version = kVizPacketVersion;
    p.seq = t.seq;
    p.sample_rate = t.sample_rate;
    p.tap_source = static_cast<int32_t>(t.tap_source);
    p.flags = (t.bpm_locked ? 1u : 0u) | (t.active ? 2u : 0u);
    p.chord_code = t.chord_code;
    p.key_code = t.key_code;

    p.db = sanitize_float(t.db);
    p.peak = sanitize_float(t.peak);
    p.flux = sanitize_float(t.flux);
    p.pitch_hz = sanitize_float(t.pitch_hz);
    p.pitch_norm = sanitize_float(t.pitch_norm);
    p.centroid = sanitize_float(t.centroid);
    p.grit = sanitize_float(t.grit);
    p.polyphony = sanitize_float(t.polyphony);
    p.valence = sanitize_float(t.valence);
    p.crest_factor = sanitize_float(t.crest_factor);
    p.beat_phase = sanitize_float(t.beat_phase);
    p.bpm = sanitize_float(t.bpm);
    p.key_score = sanitize_float(t.key_score);
    p.chord_score = sanitize_float(t.chord_score);
    p.reserved0 = 0.0f;
    p.reserved1 = 0.0f;

    for (size_t i = 0; i < kDspScopeLen; ++i) {
        p.pcm_scope[i] = sanitize_float(t.pcm_scope[i]);
    }
    for (size_t i = 0; i < kDspFluxTraceLen; ++i) {
        p.flux_trace[i] = sanitize_float(t.flux_trace[i]);
    }
    for (size_t i = 0; i < 32; ++i) {
        p.spectrum[i] = sanitize_float(t.spectrum[i]);
    }
    for (size_t i = 0; i < 8; ++i) {
        p.bands[i] = sanitize_float(t.bands[i]);
    }
    for (size_t i = 0; i < 12; ++i) {
        p.fast_chroma[i] = sanitize_float(t.fast_chroma[i]);
    }
    for (size_t i = 0; i < 12; ++i) {
        p.slow_chroma[i] = sanitize_float(t.slow_chroma[i]);
    }
    for (size_t i = 0; i < 8; ++i) {
        p.raw_head[i] = sanitize_float(t.raw_head[i]);
    }

    return p;
}

struct DspAnalyzer::Impl {
    static constexpr size_t kSampleRingCap = 16384;
    static constexpr size_t kSampleRingMask = kSampleRingCap - 1;
    static constexpr size_t kBpmHistCap = 9;

    FftPlan fft_onset_;
    FftPlan fft_chroma_;
    std::array<float, kDspNOnset> win_onset_;
    std::array<float, kDspNChroma> win_chroma_;

    // Pre-allocated DSP ring and scratch buffers (zero allocation per hop).
    std::array<float, kSampleRingCap> sample_ring_{};
    size_t ring_head_ = 0;
    size_t ring_count_ = 0;

    std::array<ComplexF, kDspNOnset> onset_buf_{};
    std::array<ComplexF, kDspNChroma> chroma_buf_{};
    std::array<float, kDspNOnset / 2> prev_lmag_{};
    std::array<float, kDspNOnset / 2> cur_lmag_{};
    std::array<float, kDspNChroma / 2> chroma_mag_{};

    struct SpectrumBinSpec {
        size_t ka = 1;
        size_t kb = 2;
        float inv_count = 1.0f;
        float pos_oct = 0.0f;
    };

    std::vector<float> flux_ring_;
    size_t flux_head_ = 0;
    size_t flux_count_ = 0;
    size_t max_flux_frames_ = 0;

    std::vector<double> bpm_prefix_buf_;
    std::vector<float> bpm_onset_buf_;
    std::vector<float> bpm_acf_buf_;

    std::array<SpectrumBinSpec, 32> spectrum_bins_{};
    float scope_lpf_alpha_ = 0.041f;

    std::array<float, kBpmHistCap> bpm_hist_{};
    size_t bpm_hist_head_ = 0;
    size_t bpm_hist_count_ = 0;

    uint32_t sample_rate_ = static_cast<uint32_t>(kSampleRate);
    float sr_ = static_cast<float>(kSampleRate);
    float fps_ = static_cast<float>(kSampleRate) / static_cast<float>(kDspHop);

    float smooth_bpm_ = 0.0f;
    bool bpm_locked_ = false;

    std::array<float, 12> fast_chroma_{};
    std::array<float, 12> slow_chroma_{};
    int32_t chord_code_ = -1;
    float chord_score_ = 0.0f;
    int32_t key_code_ = -1;
    float key_score_ = 0.0f;

    float beat_phase_ = 0.0f;
    size_t hops_ = 0;
    uint32_t seq_ = 0;

    VizTelemetry work_{};

    std::atomic<bool> active_{false};
    mutable std::mutex process_mutex_;
    mutable std::mutex publish_mutex_;
    VizTelemetry published_{};
    VizBinaryPacket published_packet_{};

    explicit Impl(uint32_t sample_rate)
        : fft_onset_(kDspNOnset),
          fft_chroma_(kDspNChroma),
          win_onset_(make_hann_window<kDspNOnset>()),
          win_chroma_(make_hann_window<kDspNChroma>()) {
        reset(sample_rate);
    }

    void reset(uint32_t sample_rate) {
        std::lock_guard<std::mutex> proc_lock(process_mutex_);

        sample_rate_ = (sample_rate > 0) ? sample_rate : static_cast<uint32_t>(kSampleRate);
        sr_ = static_cast<float>(sample_rate_);
        fps_ = sr_ / static_cast<float>(kDspHop);
        max_flux_frames_ = std::max<size_t>(1, static_cast<size_t>(fps_ * 7.0f));

        sample_ring_.fill(0.0f);
        ring_head_ = 0;
        ring_count_ = 0;

        prev_lmag_.fill(0.0f);
        cur_lmag_.fill(0.0f);
        chroma_mag_.fill(0.0f);

        flux_ring_.assign(max_flux_frames_, 0.0f);
        flux_head_ = 0;
        flux_count_ = 0;

        bpm_prefix_buf_.assign(max_flux_frames_ + 1, 0.0);
        bpm_onset_buf_.assign(max_flux_frames_, 0.0f);
        const size_t max_lag = static_cast<size_t>(std::lround(fps_ * 60.0f / 60.0f));
        const size_t acf_cap = std::max<size_t>(max_flux_frames_, max_lag * 2 + 4);
        bpm_acf_buf_.assign(acf_cap, 0.0f);

        // Precompute 32 log-spaced spectrum bin edges (75 Hz -> 8000 Hz) and scope LPF alpha.
        constexpr size_t kHalf = kDspNChroma / 2;
        constexpr float kFLo = 75.0f;
        constexpr float kFHi = 8000.0f;
        constexpr float kRatio = kFHi / kFLo;
        const float bin_hz = sr_ / static_cast<float>(kDspNChroma);
        const float log_span = std::log2(kRatio);
        for (size_t i = 0; i < 32; ++i) {
            const float fa = kFLo * std::pow(kRatio, static_cast<float>(i) / 32.0f);
            const float fb = kFLo * std::pow(kRatio, static_cast<float>(i + 1) / 32.0f);
            const size_t ka = std::clamp<size_t>(
                static_cast<size_t>(std::floor(fa / bin_hz)), size_t{1}, kHalf - 1);
            const size_t kb = std::clamp<size_t>(
                static_cast<size_t>(std::ceil(fb / bin_hz)), ka + 1, kHalf);
            const float f_mid = std::sqrt(fa * fb);
            spectrum_bins_[i] = SpectrumBinSpec{
                ka,
                kb,
                1.0f / static_cast<float>(kb - ka),
                std::log2(f_mid / kFLo) / log_span
            };
        }
        scope_lpf_alpha_ = 1.0f - std::exp(-static_cast<float>(kTwoPi) * 320.0f / sr_);

        bpm_hist_.fill(0.0f);
        bpm_hist_head_ = 0;
        bpm_hist_count_ = 0;
        smooth_bpm_ = 0.0f;
        bpm_locked_ = false;

        fast_chroma_.fill(0.0f);
        slow_chroma_.fill(0.0f);
        chord_code_ = -1;
        chord_score_ = 0.0f;
        key_code_ = -1;
        key_score_ = 0.0f;

        beat_phase_ = 0.0f;
        hops_ = 0;
        seq_ = 0;

        work_ = VizTelemetry{};
        work_.sample_rate = sample_rate_;
        work_.active = active_.load(std::memory_order_acquire);

        const VizBinaryPacket init_pkt = pack_viz_packet(work_);
        {
            std::lock_guard<std::mutex> pub_lock(publish_mutex_);
            published_ = work_;
            published_packet_ = init_pkt;
        }
    }

    inline void push_sample(float s) noexcept {
        const float clean = std::isfinite(s) ? s : 0.0f;
        const size_t write_idx = (ring_head_ + ring_count_) & kSampleRingMask;
        sample_ring_[write_idx] = clean;
        ++ring_count_;
    }

    inline float ring_at(size_t i) const noexcept {
        return sample_ring_[(ring_head_ + i) & kSampleRingMask];
    }

    inline void drain_hop() noexcept {
        ring_head_ = (ring_head_ + kDspHop) & kSampleRingMask;
        ring_count_ -= kDspHop;
    }

    inline void push_flux_hist(float f) noexcept {
        if (max_flux_frames_ == 0) {
            return;
        }
        if (flux_count_ < max_flux_frames_) {
            const size_t idx = (flux_head_ + flux_count_) % max_flux_frames_;
            flux_ring_[idx] = f;
            ++flux_count_;
        } else {
            flux_ring_[flux_head_] = f;
            flux_head_ = (flux_head_ + 1) % max_flux_frames_;
        }
    }

    inline float flux_at(size_t i) const noexcept {
        return flux_ring_[(flux_head_ + i) % max_flux_frames_];
    }

    void push_bpm_hist(float bpm) noexcept {
        if (bpm_hist_count_ < kBpmHistCap) {
            const size_t idx = (bpm_hist_head_ + bpm_hist_count_) % kBpmHistCap;
            bpm_hist_[idx] = bpm;
            ++bpm_hist_count_;
        } else {
            bpm_hist_[bpm_hist_head_] = bpm;
            bpm_hist_head_ = (bpm_hist_head_ + 1) % kBpmHistCap;
        }
    }

    float median_bpm_hist() const noexcept {
        if (bpm_hist_count_ == 0) {
            return 0.0f;
        }
        std::array<float, kBpmHistCap> tmp{};
        for (size_t i = 0; i < bpm_hist_count_; ++i) {
            tmp[i] = bpm_hist_[(bpm_hist_head_ + i) % kBpmHistCap];
        }
        std::sort(tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(bpm_hist_count_));
        return tmp[bpm_hist_count_ / 2];
    }

    HighResSpectrum analyze_high_res_spectrum() noexcept {
        constexpr size_t kHalf = kDspNChroma / 2;
        constexpr float kInvN = 1.0f / static_cast<float>(kDspNChroma);
        for (size_t k = 0; k < kHalf; ++k) {
            const float re = chroma_buf_[k].re;
            const float im = chroma_buf_[k].im;
            chroma_mag_[k] = std::sqrt(re * re + im * im) * kInvN;
        }

        const float bin_hz = sr_ / static_cast<float>(kDspNChroma);
        const size_t k_min = std::max<size_t>(8, static_cast<size_t>(std::ceil(78.0f / bin_hz)));
        const size_t k_max = std::min<size_t>(kHalf - 9, static_cast<size_t>(std::floor(1400.0f / bin_hz)));

        HighResSpectrum out{};
        float best_f0_score = 0.0f;
        float best_f0_hz = 0.0f;

        if (k_min <= k_max) {
            for (size_t k = k_min; k <= k_max; ++k) {
                const float m = chroma_mag_[k];
                if (m <= chroma_mag_[k - 1] || m < chroma_mag_[k + 1]) {
                    continue;
                }

                float sum17 = 0.0f;
                for (size_t j = k - 8; j <= k + 8; ++j) {
                    sum17 += chroma_mag_[j];
                }
                const float local_avg = sum17 / 17.0f;
                if (m < local_avg * 2.2f) {
                    continue;
                }

                const float lm1 = std::log(chroma_mag_[k - 1] + 1e-9f);
                const float l0 = std::log(m + 1e-9f);
                const float lp1 = std::log(chroma_mag_[k + 1] + 1e-9f);
                const float denom = lm1 - 2.0f * l0 + lp1;
                const float delta = (std::abs(denom) > 1e-9f)
                    ? std::clamp(0.5f * (lm1 - lp1) / denom, -0.5f, 0.5f)
                    : 0.0f;

                const float freq = (static_cast<float>(k) + delta) * bin_hz;
                const float midi = 69.0f + 12.0f * std::log2(freq / 440.0f);
                const float nearest = std::round(midi);
                if (std::abs(midi - nearest) <= 0.35f) {
                    int pc = static_cast<int>(nearest) % 12;
                    if (pc < 0) {
                        pc += 12;
                    }
                    out.chroma[static_cast<size_t>(pc)] += std::log(1.0f + 200.0f * m);
                }

                // Harmonic Sum Spectrum (HSS): confirms true guitar fundamental via 2nd & 3rd harmonics.
                if (freq <= 1000.0f) {
                    const size_t k2 = static_cast<size_t>(std::lround((freq * 2.0f) / bin_hz));
                    const size_t k3 = static_cast<size_t>(std::lround((freq * 3.0f) / bin_hz));
                    const float h2 = (k2 >= 1 && k2 + 1 < kHalf)
                        ? std::max(chroma_mag_[k2 - 1], std::max(chroma_mag_[k2], chroma_mag_[k2 + 1]))
                        : 0.0f;
                    const float h3 = (k3 >= 1 && k3 + 1 < kHalf)
                        ? std::max(chroma_mag_[k3 - 1], std::max(chroma_mag_[k3], chroma_mag_[k3 + 1]))
                        : 0.0f;
                    const float score = m + 0.65f * h2 + 0.35f * h3;
                    if (score > best_f0_score) {
                        best_f0_score = score;
                        best_f0_hz = freq;
                    }
                }
            }
        }

        out.pitch_hz = best_f0_hz;
        if (best_f0_hz > 40.0f) {
            const float midi = 69.0f + 12.0f * std::log2(best_f0_hz / 440.0f);
            out.pitch_norm = std::clamp((midi - 40.0f) / 36.0f, 0.0f, 1.0f);
        } else {
            out.pitch_norm = 0.35f;
        }

        // 32 precomputed log-spaced spectrum bins (75 Hz -> 8000 Hz) + log-frequency spectral centroid.
        float cent_num = 0.0f;
        float cent_den = 0.0f;

        for (size_t i = 0; i < 32; ++i) {
            const auto & spec = spectrum_bins_[i];
            float sum_m = 0.0f;
            float peak_m = 0.0f;
            for (size_t k = spec.ka; k < spec.kb; ++k) {
                const float v = chroma_mag_[k];
                sum_m += v;
                if (v > peak_m) {
                    peak_m = v;
                }
            }
            const float avg_m = sum_m * spec.inv_count;
            const float combined = peak_m * 0.65f + avg_m * 0.35f;
            out.spectrum[i] = std::clamp(std::log(1.0f + 260.0f * combined) / 3.6f, 0.0f, 1.0f);

            cent_num += spec.pos_oct * combined;
            cent_den += combined;
        }

        for (size_t b = 0; b < 8; ++b) {
            out.bands[b] = (out.spectrum[b * 4] +
                            out.spectrum[b * 4 + 1] +
                            out.spectrum[b * 4 + 2] +
                            out.spectrum[b * 4 + 3]) * 0.25f;
        }

        out.centroid = (cent_den > 1e-6f)
            ? std::clamp(cent_num / cent_den, 0.0f, 1.0f)
            : 0.3f;

        return out;
    }

    std::optional<BpmEstimate> estimate_bpm() noexcept {
        const size_t len = flux_count_;
        if (len < static_cast<size_t>(fps_ * 3.0f)) {
            return std::nullopt;
        }

        const size_t win = std::max<size_t>(5, static_cast<size_t>(fps_ * 0.4f));
        const size_t half_win = win / 2;
        bpm_prefix_buf_[0] = 0.0;
        for (size_t i = 0; i < len; ++i) {
            bpm_prefix_buf_[i + 1] = bpm_prefix_buf_[i] + static_cast<double>(flux_at(i));
        }

        float max_onset = 0.0f;
        for (size_t i = 0; i < len; ++i) {
            const size_t a = (i > half_win) ? (i - half_win) : 0;
            const size_t b = std::min(len, i + half_win + 1);
            const float local_mean = static_cast<float>((bpm_prefix_buf_[b] - bpm_prefix_buf_[a]) /
                                                        static_cast<double>(b - a));
            const float v = std::max(0.0f, flux_at(i) - local_mean * 1.1f);
            bpm_onset_buf_[i] = v;
            if (v > max_onset) {
                max_onset = v;
            }
        }
        if (max_onset < 0.05f) {
            return std::nullopt;
        }

        const size_t min_lag = static_cast<size_t>(std::lround(fps_ * 60.0f / 180.0f));
        const size_t max_lag = static_cast<size_t>(std::lround(fps_ * 60.0f / 60.0f));
        if (min_lag == 0 || max_lag < min_lag || max_lag >= len / 2) {
            return std::nullopt;
        }
        const size_t acf_max = std::min(max_lag * 2 + 2, len - 1);
        if (acf_max >= bpm_acf_buf_.size()) {
            return std::nullopt;
        }

        float e0_sum = 0.0f;
        for (size_t i = 0; i < len; ++i) {
            const float v = bpm_onset_buf_[i];
            e0_sum += v * v;
        }
        const float e0 = e0_sum / static_cast<float>(len);
        if (e0 < 1e-8f) {
            return std::nullopt;
        }

        const size_t lag_start = std::max<size_t>(1, min_lag / 2);
        for (size_t lag = 0; lag < lag_start; ++lag) {
            bpm_acf_buf_[lag] = 0.0f;
        }
        for (size_t lag = lag_start; lag <= acf_max; ++lag) {
            const size_t n = len - lag;
            float sum = 0.0f;
            for (size_t i = lag; i < len; ++i) {
                sum += bpm_onset_buf_[i] * bpm_onset_buf_[i - lag];
            }
            bpm_acf_buf_[lag] = (sum / static_cast<float>(n)) / e0;
        }

        size_t best_lag = min_lag;
        float best_score = 0.0f;
        float mean_r = 0.0f;
        const float count = static_cast<float>(max_lag - min_lag + 1);

        for (size_t lag = min_lag; lag <= max_lag; ++lag) {
            mean_r += bpm_acf_buf_[lag];
            const float bpm = 60.0f * fps_ / static_cast<float>(lag);
            const float oct_dist = std::log2(bpm / 115.0f);
            const float scaled = oct_dist / 0.65f;
            const float prior = std::exp(-0.5f * scaled * scaled);
            const float h2 = (lag * 2 <= acf_max) ? bpm_acf_buf_[lag * 2] : 0.0f;
            const float s = (bpm_acf_buf_[lag] + 0.5f * h2) * prior;
            if (s > best_score) {
                best_score = s;
                best_lag = lag;
            }
        }
        mean_r /= count;

        float refined_lag = static_cast<float>(best_lag);
        if (best_lag > min_lag && best_lag < max_lag) {
            const float denom = bpm_acf_buf_[best_lag - 1]
                              - 2.0f * bpm_acf_buf_[best_lag]
                              + bpm_acf_buf_[best_lag + 1];
            const float delta = (std::abs(denom) > 1e-9f)
                ? std::clamp(0.5f * (bpm_acf_buf_[best_lag - 1] - bpm_acf_buf_[best_lag + 1]) / denom, -0.5f, 0.5f)
                : 0.0f;
            refined_lag = static_cast<float>(best_lag) + delta;
        }

        const float conf = (bpm_acf_buf_[best_lag] > 0.06f)
            ? std::clamp((bpm_acf_buf_[best_lag] / (mean_r + 1e-6f) - 1.0f) / 2.5f, 0.0f, 1.0f)
            : 0.0f;

        return BpmEstimate{60.0f * fps_ / refined_lag, conf};
    }

    void extract_triggered_scope(std::array<float, kDspScopeLen> & out) const noexcept {
        constexpr size_t kWarmup = 256;
        constexpr size_t kSearch = 1024;
        constexpr size_t kBase = kDspNChroma - kDspScopeLen - kSearch;

        const float alpha = scope_lpf_alpha_;

        // 2-pole LPF used ONLY to locate a clean fundamental zero-crossing (raw PCM is displayed untouched).
        float y1 = 0.0f;
        float y2 = 0.0f;
        for (size_t i = kBase - kWarmup; i < kBase; ++i) {
            y1 += alpha * (ring_at(i) - y1);
            y2 += alpha * (y1 - y2);
        }

        std::array<float, kSearch> lpf{};
        float lpf_peak = 0.0f;
        for (size_t i = 0; i < kSearch; ++i) {
            y1 += alpha * (ring_at(kBase + i) - y1);
            y2 += alpha * (y1 - y2);
            lpf[i] = y2;
            const float a = std::abs(y2);
            if (a > lpf_peak) {
                lpf_peak = a;
            }
        }

        size_t trigger = kBase;
        if (lpf_peak >= 1e-4f) {
            // Schmitt trigger: arm only after dipping clearly negative, then fire on rising zero-crossing.
            const float arm_thresh = -0.35f * lpf_peak;
            bool armed = false;
            bool found = false;
            for (size_t i = 1; i < kSearch; ++i) {
                if (lpf[i] <= arm_thresh) {
                    armed = true;
                } else if (armed && lpf[i - 1] <= 0.0f && lpf[i] > 0.0f) {
                    trigger = kBase + i;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (size_t i = 1; i < kSearch; ++i) {
                    if (lpf[i - 1] <= 0.0f && lpf[i] > 0.0f) {
                        trigger = kBase + i;
                        break;
                    }
                }
            }
        }

        for (size_t i = 0; i < kDspScopeLen; ++i) {
            out[i] = ring_at(trigger + i);
        }
    }

    void process_hop(VizTapSource tap_source) {
        // Step 1: RMS, peak, ZCR, crest factor & SuperFlux onset on latest kDspNOnset samples.
        constexpr size_t kStart = kDspNChroma - kDspNOnset;
        float sum_sq = 0.0f;
        float peak = 0.0f;
        size_t zc_count = 0;
        float prev_s = ring_at(kStart);

        for (size_t i = 0; i < kDspNOnset; ++i) {
            const float s = ring_at(kStart + i);
            sum_sq += s * s;
            const float a = std::abs(s);
            if (a > peak) {
                peak = a;
            }
            if ((prev_s <= 0.0f && s > 0.0f) || (prev_s >= 0.0f && s < 0.0f)) {
                ++zc_count;
            }
            prev_s = s;
            onset_buf_[i] = ComplexF{s * win_onset_[i], 0.0f};
        }

        const float rms = std::sqrt(sum_sq / static_cast<float>(kDspNOnset));
        const float db = 20.0f * std::log10(std::max(rms, 1e-6f));
        const float zcr = (db > -52.0f)
            ? std::clamp((static_cast<float>(zc_count) / static_cast<float>(kDspNOnset)) * 5.0f, 0.0f, 1.0f)
            : 0.0f;
        const float crest_factor = (db > -52.0f)
            ? std::clamp((peak / std::max(rms, 1e-5f) - 1.4f) / 3.8f, 0.0f, 1.0f)
            : 0.0f;

        fft_onset_.forward(onset_buf_.data());

        constexpr size_t kOnsetHalf = kDspNOnset / 2;
        const size_t k_min = std::max<size_t>(
            1, static_cast<size_t>(std::ceil(80.0f * static_cast<float>(kDspNOnset) / sr_)));
        const size_t k_max = std::min<size_t>(
            kOnsetHalf - 2, static_cast<size_t>(std::floor(6000.0f * static_cast<float>(kDspNOnset) / sr_)));

        float log_mag_sum = 0.0f;
        float lin_mag_sum = 0.0f;
        size_t flat_n = 0;
        constexpr float kInvNOnset = 1.0f / static_cast<float>(kDspNOnset);

        for (size_t k = 0; k < kOnsetHalf; ++k) {
            const float re = onset_buf_[k].re;
            const float im = onset_buf_[k].im;
            const float norm_mag = std::sqrt(re * re + im * im) * kInvNOnset;
            cur_lmag_[k] = std::log(1.0f + 100.0f * norm_mag);
            if (k >= k_min && k <= k_max) {
                log_mag_sum += std::log(norm_mag + 1e-7f);
                lin_mag_sum += norm_mag;
                ++flat_n;
            }
        }

        float flatness = 0.0f;
        if (db > -52.0f && flat_n > 0 && lin_mag_sum > 1e-7f) {
            const float geom = std::exp(log_mag_sum / static_cast<float>(flat_n));
            const float arith = lin_mag_sum / static_cast<float>(flat_n);
            flatness = std::clamp((geom / std::max(arith, 1e-7f)) * 2.2f, 0.0f, 1.0f);
        }
        const float grit = std::clamp(flatness * 0.72f + zcr * 0.28f, 0.0f, 1.0f);

        float flux = 0.0f;
        if (db > -50.0f && k_min <= k_max) {
            for (size_t k = k_min; k <= k_max; ++k) {
                const float prev_max = std::max(prev_lmag_[k - 1], std::max(prev_lmag_[k], prev_lmag_[k + 1]));
                const float diff = cur_lmag_[k] - prev_max;
                if (diff > 0.0f) {
                    flux += diff;
                }
            }
        }
        prev_lmag_ = cur_lmag_;

        // Advance phase-locked beat clock (gently phase-pulls toward 0 on strong pick attacks).
        const float eff_bpm = (smooth_bpm_ > 40.0f) ? smooth_bpm_ : 110.0f;
        beat_phase_ = std::fmod(beat_phase_ + (eff_bpm / 60.0f) / fps_, 1.0f);
        if (beat_phase_ < 0.0f) {
            beat_phase_ += 1.0f;
        }
        if (flux > 4.5f && (beat_phase_ > 0.72f || beat_phase_ < 0.28f)) {
            beat_phase_ *= 0.65f;
        }

        push_flux_hist(flux);

        // Step 2: High-resolution spectral analysis every 2 hops (~21 ms).
        if (hops_ % 2 == 0) {
            if (db > -52.0f) {
                for (size_t i = 0; i < kDspNChroma; ++i) {
                    chroma_buf_[i] = ComplexF{ring_at(i) * win_chroma_[i], 0.0f};
                }
                fft_chroma_.forward(chroma_buf_.data());

                const HighResSpectrum spec_out = analyze_high_res_spectrum();
                if (db > -45.0f) {
                    std::array<float, 12> norm_c{};
                    if (normalize_l2(spec_out.chroma, norm_c)) {
                        for (size_t i = 0; i < 12; ++i) {
                            fast_chroma_[i] = fast_chroma_[i] * 0.85f + norm_c[i] * 0.15f;
                            slow_chroma_[i] = slow_chroma_[i] * 0.992f + norm_c[i] * 0.008f;
                        }
                    }
                }
                if (spec_out.pitch_hz > 0.0f) {
                    work_.pitch_hz = spec_out.pitch_hz;
                    work_.pitch_norm = spec_out.pitch_norm;
                }
                work_.centroid = spec_out.centroid;
                work_.spectrum = spec_out.spectrum;
                work_.bands = spec_out.bands;
                work_.polyphony = chroma_polyphony(fast_chroma_);
            } else {
                for (float & v : work_.spectrum) {
                    v *= 0.75f;
                }
                for (float & v : work_.bands) {
                    v *= 0.75f;
                }
                work_.polyphony *= 0.8f;
            }
        }

        // Step 3: BPM / Chord / Key / Valence updates every 18 hops (~5 Hz).
        ++hops_;
        if (hops_ % 18 == 0) {
            if (const auto est = estimate_bpm()) {
                bpm_locked_ = (est->conf > 0.25f);
                if (bpm_locked_) {
                    push_bpm_hist(est->bpm);
                    const float med = median_bpm_hist();
                    if (smooth_bpm_ == 0.0f || std::abs(med - smooth_bpm_) > 8.0f) {
                        smooth_bpm_ = med;
                    } else {
                        smooth_bpm_ = smooth_bpm_ * 0.75f + med * 0.25f;
                    }
                }
            } else {
                bpm_locked_ = false;
            }

            TemplateMatch chord_match{-1, 0.0f, 0.0f};
            if (db > -45.0f) {
                chord_match = match_templates_with_valence(fast_chroma_, kMajTriad, kMinTriad);
            }
            if (chord_match.score > 0.45f) {
                chord_code_ = chord_match.code;
                chord_score_ = chord_match.score;
            } else {
                chord_code_ = -1;
                chord_score_ = 0.0f;
            }
            work_.valence = chord_match.valence;

            const TemplateMatch key_match = match_templates_with_valence(slow_chroma_, kMajKey, kMinKey);
            if (key_match.score > 0.35f &&
                (key_code_ == -1 ||
                 key_match.code == key_code_ ||
                 key_match.score > key_score_ + 0.06f)) {
                key_code_ = key_match.code;
                key_score_ = key_match.score;
            } else if (key_code_ != -1) {
                key_score_ *= 0.98f;
            }
        }

        // Step 4: Publish live PCM snapshot + telemetry every 2 hops (~47 Hz).
        if (hops_ % 2 == 0) {
            extract_triggered_scope(work_.pcm_scope);

            constexpr size_t kTailStart = kDspNChroma - 8;
            for (size_t i = 0; i < 8; ++i) {
                work_.raw_head[i] = ring_at(kTailStart + i);
            }

            work_.flux_trace.fill(0.0f);
            const size_t trace_start = (flux_count_ > kDspFluxTraceLen) ? (flux_count_ - kDspFluxTraceLen) : 0;
            const size_t slice_len = flux_count_ - trace_start;
            for (size_t i = 0; i < slice_len; ++i) {
                work_.flux_trace[kDspFluxTraceLen - slice_len + i] = flux_at(trace_start + i);
            }

            work_.seq = ++seq_;
            work_.sample_rate = sample_rate_;
            work_.tap_source = tap_source;
            work_.active = active_.load(std::memory_order_acquire);

            work_.db = db;
            work_.peak = peak;
            work_.flux = flux;
            work_.grit = grit;
            work_.crest_factor = crest_factor;
            work_.beat_phase = beat_phase_;

            work_.bpm = smooth_bpm_;
            work_.bpm_locked = bpm_locked_;
            work_.chord_code = chord_code_;
            work_.chord_score = chord_score_;
            work_.key_code = key_code_;
            work_.key_score = key_score_;

            work_.fast_chroma = fast_chroma_;
            work_.slow_chroma = slow_chroma_;

            const VizBinaryPacket packed = pack_viz_packet(work_);
            {
                std::lock_guard<std::mutex> pub_lock(publish_mutex_);
                published_ = work_;
                published_packet_ = packed;
            }
        }
    }

    void push_stereo(const float * stereo_interleaved, size_t num_frames, VizTapSource tap_source) {
        if (stereo_interleaved == nullptr || num_frames == 0) {
            return;
        }
        std::lock_guard<std::mutex> proc_lock(process_mutex_);
        size_t idx = 0;
        while (idx < num_frames) {
            const size_t space = kSampleRingCap - ring_count_;
            const size_t batch = std::min(space, num_frames - idx);
            for (size_t i = 0; i < batch; ++i) {
                const float l = stereo_interleaved[(idx + i) * 2];
                const float r = stereo_interleaved[(idx + i) * 2 + 1];
                const float cl = std::isfinite(l) ? l : 0.0f;
                const float cr = std::isfinite(r) ? r : 0.0f;
                push_sample(0.5f * (cl + cr));
            }
            idx += batch;
            while (ring_count_ >= kDspNChroma) {
                process_hop(tap_source);
                drain_hop();
            }
        }
    }

    void push_mono(const float * mono_samples, size_t num_samples, VizTapSource tap_source) {
        if (mono_samples == nullptr || num_samples == 0) {
            return;
        }
        std::lock_guard<std::mutex> proc_lock(process_mutex_);
        size_t idx = 0;
        while (idx < num_samples) {
            const size_t space = kSampleRingCap - ring_count_;
            const size_t batch = std::min(space, num_samples - idx);
            for (size_t i = 0; i < batch; ++i) {
                push_sample(mono_samples[idx + i]);
            }
            idx += batch;
            while (ring_count_ >= kDspNChroma) {
                process_hop(tap_source);
                drain_hop();
            }
        }
    }

    void set_active(bool active) noexcept {
        active_.store(active, std::memory_order_release);
    }

    VizTelemetry snapshot() const {
        VizTelemetry out;
        {
            std::lock_guard<std::mutex> pub_lock(publish_mutex_);
            out = published_;
        }
        out.active = active_.load(std::memory_order_acquire);
        return out;
    }

    VizBinaryPacket binary_snapshot() const {
        VizBinaryPacket out{};
        {
            std::lock_guard<std::mutex> pub_lock(publish_mutex_);
            out = published_packet_;
        }
        if (active_.load(std::memory_order_acquire)) {
            out.flags |= 2u;
        } else {
            out.flags &= ~2u;
        }
        return out;
    }
};

DspAnalyzer::DspAnalyzer(uint32_t sample_rate)
    : impl_(std::make_unique<Impl>(sample_rate)) {}

DspAnalyzer::~DspAnalyzer() = default;

void DspAnalyzer::reset(uint32_t sample_rate) {
    impl_->reset(sample_rate);
}

void DspAnalyzer::push_stereo(const float * stereo_interleaved, size_t num_frames, VizTapSource tap_source) {
    impl_->push_stereo(stereo_interleaved, num_frames, tap_source);
}

void DspAnalyzer::push_mono(const float * mono_samples, size_t num_samples, VizTapSource tap_source) {
    impl_->push_mono(mono_samples, num_samples, tap_source);
}

void DspAnalyzer::set_active(bool active) noexcept {
    impl_->set_active(active);
}

VizTelemetry DspAnalyzer::snapshot() const {
    return impl_->snapshot();
}

VizBinaryPacket DspAnalyzer::binary_snapshot() const {
    return impl_->binary_snapshot();
}

}  // namespace genjam
