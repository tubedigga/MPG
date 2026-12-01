// SPDX-License-Identifier: AGPL-3.0-only
// Micro-sound voice: huge pitch, looping envs, extreme loops. FX secondary.
#pragma once
#include "sample_glitch/sample_io.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>

namespace sg {

enum class LoopMode : uint8_t { OneShot, Forward, PingPong, Wrap, Scrub };
enum class AmpEnvMode : uint8_t { Adsr, LoopAd, LoopFull };
enum class FilterEnvMode : uint8_t { Off, Adsr, LoopAd, LoopFull };
// Pitch env: Off | one-shot exponential drop (kick-from-noise) | loopable segment (glitch).
enum class PitchEnvMode : uint8_t { Off, Decay, Loop };

// Clear cycle labels — never “loop one shot”.
inline const char* loop_mode_name(LoopMode m) {
    switch (m) {
    case LoopMode::OneShot: return "One-shot";
    case LoopMode::Forward: return "Fwd";
    case LoopMode::PingPong: return "Ping-pong";
    case LoopMode::Wrap: return "Wrap";
    case LoopMode::Scrub: return "Scrub";
    }
    return "?";
}

inline const char* amp_mode_name(AmpEnvMode m) {
    switch (m) {
    case AmpEnvMode::Adsr: return "ADSR";
    case AmpEnvMode::LoopAd: return "ENV LOOP AD";
    case AmpEnvMode::LoopFull: return "ENV LOOP";
    }
    return "?";
}

inline const char* filter_mode_name(FilterEnvMode m) {
    switch (m) {
    case FilterEnvMode::Off: return "off";
    case FilterEnvMode::Adsr: return "ADSR";
    case FilterEnvMode::LoopAd: return "loopAD";
    case FilterEnvMode::LoopFull: return "loopFull";
    }
    return "?";
}

inline const char* pitch_env_name(PitchEnvMode m) {
    switch (m) {
    case PitchEnvMode::Off: return "off";
    case PitchEnvMode::Decay: return "drop";
    case PitchEnvMode::Loop: return "loop";
    }
    return "?";
}

struct VoiceParams {
    float start = 0.f; // unit interval
    float end = 1.f;
    float loop_point = 0.f; // stock Trim K3 — loop return (unit interval)
    bool reverse = false;
    LoopMode loop_mode = LoopMode::OneShot;
    float loop_length_ms = 0.f;
    float filter_reso = 0.2f; // 0..1 resonance (Filter page K2)

    // Tune page: semi (−12..+12) / fine (±100¢) / octave (−6..+6). No duplicate knobs.
    float transpose_semitones = 0.f;
    float fine_cents = 0.f;
    float octave = 0.f;

    PitchEnvMode pitch_env_mode = PitchEnvMode::Off;
    float pitch_env_amount = 0.f;   // semitones at env peak (kick drop uses positive)
    float pitch_env_decay_ms = 45.f; // fast exponential drop
    float pitch_env_loop_ms = 80.f;  // loopable glitch segment

    AmpEnvMode amp_mode = AmpEnvMode::Adsr;
    float amp_attack_ms = 1.f;
    float amp_decay_ms = 80.f;
    float amp_sustain = 0.85f;
    float amp_release_ms = 40.f;
    float amp_loop_ms = 60.f; // legacy / step-lock hint; LoopFull uses real A/D/S/R

    FilterEnvMode filter_mode = FilterEnvMode::Off;
    float filter_base = 1.f;
    float filter_amount = 0.f;
    float filter_attack_ms = 5.f;
    float filter_decay_ms = 100.f;
    float filter_sustain = 0.5f;
    float filter_release_ms = 80.f;
    float filter_loop_ms = 90.f;

    float level = 0.9f;
    float delay_mix = 0.f;  // stub / secondary
    float reverb_mix = 0.f; // stub / secondary
};

inline float playback_rate(const VoiceParams& p, float pitch_env_semis = 0.f) {
    float semis = p.octave * 12.f + p.transpose_semitones + p.fine_cents / 100.f + pitch_env_semis;
    semis = std::clamp(semis, -72.f, 72.f);
    return std::exp2(semis / 12.f);
}

class Voice {
public:
    enum class AmpPhase : uint8_t { Attack, Decay, Sustain, Release };

