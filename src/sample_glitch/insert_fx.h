// SPDX-License-Identifier: AGPL-3.0-only
// Per-pad insert FX chain for Knob FX assign page (Ash).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace sg {

constexpr unsigned k_insert_slots = 4;

// Raw ids are stable. Do not renumber: a slot stores this byte (undo frames,
// and any project that kept the id). Chorus stays 6 and Ring stays 7.
// 3 was Crush. 5 was Decimate. Neither stays in the catalog.
enum class InsertFx : uint8_t {
    Off = 0,
    Delay = 1,
    Reverb = 2,
    Sample = 3, // legacy Crush id — old Crush slots are Sample
    Drive = 4,
    // 5 was Decimate. Not an enumerator. See insert_fx_from_raw.
    Chorus = 6,
    Ring = 7,
};

static_assert(uint8_t(InsertFx::Delay) == 1, "do not renumber insert ids");
static_assert(uint8_t(InsertFx::Reverb) == 2, "do not renumber insert ids");
static_assert(uint8_t(InsertFx::Sample) == 3, "Sample keeps the old Crush id");
static_assert(uint8_t(InsertFx::Drive) == 4, "do not renumber insert ids");
static_assert(uint8_t(InsertFx::Chorus) == 6, "do not renumber insert ids");
static_assert(uint8_t(InsertFx::Ring) == 7, "do not renumber insert ids");

// Retired Decimate id. Reading it must not crash and must not become Chorus.
constexpr uint8_t k_insert_fx_legacy_decimate = 5;

// Old Crush (3) is Sample because that byte is the Sample enumerator.
// Old Decimate (5) is also Sample: it was the other sample-rate entry, its
// mix/rate knobs still mean mix/rate, and the hold is bounded so it cannot
// blow up. The old SMOOTH control is ignored (that blend was the fake part).
// Any other unknown byte is Off (empty bypass) so a corrupt id cannot crash.
inline InsertFx insert_fx_from_raw(uint8_t raw) {
    switch (raw) {
    case 0: return InsertFx::Off;
    case 1: return InsertFx::Delay;
    case 2: return InsertFx::Reverb;
    case 3: return InsertFx::Sample;
    case 4: return InsertFx::Drive;
    case k_insert_fx_legacy_decimate: return InsertFx::Sample;
    case 6: return InsertFx::Chorus;
    case 7: return InsertFx::Ring;
    default: return InsertFx::Off;
    }
}

// Wheel order. The retired id 5 is not a row.
inline constexpr InsertFx k_insert_fx_catalog[] = {
    InsertFx::Off,
    InsertFx::Delay,
    InsertFx::Reverb,
    InsertFx::Sample,
    InsertFx::Drive,
    InsertFx::Chorus,
    InsertFx::Ring,
};
inline constexpr unsigned k_insert_fx_catalog_count =
    sizeof(k_insert_fx_catalog) / sizeof(k_insert_fx_catalog[0]);

inline InsertFx insert_fx_catalog_at(unsigned index) {
    return k_insert_fx_catalog[index % k_insert_fx_catalog_count];
}

inline int insert_fx_catalog_index(InsertFx t) {
    const InsertFx n = insert_fx_from_raw(uint8_t(t));
    for (unsigned i = 0; i < k_insert_fx_catalog_count; ++i)
        if (k_insert_fx_catalog[i] == n) return int(i);
    return 0;
}

// Sample RATE knob. 1 = engine sample rate (hold of one sample).
// 0 = a few hundred hertz, so aliasing is obvious. Logarithmic in between.
// No lowpass and no interpolation anywhere on this control.
constexpr float k_sample_insert_min_hz = 200.f;

inline float sample_insert_rate_hz(float rate01, unsigned sr) {
    const unsigned use = sr ? sr : 44100u;
    const float fs = float(use);
    const float lo = std::min(k_sample_insert_min_hz, fs);
    const float t = std::clamp(rate01, 0.f, 1.f);
    if (!(fs > lo)) return fs;
    if (t <= 0.f) return lo;
    if (t >= 1.f) return fs;
    return lo * std::exp(t * std::log(fs / lo));
}

