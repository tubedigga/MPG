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
    void half() { ensure_length(std::max(1u, length / 2)); }
    void double_length() {
        unsigned old = length;
        ensure_length(std::min(k_max_steps, length * 2));
        if (length == old * 2) {
            for (unsigned i = 0; i < old; ++i) steps[old + i] = steps[i];
        }
    }
    void toggle_step(unsigned i, float vel = 1.f) {
        auto& st = steps[i % length];
        st.on = !st.on;
        if (st.on) st.velocity = vel;
    }
};

struct PadCell {
    unsigned index = 0;
    std::string name;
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

    void sync_edit_to_voice() {
        voice.level = level;
    }

    void load(std::shared_ptr<const LoadedSample> s) {
        sample = std::move(s);
        voice.start = 0.f;
        voice.end = 1.f;
        sync_edit_to_voice();
    }

    void trigger(float velocity, unsigned host_sr, bool gate_on) {
        if (!sample) return;
        sync_edit_to_voice();
        // Find free or steal oldest.
        Voice* slot = &voices[0];
        for (auto& v : voices) {
            if (!v.active()) { slot = &v; break; }
        }
        slot->note_on(sample.get(), voice, velocity, host_sr);
        if (!gate_on) {
            // one-shot: start release immediately after attack seed
        }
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
