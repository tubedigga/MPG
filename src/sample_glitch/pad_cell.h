// SPDX-License-Identifier: AGPL-3.0-only
// One pad = sample edit + one-lane clip sequencer + launch modes.
#pragma once
#include "sample_glitch/clock.h"
#include "sample_glitch/voice.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace sg {

constexpr unsigned k_num_pads = 2;
constexpr unsigned k_max_steps = 512;
constexpr unsigned k_max_voices = 8;

enum class LaunchMode : uint8_t { Toggle, Gate, OneShot };
enum class PadPage : uint8_t { Perform, SampleEdit, Sequencer, Browser, Global };

inline const char* launch_name(LaunchMode m) {
    switch (m) {
    case LaunchMode::Toggle: return "toggle";
    case LaunchMode::Gate: return "gate";
    case LaunchMode::OneShot: return "one-shot";
    }
    return "?";
}

// Large on-screen mode label (Ash: Shift+pad cycle was unclear).
inline const char* page_label(PadPage page) {
    switch (page) {
    case PadPage::Perform: return "PERFORM";
    case PadPage::SampleEdit: return "EDIT";
    case PadPage::Sequencer: return "SEQ";
    case PadPage::Browser: return "BROWSER";
    case PadPage::Global: return "GLOBAL";
    }
    return "?";
}

struct SeqStep {
    bool on = false;
    float velocity = 1.f;
};

struct ClipLane {
    unsigned length = 16;
    std::array<SeqStep, k_max_steps> steps {};
    bool playing = false;
    bool muted = false;
    unsigned step_index = 0;
    int last_tick_step = -1;

    void ensure_length(unsigned n) {
        length = std::clamp(n, 1u, k_max_steps);
    }
    unsigned safe_length() const { return length == 0 ? 1u : std::min(length, k_max_steps); }
    unsigned wrap_index(unsigned i) const { return i % safe_length(); }
    void half() { ensure_length(std::max(1u, safe_length() / 2)); }
    void double_length() {
        unsigned old = safe_length();
        ensure_length(std::min(k_max_steps, old * 2));
        if (length == old * 2) {
            for (unsigned i = 0; i < old; ++i) steps[old + i] = steps[i];
        }
    }
    // Empty / zero-length lanes must not `% 0` (SIGFPE) or index past k_max_steps.
    void toggle_step(unsigned i, float vel = 1.f) {
        ensure_length(safe_length());
        auto& st = steps[wrap_index(i)];
        st.on = !st.on;
        if (st.on) st.velocity = std::clamp(vel, 0.f, 1.f);
    }
    // Const accessors never write length (safe on the audio thread).
    const SeqStep& step_at(unsigned i) const {
        return steps[wrap_index(i)];
    }
    SeqStep& step_at(unsigned i) {
        return steps[wrap_index(i)];
    }
};

// Shift+pad focus cycle: Perform → Seq → Edit → Perform.
// Seq is first so one Shift+pad reaches note entry (Ash's wheel-step workflow).
inline PadPage cycle_focus_page(PadPage page) {
    if (page == PadPage::Browser || page == PadPage::Global) return PadPage::Sequencer;
    if (page == PadPage::Perform) return PadPage::Sequencer;
    if (page == PadPage::Sequencer) return PadPage::SampleEdit;
    return PadPage::Perform; // SampleEdit → Perform
}

struct PadCell {
    unsigned index = 0;
    std::string name;
    // Cross-thread: always atomic_load / atomic_store (MIDI / service / draw / audio).
    std::shared_ptr<const LoadedSample> sample;
    VoiceParams voice {};
    ClipLane clip {};
    LaunchMode launch_mode = LaunchMode::Toggle;
    bool use_global_quant = true;
    LaunchQuant launch_quant = LaunchQuant::Step16th;
    bool held = false;
    bool clip_want_on = false;
    float level = 0.9f;
    std::array<Voice, k_max_voices> voices {};

    std::shared_ptr<const LoadedSample> sample_ptr() const {
        return std::atomic_load_explicit(&sample, std::memory_order_acquire);
    }
    void store_sample(std::shared_ptr<const LoadedSample> s) {
        std::atomic_store_explicit(&sample, std::move(s), std::memory_order_release);
    }
    bool has_sample() const {
        auto s = sample_ptr();
        return s && s->ok();
    }

    void sync_edit_to_voice() {
        voice.level = level;
    }

    void load(std::shared_ptr<const LoadedSample> s) {
        store_sample(std::move(s));
        voice.start = 0.f;
        voice.end = 1.f;
        sync_edit_to_voice();
    }

    void trigger(float velocity, unsigned host_sr, bool /*gate_on*/) {
        // Pin via atomic_load so a concurrent load swap cannot drop the last ref.
        auto keep = sample_ptr();
        if (!keep || !keep->ok()) return;
        sync_edit_to_voice();
        Voice* slot = &voices[0];
        for (auto& v : voices) {
            if (!v.active()) { slot = &v; break; }
        }
        slot->note_on(std::move(keep), voice, velocity, host_sr);
    }

    void release_all() {
        for (auto& v : voices) v.note_off();
    }

    float render_voices() {
        float sum = 0.f;
        for (auto& v : voices) {
            if (v.active()) sum += v.process();
        }
        return sum;
    }
};

} // namespace sg
