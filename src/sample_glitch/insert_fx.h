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

enum class InsertFx : uint8_t {
    Off = 0,
    Delay,
    Reverb,
    Crush,
    Drive,
    Decimate,
    Chorus,
    Ring,
    Count
};

inline const char* insert_fx_name(InsertFx t) {
    switch (t) {
    case InsertFx::Off: return "OFF";
    case InsertFx::Delay: return "DELAY";
    case InsertFx::Reverb: return "REVERB";
    case InsertFx::Crush: return "CRUSH";
    case InsertFx::Drive: return "DRIVE";
    case InsertFx::Decimate: return "DECIM";
    case InsertFx::Chorus: return "CHORUS";
    case InsertFx::Ring: return "RING";
    default: return "?";
    }
}

inline const char* insert_fx_chip(InsertFx t) {
    switch (t) {
    case InsertFx::Off: return "---";
    case InsertFx::Delay: return "DLY";
    case InsertFx::Reverb: return "RVB";
    case InsertFx::Crush: return "CRU";
    case InsertFx::Drive: return "DRV";
    case InsertFx::Decimate: return "DEC";
    case InsertFx::Chorus: return "CHO";
    case InsertFx::Ring: return "RNG";
    default: return "?";
    }
}

// Knob labels for the selected insert (K1/K2/K3).
inline void insert_fx_knob_names(InsertFx t, const char*& a, const char*& b, const char*& c) {
    switch (t) {
    case InsertFx::Delay: a = "MIX"; b = "TIME"; c = "FB"; return;
    case InsertFx::Reverb: a = "MIX"; b = "SIZE"; c = "DAMP"; return;
    case InsertFx::Crush: a = "MIX"; b = "BITS"; c = "RATE"; return;
    case InsertFx::Drive: a = "MIX"; b = "GAIN"; c = "TONE"; return;
    case InsertFx::Decimate: a = "MIX"; b = "RATE"; c = "SMOOTH"; return;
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
    float crush_hold = 0.f;
    unsigned crush_count = 0;
    float decim_hold = 0.f;
    unsigned decim_count = 0;
    float chorus_phase = 0.f;
    float ring_phase = 0.f;
    float lp = 0.f;

    void reset() {
        delay_buf.fill(0.f);
        delay_wr = 0;
        rvb_a = rvb_b = rvb_c = rvb_d = 0.f;
        crush_hold = 0.f;
        crush_count = 0;
        decim_hold = 0.f;
        decim_count = 0;
        chorus_phase = 0.f;
        ring_phase = 0.f;
        lp = 0.f;
    }

    float process_slot(float x, const InsertSlot& slot, unsigned sr) {
        if (slot.type == InsertFx::Off) return x;
        const float mix = std::clamp(slot.a, 0.f, 1.f);
        const float p2 = std::clamp(slot.b, 0.f, 1.f);
        const float p3 = std::clamp(slot.c, 0.f, 1.f);
        float wet = x;
        const float rate = float(sr ? sr : 44100);

        switch (slot.type) {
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
            // Four cheap comb-ish feedbacks (glitchy room, not a studio verb).
            const float fb = 0.55f + p2 * 0.35f;
            const float damp = 0.2f + p3 * 0.7f;
            rvb_a = damp * rvb_a + (1.f - damp) * (x + rvb_d * fb * 0.7f);
            rvb_b = damp * rvb_b + (1.f - damp) * (x + rvb_a * fb);
            rvb_c = damp * rvb_c + (1.f - damp) * (x + rvb_b * fb * 0.85f);
            rvb_d = damp * rvb_d + (1.f - damp) * (x + rvb_c * fb * 0.6f);
            wet = 0.25f * (rvb_a + rvb_b + rvb_c + rvb_d);
            break;
        }
        case InsertFx::Crush: {
            const int bits = 2 + int(p2 * 10.f);
            const float levels = float(1 << bits);
            const unsigned hold = 1u + unsigned(p3 * 48.f);
            if (crush_count == 0) {
                crush_hold = std::round(x * levels) / levels;
                crush_count = hold;
            } else {
                --crush_count;
            }
            wet = crush_hold;
            break;
        }
        case InsertFx::Drive: {
            const float g = 1.f + p2 * 12.f;
            wet = std::tanh(x * g);
            lp = lp + (0.15f + p3 * 0.8f) * (wet - lp);
            wet = lp;
            break;
        }
        case InsertFx::Decimate: {
            const unsigned hold = 1u + unsigned(p2 * 64.f);
            if (decim_count == 0) {
                decim_hold = x;
                decim_count = hold;
            } else {
                --decim_count;
            }
            wet = decim_hold + p3 * (x - decim_hold);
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
