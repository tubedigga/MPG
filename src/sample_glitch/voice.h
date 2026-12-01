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

inline const char* loop_mode_name(LoopMode m) {
    switch (m) {
    case LoopMode::OneShot: return "one-shot";
    case LoopMode::Forward: return "forward";
    case LoopMode::PingPong: return "ping-pong";
    case LoopMode::Wrap: return "wrap";
    case LoopMode::Scrub: return "scrub";
    }
    return "?";
}

inline const char* amp_mode_name(AmpEnvMode m) {
    switch (m) {
    case AmpEnvMode::Adsr: return "ADSR";
    case AmpEnvMode::LoopAd: return "loopAD";
    case AmpEnvMode::LoopFull: return "loopFull";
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

struct VoiceParams {
    float start = 0.f; // unit interval
    float end = 1.f;
    float loop_point = 0.f; // stock Trim K3 — loop return (unit interval)
    bool reverse = false;
    LoopMode loop_mode = LoopMode::OneShot;
    float loop_length_ms = 0.f;
    float filter_reso = 0.2f; // 0..1 resonance (Filter page K2)

    float transpose_semitones = 0.f; // ±72 intentional
    float fine_cents = 0.f;

    AmpEnvMode amp_mode = AmpEnvMode::Adsr;
    float amp_attack_ms = 1.f;
    float amp_decay_ms = 80.f;
    float amp_sustain = 0.85f;
    float amp_release_ms = 40.f;
    float amp_loop_ms = 60.f;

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

inline float playback_rate(const VoiceParams& p) {
    float semis = std::clamp(p.transpose_semitones + p.fine_cents / 100.f, -72.f, 72.f);
    return std::exp2(semis / 12.f);
}

class Voice {
public:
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
        env_phase_ = 0.f;
        amp_level_ = 0.f;
        filt_state_ = 0.f;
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

    void note_off() { gate_ = false; }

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
        float b = end * (n - 1.f);
        if (params_.loop_mode == LoopMode::Scrub) b = scrub_end_;

        float lo = std::min(a, b), hi = std::max(a, b);
        if (hi <= lo + 1.f) hi = std::min(n - 1.f, lo + 1.f);
        // Stock loop return point (between start/end); live-editable via Trim K3.
        float loop_ret = std::clamp(loop_u * (n - 1.f), lo, hi);

        const unsigned sr = sample->sample_rate ? sample->sample_rate : 44100;
        float rate = playback_rate(params_) * float(sr) / float(host_sr_ ? host_sr_ : 44100);
        if (!std::isfinite(rate)) rate = 1.f;
        pos_ += dir_ * rate;

        switch (params_.loop_mode) {
        case LoopMode::OneShot:
            if (dir_ > 0 && pos_ >= hi) { active_.store(false, std::memory_order_release); return 0.f; }
            if (dir_ < 0 && pos_ <= lo) { active_.store(false, std::memory_order_release); return 0.f; }
            break;
        case LoopMode::Forward:
        case LoopMode::Scrub:
            if (pos_ > hi) pos_ = loop_ret;
            if (pos_ < lo) pos_ = hi;
            break;
        case LoopMode::PingPong:
            if (pos_ >= hi) { pos_ = hi; dir_ = -std::fabs(dir_); }
            if (pos_ <= lo) { pos_ = lo; dir_ = std::fabs(dir_); }
            break;
        case LoopMode::Wrap:
            if (end >= start) {
                if (pos_ > hi) pos_ = loop_ret;
                if (pos_ < lo) pos_ = hi;
            } else {
                if (pos_ >= n) pos_ -= n;
                if (pos_ < 0) pos_ += n;
            }
            break;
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
        float cutoff = filter_envelope();
        // Mild resonance: blend a bit of feedback around the one-pole LP.
        const float reso = std::clamp(params_.filter_reso, 0.f, 1.f);
        float coeff = std::clamp(cutoff * cutoff * (1.f - 0.35f * reso), 0.001f, 1.f);
        filt_state_ += coeff * (s - filt_state_);
        s = filt_state_ + reso * 0.35f * (filt_state_ - s);

        age_++;
        if (!gate_ && amp < 1e-4f) active_.store(false, std::memory_order_release);
        return s * amp * params_.level * velocity_;
    }

private:
    float amp_envelope() {
        const float sr = float(host_sr_ ? host_sr_ : 44100);
        auto ms = [&](float m) { return std::max(1.f, m * 0.001f * sr); };
        if (params_.amp_mode == AmpEnvMode::LoopAd || params_.amp_mode == AmpEnvMode::LoopFull) {
            float cycle = ms(params_.amp_loop_ms);
            float phase = std::fmod(float(age_), cycle) / cycle;
            if (params_.amp_mode == AmpEnvMode::LoopAd) {
                amp_level_ = phase < 0.3f ? phase / 0.3f : 1.f - (phase - 0.3f) / 0.7f;
            } else {
                if (phase < 0.2f) amp_level_ = phase / 0.2f;
                else if (phase < 0.5f) amp_level_ = 1.f - (phase - 0.2f) / 0.3f * (1.f - params_.amp_sustain);
                else if (phase < 0.75f) amp_level_ = params_.amp_sustain;
                else amp_level_ = params_.amp_sustain * (1.f - (phase - 0.75f) / 0.25f);
            }
            if (!gate_) amp_level_ *= 0.95f;
            return amp_level_;
        }
        float atk = ms(params_.amp_attack_ms);
        float dec = ms(params_.amp_decay_ms);
        float rel = ms(params_.amp_release_ms);
        if (gate_) {
            if (age_ < atk) amp_level_ = float(age_) / atk;
            else if (age_ < atk + dec) {
                float t = (float(age_) - atk) / dec;
                amp_level_ = 1.f - t * (1.f - params_.amp_sustain);
            } else amp_level_ = params_.amp_sustain;
        } else {
            amp_level_ *= std::exp(-1.f / rel);
        }
        return amp_level_;
    }

    float filter_envelope() {
        if (params_.filter_mode == FilterEnvMode::Off)
            return params_.filter_base;
        const float sr = float(host_sr_ ? host_sr_ : 44100);
        float cycle = std::max(1.f, params_.filter_loop_ms * 0.001f * sr);
        float phase = std::fmod(float(age_), cycle) / cycle;
        float env = phase < 0.5f ? phase * 2.f : 2.f - phase * 2.f;
        if (params_.filter_mode == FilterEnvMode::Adsr) {
            float atk = std::max(1.f, params_.filter_attack_ms * 0.001f * sr);
            env = gate_ ? std::min(1.f, float(age_) / atk) : amp_level_;
        }
        return std::clamp(params_.filter_base + params_.filter_amount * env, 0.f, 1.f);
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
    float env_phase_ = 0.f;
    float amp_level_ = 0.f;
    float filt_state_ = 0.f;
};

} // namespace sg