    // Hold a shared_ptr so a service-thread sample swap cannot UAF the audio thread.
    // process() only reads an atomic raw pointer — never touches shared_ptr refcounts
    // on the audio thread (refcount races were a SIGSEGV reboot candidate).
    void note_on(std::shared_ptr<const LoadedSample> sample, const VoiceParams& params,
                 float velocity, unsigned host_sr) {
        sample_hold_ = std::move(sample);
        const LoadedSample* raw = (sample_hold_ && sample_hold_->ok()) ? sample_hold_.get() : nullptr;
        sample_ptr_.store(raw, std::memory_order_release);
        params_ = params;
        velocity_ = std::clamp(velocity, 0.f, 1.f);
        host_sr_ = host_sr ? host_sr : 44100;
        active_.store(raw != nullptr, std::memory_order_release);
        gate_ = raw != nullptr;
        age_ = 0;
        amp_phase_ = AmpPhase::Attack;
        amp_phase_pos_ = 0.f;
        amp_level_ = 0.f;
        filt_env_ = 0.f;
        filt_lp_ = 0.f;
        filt_bp_ = 0.f;
        last_cutoff01_ = std::clamp(params_.filter_base, 0.f, 1.f);
        dir_ = params_.reverse ? -1.f : 1.f;
        if (!raw) return;
        const float n = float(raw->mono.size());
        if (!(n > 1.f) || !std::isfinite(n)) {
            active_.store(false, std::memory_order_release);
            sample_ptr_.store(nullptr, std::memory_order_release);
            return;
        }
        const float start = std::clamp(params_.start, 0.f, 1.f);
        const float end = std::clamp(params_.end, 0.f, 1.f);
        pos_ = start * (n - 1.f);
        if (params_.loop_mode == LoopMode::Scrub && params_.loop_length_ms > 0.f) {
            float len = params_.loop_length_ms * 0.001f * float(raw->sample_rate ? raw->sample_rate : 44100);
            scrub_end_ = pos_ + std::max(1.f, len);
        } else {
            scrub_end_ = end * (n - 1.f);
        }
    }

    void note_off() {
        gate_ = false;
        if (amp_phase_ != AmpPhase::Release) {
            release_from_ = std::max(amp_level_, 1e-6f);
            amp_phase_ = AmpPhase::Release;
            amp_phase_pos_ = 0.f;
        }
    }

    // Soft-kill for voice steal / clip stop — frees the slot immediately.
    void force_stop() {
        gate_ = false;
        active_.store(false, std::memory_order_release);
        sample_ptr_.store(nullptr, std::memory_order_release);
    }

    uint32_t age() const { return age_; }

    // Live sound-design: push pad params into a playing voice without
    // retriggering (no pos/age/gate reset). Trim/pitch/filter read params_
    // every sample in process().
    void live_params(const VoiceParams& params) {
        params_ = params;
        if (params_.reverse)
            dir_ = -std::fabs(dir_ == 0.f ? 1.f : dir_);
        else if (dir_ < 0.f && params_.loop_mode != LoopMode::PingPong)
            dir_ = std::fabs(dir_ == 0.f ? 1.f : dir_);
    }

    bool active() const { return active_.load(std::memory_order_acquire); }