// Integer zero-order-hold length in input samples. 1 = transparent at full mix.
inline unsigned sample_insert_hold(float rate01, unsigned sr) {
    const unsigned use = sr ? sr : 44100u;
    const float fs = float(use);
    const float hz = sample_insert_rate_hz(rate01, use);
    if (!(hz > 0.f) || hz >= fs - 0.5f) return 1u;
    long hold = std::lround(double(fs) / double(hz));
    if (hold < 1) return 1u;
    if (hold > long(use)) return use;
    return unsigned(hold);
}

inline const char* insert_fx_name(InsertFx t) {
    switch (insert_fx_from_raw(uint8_t(t))) {
    case InsertFx::Off: return "OFF";
    case InsertFx::Delay: return "DELAY";
    case InsertFx::Reverb: return "REVERB";
    case InsertFx::Sample: return "SAMPLE";
    case InsertFx::Drive: return "DRIVE";
    case InsertFx::Chorus: return "CHORUS";
    case InsertFx::Ring: return "RING";
    default: return "OFF";
    }
}

inline const char* insert_fx_chip(InsertFx t) {
    switch (insert_fx_from_raw(uint8_t(t))) {
    case InsertFx::Off: return "---";
    case InsertFx::Delay: return "DLY";
    case InsertFx::Reverb: return "RVB";
    case InsertFx::Sample: return "SMP";
    case InsertFx::Drive: return "DRV";
    case InsertFx::Chorus: return "CHO";
    case InsertFx::Ring: return "RNG";
    default: return "---";
    }
}

// Knob labels for the selected insert (K1/K2/K3).
inline void insert_fx_knob_names(InsertFx t, const char*& a, const char*& b, const char*& c) {
    switch (insert_fx_from_raw(uint8_t(t))) {
    case InsertFx::Delay: a = "MIX"; b = "TIME"; c = "FB"; return;
    case InsertFx::Reverb: a = "MIX"; b = "SIZE"; c = "DAMP"; return;
    case InsertFx::Sample: a = "MIX"; b = "RATE"; c = "—"; return;
    case InsertFx::Drive: a = "MIX"; b = "GAIN"; c = "TONE"; return;
    case InsertFx::Chorus: a = "MIX"; b = "RATE"; c = "DEPTH"; return;
    case InsertFx::Ring: a = "MIX"; b = "FREQ"; c = "AMT"; return;
    default: a = "—"; b = "—"; c = "—"; return;
    }
}

struct InsertSlot {
    InsertFx type = InsertFx::Off;
    float a = 0.35f; // usually wet/mix
    float b = 0.35f;
    float c = 0.25f;
};

// Lightweight per-pad DSP for the 4-slot chain (audio thread).
struct InsertChain {
    static constexpr unsigned k_delay_len = 24000; // ~0.5s @ 48k
    std::array<float, k_delay_len> delay_buf {};
    unsigned delay_wr = 0;
    float rvb_a = 0.f, rvb_b = 0.f, rvb_c = 0.f, rvb_d = 0.f;
    float sample_hold = 0.f;
    unsigned sample_count = 0;    // countdown; 0 grabs on this sample
    unsigned sample_hold_len = 0; // last hold, so a rate edit retriggers
    float chorus_phase = 0.f;
    float ring_phase = 0.f;
    float lp = 0.f;

    void reset() {
        delay_buf.fill(0.f);
        delay_wr = 0;
        rvb_a = rvb_b = rvb_c = rvb_d = 0.f;
        sample_hold = 0.f;
        sample_count = 0;
        sample_hold_len = 0;
        chorus_phase = 0.f;
        ring_phase = 0.f;
        lp = 0.f;
    }

