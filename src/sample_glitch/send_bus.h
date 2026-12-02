// SPDX-License-Identifier: AGPL-3.0-only
// Two shared send returns for the Mix page (Ash).
// One InsertChain per send — not a copy per pad. The Mix knobs are the
// per-pad send amounts; this bus is the fully-wet return.
//
// Switchable set = the insert catalog (not a private list, not hard-wired):
//   Off, Delay, Reverb, Sample, Drive, Chorus, Ring.
// Defaults: send 1 = Delay, send 2 = Reverb, so Mix K2/K3 still read DLY/RVB.
#pragma once
#include "sample_glitch/insert_fx.h"
#include <atomic>
#include <cmath>

namespace sg {

constexpr unsigned k_send_count = 2;

inline InsertFx send_type_from_unit(float t01) {
    const int n = int(k_insert_fx_catalog_count);
    if (n <= 1) return InsertFx::Off;
    const float t = std::clamp(t01, 0.f, 1.f);
    const int sel = std::clamp(int(t * float(n - 1) + 0.5f), 0, n - 1);
    return insert_fx_catalog_at(unsigned(sel));
}

// Audio thread owns `chain`. UI thread only stores type / b / c.
struct SendBus {
    std::atomic<uint8_t> type {uint8_t(InsertFx::Delay)};
    std::atomic<float> b {0.55f};
    std::atomic<float> c {0.55f};
    InsertChain chain {};
    InsertFx running = InsertFx::Delay; // audio thread only

    InsertFx type_now() const {
        return insert_fx_from_raw(type.load(std::memory_order_relaxed));
    }
    float b_now() const { return std::clamp(b.load(std::memory_order_relaxed), 0.f, 1.f); }
    float c_now() const { return std::clamp(c.load(std::memory_order_relaxed), 0.f, 1.f); }

    void set_type(InsertFx t) {
        type.store(uint8_t(insert_fx_from_raw(uint8_t(t))), std::memory_order_relaxed);
    }
    // Call from the UI/setup thread before audio starts so the first sample
    // does not treat the default as a type change.
    void prime() { running = type_now(); }
    void set_b(float v) { b.store(std::clamp(v, 0.f, 1.f), std::memory_order_relaxed); }
    void set_c(float v) { c.store(std::clamp(v, 0.f, 1.f), std::memory_order_relaxed); }

    // Fully wet return of the summed send. Mix amount is applied before this.
    float process(float x, unsigned sr) {
        const InsertFx t = type_now();
        if (t != running) {
            chain.reset();
            running = t;
        }
        if (t == InsertFx::Off) return 0.f;
        InsertSlot slot;
        slot.type = t;
        slot.a = 1.f; // wet return; dry already went to the pad fader
        slot.b = b_now();
        slot.c = c_now();
        const float y = chain.process_slot(x, slot, sr);
        if (!std::isfinite(y)) {
            chain.reset();
            return 0.f;
        }
        return y;
    }
};

} // namespace sg