    float process() {
        if (!active_.load(std::memory_order_relaxed)) return 0.f;
        const LoadedSample* sample = sample_ptr_.load(std::memory_order_acquire);
        if (!sample || sample->mono.empty()) {
            active_.store(false, std::memory_order_release);
            return 0.f;
        }
        const auto& data = sample->mono;
        const float n = float(data.size());
        if (!(n > 1.f)) {
            active_.store(false, std::memory_order_release);
            return 0.f;
        }
        const float start = std::clamp(params_.start, 0.f, 1.f);
        const float end = std::clamp(params_.end, 0.f, 1.f);
        const float loop_u = std::clamp(params_.loop_point, 0.f, 1.f);
        const float a = start * (n - 1.f);
        const float b = end * (n - 1.f);
        float lo = std::min(a, b), hi = std::max(a, b);
        if (hi <= lo + 1.f) hi = std::min(n - 1.f, lo + 1.f);
        // Blue loop marker (Trim K3) — used by Fwd / Ping-pong / Wrap / Scrub.
        float loop_ret = std::clamp(loop_u * (n - 1.f), lo, hi);
        if (loop_ret >= hi - 0.5f) loop_ret = lo;

        const unsigned sr = sample->sample_rate ? sample->sample_rate : 44100;
        float rate = playback_rate(params_, pitch_envelope_semis())
            * float(sr) / float(host_sr_ ? host_sr_ : 44100);
        if (!std::isfinite(rate)) rate = 1.f;
        pos_ += dir_ * rate;

        // Sample loop mode ONLY — never consults launch mode or amp env mode.
        switch (params_.loop_mode) {
        case LoopMode::OneShot:
            if (dir_ > 0 && pos_ >= hi) { active_.store(false, std::memory_order_release); return 0.f; }
            if (dir_ < 0 && pos_ <= lo) { active_.store(false, std::memory_order_release); return 0.f; }
            break;
        case LoopMode::Forward:
            // Play to end, jump to loop marker (not always start).
            if (pos_ > hi) pos_ = loop_ret;
            if (pos_ < loop_ret) pos_ = loop_ret;
            break;
        case LoopMode::PingPong: {
            // Bounce between loop marker and end — loop point must matter.
            const float ping_lo = loop_ret;
            if (pos_ >= hi) { pos_ = hi; dir_ = -std::fabs(dir_ == 0.f ? 1.f : dir_); }
            if (pos_ <= ping_lo) { pos_ = ping_lo; dir_ = std::fabs(dir_ == 0.f ? 1.f : dir_); }
            break;
        }
        case LoopMode::Wrap: {
            // Continuous fractional wrap in [loop_ret, hi] — not a one-shot stop.
            float span = hi - loop_ret;
            if (span < 1.f) span = std::max(1.f, hi - lo);
            if (pos_ > hi) {
                pos_ = loop_ret + std::fmod(pos_ - hi, span);
                if (pos_ < loop_ret) pos_ = loop_ret;
            } else if (pos_ < loop_ret) {
                pos_ = hi - std::fmod(loop_ret - pos_, span);
                if (pos_ > hi) pos_ = hi;
            }
            break;
        }
        case LoopMode::Scrub: {
            // Micro-loop from loop marker for loop_length_ms (default 40 ms).
            const float len_ms = params_.loop_length_ms > 1.f ? params_.loop_length_ms : 40.f;
            const float win = std::max(1.f, len_ms * 0.001f * float(sr));
            float s_lo = loop_ret;
            float s_hi = std::min(hi, s_lo + win);
            if (s_hi <= s_lo + 1.f) s_hi = std::min(n - 1.f, s_lo + 1.f);
            scrub_end_ = s_hi;
            if (pos_ > s_hi) pos_ = s_lo + std::fmod(pos_ - s_hi, std::max(1.f, s_hi - s_lo));
            if (pos_ < s_lo) pos_ = s_lo;
            break;
        }
        }

        if (!std::isfinite(pos_)) {
            active_.store(false, std::memory_order_release);
            return 0.f;
        }

        float idx = std::clamp(pos_, 0.f, n - 1.f);
        unsigned i0 = unsigned(idx);
        if (i0 >= data.size()) {
            active_.store(false, std::memory_order_release);
            return 0.f;
        }
        unsigned i1 = std::min(i0 + 1u, unsigned(data.size() - 1));
        float frac = idx - float(i0);
        float s = data[i0] + (data[i1] - data[i0]) * frac;

        float amp = amp_envelope();
        const float cutoff01 = filter_cutoff01();
        s = apply_resonant_lp(s, cutoff01);

        age_++;
        // Envelope silence ends the voice. Sample OneShot also ends above.
        // Gate alone must not keep a silent zombie voice forever.
        if (amp < 1e-4f && amp_phase_ != AmpPhase::Attack && amp_phase_ != AmpPhase::Decay)
            active_.store(false, std::memory_order_release);
        return s * amp * params_.level * velocity_;
    }