    float process_slot(float x, const InsertSlot& slot, unsigned sr) {
        const InsertFx type = insert_fx_from_raw(uint8_t(slot.type));
        if (type == InsertFx::Off) return x;
        const float mix = std::clamp(slot.a, 0.f, 1.f);
        const float p2 = std::clamp(slot.b, 0.f, 1.f);
        const float p3 = std::clamp(slot.c, 0.f, 1.f);
        float wet = x;
        const float rate = float(sr ? sr : 44100);

        switch (type) {
        case InsertFx::Delay: {
            const unsigned max_d = k_delay_len - 2;
            const unsigned d = 1u + unsigned(p2 * float(max_d));
            const unsigned rd = (delay_wr + k_delay_len - d) % k_delay_len;
            wet = delay_buf[rd];
            delay_buf[delay_wr] = x + wet * (p3 * 0.85f);
            delay_wr = (delay_wr + 1u) % k_delay_len;
            break;
        }
        case InsertFx::Reverb: {
            // Multi-tap delay + damped feedback. Cheap metallic ring — keep it.
            // SIZE = tap spacing / feedback; DAMP = HF absorb on the return.
            // Coherent loop gain is 1.512*fb (4 taps * 0.28 * 1.35 makeup).
            // Uncapped fb reaches 0.87 at full Size (loop ~ 1.32): the delay
            // line runs away to Inf, the one-pole becomes NaN, and full mix
            // stays silent. Cap feedback under unity. Tap times still follow Size.
            const float size = p2;
            const float damp = 0.15f + p3 * 0.8f;
            constexpr float k_makeup = 1.35f;
            constexpr float k_coherent = 0.28f * 4.f * k_makeup; // 1.512
            const float fb = std::min(0.42f + size * 0.45f, 0.90f / k_coherent);
            const unsigned d1 = 900u + unsigned(size * 1800.f);
            const unsigned d2 = 1400u + unsigned(size * 2600.f);
            const unsigned d3 = 2100u + unsigned(size * 3600.f);
            const unsigned d4 = 2900u + unsigned(size * 4800.f);
            auto tap = [&](unsigned d) {
                return delay_buf[(delay_wr + k_delay_len - (d % (k_delay_len - 1u) + 1u))
                                 % k_delay_len];
            };
            const float sum = 0.28f * (tap(d1) + tap(d2) + tap(d3) + tap(d4));
            // One-pole damp on the return so SIZE/DAMP are hearable.
            rvb_a += (1.f - damp) * (sum - rvb_a);
            wet = rvb_a * k_makeup; // slight makeup so mid MIX is clearly wet
            delay_buf[delay_wr] = x + wet * fb;
            delay_wr = (delay_wr + 1u) % k_delay_len;
            break;
        }
        case InsertFx::Sample: {
            // Zero-order hold. The output stays on one input value until the
            // next sample instant. No interpolation, no lowpass, no anti-alias.
            // The aliases are the effect. Knob C is unused on purpose.
            const unsigned hold = sample_insert_hold(p2, sr ? sr : 44100u);
            if (sample_count == 0 || hold != sample_hold_len) {
                sample_hold = x;
                sample_count = hold;
                sample_hold_len = hold;
            }
            wet = sample_hold;
            if (sample_count > 0) --sample_count;
            break;
        }
        case InsertFx::Drive: {
            const float g = 1.f + p2 * 12.f;
            wet = std::tanh(x * g);
            lp = lp + (0.15f + p3 * 0.8f) * (wet - lp);
            wet = lp;
            break;
        }
        case InsertFx::Chorus: {
            chorus_phase += (0.1f + p2 * 3.5f) / rate;
            if (chorus_phase > 1.f) chorus_phase -= 1.f;
            const float mod = 0.5f + 0.5f * std::sin(chorus_phase * 6.2831853f);
            const unsigned d = 40u + unsigned(mod * p3 * 400.f);
            const unsigned rd = (delay_wr + k_delay_len - d) % k_delay_len;
            wet = delay_buf[rd];
            delay_buf[delay_wr] = x;
            delay_wr = (delay_wr + 1u) % k_delay_len;
            break;
        }
        case InsertFx::Ring: {
            ring_phase += (20.f + p2 * 800.f) / rate;
            if (ring_phase > 1.f) ring_phase -= std::floor(ring_phase);
            const float osc = std::sin(ring_phase * 6.2831853f);
            wet = x * (1.f - p3 + p3 * osc);
            break;
        }
        default:
            return x;
        }
        return x * (1.f - mix) + wet * mix;
    }

    float process(float x, const std::array<InsertSlot, k_insert_slots>& slots, unsigned sr) {
        float y = x;
        for (const auto& s : slots) y = process_slot(y, s, sr);
        return y;
    }
};

} // namespace sg