    // Live cutoff (0..1) after envelope — for mid-status sweep viz.
    float live_cutoff01() const { return last_cutoff01_; }

private:
    // Envelope loop ONLY — independent of sample LoopMode and launch ONE SHOT/NOTE ON.
    // LoopAd: A→D→A… while gated (sustain = decay floor; audible even at 0→tiny).
    // LoopFull: A→D→R→A… while gated (sustain = decay target into release).
    // Adsr: A→D→S while gated; Release on note_off. No sustain-level hacks.
    float amp_envelope() {
        const float sr = float(host_sr_ ? host_sr_ : 44100);
        auto ms = [&](float m) { return std::max(1.f, m * 0.001f * sr); };
        const float atk = ms(params_.amp_attack_ms);
        const float dec = ms(params_.amp_decay_ms);
        const float rel = ms(params_.amp_release_ms);
        const float sustain = std::clamp(params_.amp_sustain, 0.f, 1.f);
        const bool env_loop = params_.amp_mode == AmpEnvMode::LoopAd
            || params_.amp_mode == AmpEnvMode::LoopFull;

        if (!gate_ && amp_phase_ != AmpPhase::Release) {
            amp_phase_ = AmpPhase::Release;
            amp_phase_pos_ = 0.f;
            release_from_ = std::max(amp_level_, 1e-6f);
        }

        amp_phase_pos_ += 1.f;

        switch (amp_phase_) {
        case AmpPhase::Attack: {
            amp_level_ = std::min(1.f, amp_phase_pos_ / atk);
            if (amp_phase_pos_ >= atk) {
                amp_phase_ = AmpPhase::Decay;
                amp_phase_pos_ = 0.f;
            }
            break;
        }
        case AmpPhase::Decay: {
            const float t = std::min(1.f, amp_phase_pos_ / dec);
            amp_level_ = 1.f - t * (1.f - sustain);
            if (amp_phase_pos_ >= dec) {
                if (params_.amp_mode == AmpEnvMode::LoopAd) {
                    amp_phase_ = AmpPhase::Attack;
                    amp_phase_pos_ = 0.f;
                } else if (params_.amp_mode == AmpEnvMode::LoopFull) {
                    amp_phase_ = AmpPhase::Release;
                    amp_phase_pos_ = 0.f;
                    release_from_ = std::max(amp_level_, 1e-6f);
                } else {
                    amp_phase_ = AmpPhase::Sustain;
                    amp_phase_pos_ = 0.f;
                    amp_level_ = sustain;
                }
            }
            break;
        }
        case AmpPhase::Sustain:
            // Live amp_mode switch into a looping shape must leave Sustain.
            if (params_.amp_mode == AmpEnvMode::LoopAd) {
                amp_phase_ = AmpPhase::Attack;
                amp_phase_pos_ = 0.f;
            } else if (params_.amp_mode == AmpEnvMode::LoopFull) {
                amp_phase_ = AmpPhase::Release;
                amp_phase_pos_ = 0.f;
                release_from_ = std::max(amp_level_, 1e-6f);
            } else {
                amp_level_ = sustain;
            }
            break;
        case AmpPhase::Release: {
            const float t = std::min(1.f, amp_phase_pos_ / rel);
            amp_level_ = release_from_ * (1.f - t);
            if (amp_phase_pos_ >= rel || amp_level_ < 1e-4f) {
                if (env_loop && gate_) {
                    amp_phase_ = AmpPhase::Attack;
                    amp_phase_pos_ = 0.f;
                    amp_level_ = 0.f;
                } else {
                    amp_level_ = 0.f;
                }
            }
            break;
        }
        }
        return amp_level_;
    }

    // Pitch envelope in semitones (added on top of Tune page pitch).
    float pitch_envelope_semis() {
        if (params_.pitch_env_mode == PitchEnvMode::Off || params_.pitch_env_amount == 0.f)
            return 0.f;
        const float sr = float(host_sr_ ? host_sr_ : 44100);
        const float amt = params_.pitch_env_amount;
        if (params_.pitch_env_mode == PitchEnvMode::Decay) {
            // Fast exponential drop — kick-from-noise / tom pitch.
            const float tau = std::max(1.f, params_.pitch_env_decay_ms * 0.001f * sr);
            return amt * std::exp(-float(age_) / tau);
        }
        // Loopable segment: decaying saw that retriggers (glitch stutter pitch).
        const float cycle = std::max(1.f, params_.pitch_env_loop_ms * 0.001f * sr);
        const float phase = std::fmod(float(age_), cycle) / cycle;
        const float decay_shape = std::exp(-phase * 4.5f);
        return amt * decay_shape;
    }

    // Filter envelope → absolute cutoff 0..1 (expo-mapped to Hz in apply_resonant_lp).
    float filter_cutoff01() {
        const float base = std::clamp(params_.filter_base, 0.f, 1.f);
        const float amt = std::clamp(params_.filter_amount, 0.f, 1.f);
        if (params_.filter_mode == FilterEnvMode::Off) {
            last_cutoff01_ = base;
            return base;
        }
        const float sr = float(host_sr_ ? host_sr_ : 44100);
        float env = 0.f;
        if (params_.filter_mode == FilterEnvMode::Adsr) {
            auto ms = [&](float m) { return std::max(1.f, m * 0.001f * sr); };
            float atk = ms(params_.filter_attack_ms);
            float dec = ms(params_.filter_decay_ms);
            float rel = ms(params_.filter_release_ms);
            if (gate_) {
                if (age_ < atk) filt_env_ = float(age_) / atk;
                else if (age_ < atk + dec) {
                    float t = (float(age_) - atk) / dec;
                    filt_env_ = 1.f - t * (1.f - params_.filter_sustain);
                } else filt_env_ = params_.filter_sustain;
            } else {
                filt_env_ *= std::exp(-1.f / rel);
            }
            env = filt_env_;
        } else {
            // LoopAd / LoopFull — audible sweeping envelope for glitch textures.
            float cycle = std::max(1.f, params_.filter_loop_ms * 0.001f * sr);
            float phase = std::fmod(float(age_), cycle) / cycle;
            if (params_.filter_mode == FilterEnvMode::LoopAd) {
                env = phase < 0.35f ? phase / 0.35f : 1.f - (phase - 0.35f) / 0.65f;
            } else {
                if (phase < 0.2f) env = phase / 0.2f;
                else if (phase < 0.55f) env = 1.f - (phase - 0.2f) / 0.35f * (1.f - params_.filter_sustain);
                else if (phase < 0.8f) env = params_.filter_sustain;
                else env = params_.filter_sustain * (1.f - (phase - 0.8f) / 0.2f);
            }
            if (!gate_) env *= 0.92f;
            filt_env_ = env;
        }
        // Env opens upward from base by amount (stock-ish: depth = how far env travels).
        last_cutoff01_ = std::clamp(base + amt * env * (1.f - base), 0.f, 1.f);
        return last_cutoff01_;
    }

    // Chamberlin-ish 2-pole resonant LP — cutoff and Q are actually audible.
    float apply_resonant_lp(float input, float cutoff01) {
        const float sr = float(host_sr_ ? host_sr_ : 44100);
        const float reso = std::clamp(params_.filter_reso, 0.f, 1.f);
        // Bypass only when fully open and no resonance — otherwise always filter.
        if (cutoff01 >= 0.995f && reso < 0.02f) {
            filt_lp_ = input;
            filt_bp_ = 0.f;
            return input;
        }
        // Expo map 0..1 → ~40 Hz .. ~18 kHz (Nyquist-limited).
        const float ny = 0.45f * sr;
        const float hz = 40.f * std::exp2(std::clamp(cutoff01, 0.f, 1.f) * std::log2(ny / 40.f));
        float f = 2.f * std::sin(3.14159265f * std::min(hz, ny) / sr);
        f = std::clamp(f, 0.0005f, 1.f);
        // Higher reso → less damping (self-osc near 1).
        const float q = 1.f - 0.92f * reso;
        filt_bp_ += f * (input - (filt_lp_ + q * filt_bp_));
        filt_lp_ += f * filt_bp_;
        // Soft clip the resonant peak so high Q stays musical, not NaN.
        float out = filt_lp_;
        if (out > 1.5f) out = 1.5f;
        else if (out < -1.5f) out = -1.5f;
        if (!std::isfinite(out) || !std::isfinite(filt_lp_) || !std::isfinite(filt_bp_)) {
            filt_lp_ = 0.f;
            filt_bp_ = 0.f;
            return 0.f;
        }
        return out;
    }

    std::shared_ptr<const LoadedSample> sample_hold_;
    std::atomic<const LoadedSample*> sample_ptr_ {nullptr};
    VoiceParams params_ {};
    float velocity_ = 1.f;
    unsigned host_sr_ = 44100;
    std::atomic<bool> active_ {false};
    bool gate_ = false;
    float pos_ = 0.f;
    float scrub_end_ = 0.f;
    float dir_ = 1.f;
    uint32_t age_ = 0;
    AmpPhase amp_phase_ = AmpPhase::Attack;
    float amp_phase_pos_ = 0.f;
    float amp_level_ = 0.f;
    float release_from_ = 0.f;
    float filt_env_ = 0.f;
    float filt_lp_ = 0.f;
    float filt_bp_ = 0.f;
    float last_cutoff01_ = 1.f;
};

} // namespace sg
