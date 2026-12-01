// SPDX-License-Identifier: AGPL-3.0-only
// One pad = sample edit + one-lane clip sequencer + launch modes.
#pragma once
#include "sample_glitch/clock.h"
#include "sample_glitch/voice.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <string>

namespace sg {

constexpr unsigned k_num_pads = 2;
constexpr unsigned k_max_steps = 512;
constexpr unsigned k_max_voices = 8;
// Split pools so SAMPLE audition stays polyphonic over a running clip.
// Clip/seq uses [0, k_clip_voices); SAMPLE pad hits use the rest (steal oldest).
constexpr unsigned k_clip_voices = 4;
constexpr unsigned k_audit_voices = k_max_voices - k_clip_voices;
constexpr unsigned k_max_chops = 16;

// Ash final: pad launch modes are clip / one-shot / gate (envelopes apply).
enum class LaunchMode : uint8_t { Toggle, Gate, OneShot }; // Toggle == clip

// Primary modes = SAMPLE + SEQ hardware buttons (stock top-left).
enum class PrimaryMode : uint8_t { Sample, Seq };

// Stock-aligned SAMPLE soft columns (B1/B2/B3 each cycle their own pages):
//   B1: Trim → Mix → AmpEnv
//   B2: Tune/Pitch → Play/Launch
//   B3: Filter → FiltEnv
// CHOP hardware button toggles Chop (replaces Trim knobs, stock-style).
enum class SampleSub : uint8_t {
    Trim,
    Mix,
    Env,
    Pitch,
    Launch,
    Filter,
    FiltEnv,
    Chop,
};

// Seq soft tools (B1/B2/B3): brace · zoom · lock (notes = wheel only).
enum class SeqSub : uint8_t { Grid, Brace, Zoom, Lock };

// Concrete screen page (overlays + sample subs + seq grid).
enum class PadPage : uint8_t {
    Sequencer,
    Trim,
    Mix,
    Pitch,
    Launch,
    Chop,
    Envs,
    Filter,
    FiltEnv,
    Browser,
    Global,
    Project,
    // Legacy aliases.
    Perform = Trim,
    SampleEdit = Envs,
};

inline const char* launch_name(LaunchMode m) {
    switch (m) {
    case LaunchMode::Toggle: return "clip";
    case LaunchMode::Gate: return "gate";
    case LaunchMode::OneShot: return "one-shot";
    }
    return "?";
}

inline const char* primary_label(PrimaryMode m) {
    return m == PrimaryMode::Sample ? "SAMPLE" : "SEQ";
}

inline const char* sample_sub_label(SampleSub s) {
    switch (s) {
    case SampleSub::Trim: return "TRIM";
    case SampleSub::Mix: return "MIX";
    case SampleSub::Env: return "AMP ENV";
    case SampleSub::Pitch: return "TUNE";
    case SampleSub::Launch: return "PLAY";
    case SampleSub::Filter: return "FILTER";
    case SampleSub::FiltEnv: return "FILT ENV";
    case SampleSub::Chop: return "CHOP";
    }
    return "?";
}

// Compact soft-button captions (fit B1–B3 chips) — labeled column page names.
inline const char* sample_soft_chip(SampleSub s) {
    switch (s) {
    case SampleSub::Trim: return "TRIM";
    case SampleSub::Mix: return "MIX";
    case SampleSub::Env: return "AMP";
    case SampleSub::Pitch: return "TUNE";
    case SampleSub::Launch: return "PLAY";
    case SampleSub::Filter: return "FILT";
    case SampleSub::FiltEnv: return "FENV";
    case SampleSub::Chop: return "CHOP";
    }
    return "?";
}

inline const char* seq_sub_label(SeqSub s) {
    switch (s) {
    case SeqSub::Grid: return "GRID";
    case SeqSub::Brace: return "BRACE";
    case SeqSub::Zoom: return "ZOOM";
    case SeqSub::Lock: return "LOCK";
    }
    return "?";
}

inline PadPage page_for_sample_sub(SampleSub s) {
    switch (s) {
    case SampleSub::Trim: return PadPage::Trim;
    case SampleSub::Mix: return PadPage::Mix;
    case SampleSub::Env: return PadPage::Envs;
    case SampleSub::Pitch: return PadPage::Pitch;
    case SampleSub::Launch: return PadPage::Launch;
    case SampleSub::Filter: return PadPage::Filter;
    case SampleSub::FiltEnv: return PadPage::FiltEnv;
    case SampleSub::Chop: return PadPage::Chop;
    }
    return PadPage::Trim;
}

inline const char* page_label(PadPage page) {
    switch (page) {
    case PadPage::Sequencer: return "SEQ";
    case PadPage::Trim: return "TRIM";
    case PadPage::Mix: return "MIX";
    case PadPage::Pitch: return "TUNE";
    case PadPage::Launch: return "PLAY";
    case PadPage::Chop: return "CHOP";
    case PadPage::Envs: return "AMP ENV";
    case PadPage::Filter: return "FILTER";
    case PadPage::FiltEnv: return "FILT ENV";
    case PadPage::Browser: return "BROWSER";
    case PadPage::Global: return "GLOBAL";
    case PadPage::Project: return "PROJECT";
    }
    return "?";
}

// Stock: each soft button cycles its own column independently.
inline SampleSub sample_soft_column_page(unsigned soft_index, unsigned step) {
    static constexpr SampleSub col0[] = {SampleSub::Trim, SampleSub::Mix, SampleSub::Env};
    static constexpr SampleSub col1[] = {SampleSub::Pitch, SampleSub::Launch};
    static constexpr SampleSub col2[] = {SampleSub::Filter, SampleSub::FiltEnv};
    soft_index = std::min(soft_index, 2u);
    if (soft_index == 0) return col0[step % 3u];
    if (soft_index == 1) return col1[step % 2u];
    return col2[step % 2u];
}

inline unsigned sample_soft_column_len(unsigned soft_index) {
    soft_index = std::min(soft_index, 2u);
    return soft_index == 0 ? 3u : 2u;
}

// Stock-style column chip: page name + three-dot cue for which subpage is active.
// Example: "TRIM\n*.."  "MIX\n.*."  "AMP\n..*"  (B2/B3 two slots: "*. " / ".* ").
inline void format_sample_column_chip(char* out, size_t n, unsigned soft_index, unsigned step) {
    soft_index = std::min(soft_index, 2u);
    const unsigned len = sample_soft_column_len(soft_index);
    const unsigned idx = len ? (step % len) : 0u;
    const SampleSub page = sample_soft_column_page(soft_index, idx);
    char dots[4] = {' ', ' ', ' ', '\0'};
    for (unsigned i = 0; i < 3; ++i) {
        if (i >= len) dots[i] = ' ';
        else dots[i] = (i == idx) ? '*' : '.';
    }
    std::snprintf(out, n, "%s\n%s", sample_soft_chip(page), dots);
}

// Per-step locks override pad defaults when set (Ash: unlocked steps use pad defaults).
struct SeqStep {
    bool on = false;
    float velocity = 1.f;
    bool lock_start = false;
    bool lock_end = false;
    bool lock_pitch = false;
    bool lock_amp = false;
    bool lock_filt = false;
    float start = 0.f;
    float end = 1.f;
    float pitch = 0.f;
    float amp_loop_ms = 60.f;
    float filter_base = 1.f;
};

struct ClipLane {
    unsigned length = 32;
    // Active clip loop brace (inclusive). Playback always wraps inside this range.
    unsigned loop_start = 0;
    unsigned loop_end = 15;
    std::array<SeqStep, k_max_steps> steps {};
    bool playing = false;
    bool muted = false;
    unsigned step_index = 0;
    int last_tick_step = -1;

    void ensure_length(unsigned n) {
        length = std::clamp(n, 1u, k_max_steps);
        clamp_brace();
    }
    unsigned safe_length() const { return length == 0 ? 1u : std::min(length, k_max_steps); }
    unsigned wrap_index(unsigned i) const { return i % safe_length(); }

    void clamp_brace() {
        const unsigned len = safe_length();
        if (loop_start >= len) loop_start = 0;
        if (loop_end >= len) loop_end = len - 1;
        if (loop_end < loop_start) std::swap(loop_end, loop_start);
    }
    unsigned safe_loop_start() const {
        const unsigned len = safe_length();
        unsigned a = std::min(loop_start, len - 1);
        unsigned b = std::min(loop_end, len - 1);
        return std::min(a, b);
    }
    unsigned safe_loop_end() const {
        const unsigned len = safe_length();
        unsigned a = std::min(loop_start, len - 1);
        unsigned b = std::min(loop_end, len - 1);
        return std::max(a, b);
    }
    unsigned brace_length() const {
        return safe_loop_end() - safe_loop_start() + 1u;
    }
    bool in_brace(unsigned i) const {
        return i >= safe_loop_start() && i <= safe_loop_end();
    }

    void half() { ensure_length(std::max(1u, safe_length() / 2)); }
    void double_length() {
        unsigned old = safe_length();
        ensure_length(std::min(k_max_steps, old * 2));
        if (length == old * 2) {
            for (unsigned i = 0; i < old; ++i) steps[old + i] = steps[i];
        }
    }
    void half_speed() {
        const unsigned old = safe_length();
        if (old > k_max_steps / 2) return;
        std::array<SeqStep, k_max_steps> next {};
        for (unsigned i = 0; i < old; ++i) next[i * 2] = steps[i];
        steps = next;
        ensure_length(old * 2);
        loop_start = std::min(loop_start * 2u, length - 1);
        loop_end = std::min(loop_end * 2u + 1u, length - 1);
        clamp_brace();
    }
    void double_speed() {
        const unsigned old = safe_length();
        const unsigned neu = std::max(1u, old / 2);
        std::array<SeqStep, k_max_steps> next {};
        for (unsigned i = 0; i < neu; ++i) {
            next[i] = steps[i * 2];
            if (i * 2 + 1 < old && steps[i * 2 + 1].on) next[i] = steps[i * 2 + 1];
        }
        steps = next;
        ensure_length(neu);
        loop_start = std::min(loop_start / 2u, length - 1);
        loop_end = std::max(loop_start, std::min(loop_end / 2u, length - 1));
        clamp_brace();
    }
    void toggle_step(unsigned i, float vel = 1.f) {
        ensure_length(safe_length());
        auto& st = steps[wrap_index(i)];
        st.on = !st.on;
        if (st.on) st.velocity = std::clamp(vel, 0.f, 1.f);
    }
    const SeqStep& step_at(unsigned i) const { return steps[wrap_index(i)]; }
    SeqStep& step_at(unsigned i) { return steps[wrap_index(i)]; }
};

// Deprecated bank helper (old forever-footer model). Prefer sample_soft_column_page.
inline SampleSub sample_soft_choice(unsigned /*bank*/, unsigned soft_index) {
    return sample_soft_column_page(soft_index, 0);
}

// Deprecated Shift-cycle helper (kept for host tests; UX no longer uses it).
inline PadPage cycle_focus_page(PadPage page) {
    switch (page) {
    case PadPage::Sequencer: return PadPage::Trim;
    case PadPage::Trim: return PadPage::Pitch;
    case PadPage::Pitch: return PadPage::Chop;
    case PadPage::Chop: return PadPage::Envs;
    case PadPage::Envs: return PadPage::Sequencer;
    case PadPage::Filter: return PadPage::Chop;
    case PadPage::Mix: return PadPage::Envs;
    case PadPage::Launch: return PadPage::Filter;
    case PadPage::FiltEnv: return PadPage::Chop;
    default: return PadPage::Sequencer;
    }
}

inline VoiceParams apply_step_locks(VoiceParams base, const SeqStep& st) {
    if (st.lock_start) base.start = st.start;
    if (st.lock_end) base.end = st.end;
    if (st.lock_pitch) base.transpose_semitones = st.pitch;
    if (st.lock_amp) {
        base.amp_mode = AmpEnvMode::LoopAd;
        base.amp_loop_ms = st.amp_loop_ms;
    }
    if (st.lock_filt) {
        base.filter_mode = FilterEnvMode::LoopAd;
        base.filter_base = st.filter_base;
        if (base.filter_amount < 0.25f) base.filter_amount = 0.7f;
    }
    return base;
}

struct PadCell {
    unsigned index = 0;
    std::string name;
    std::shared_ptr<const LoadedSample> sample;
    VoiceParams voice {};
    ClipLane clip {};
    LaunchMode launch_mode = LaunchMode::Toggle; // SEQ clip launch (Toggle=clip)
    // SAMPLE play (stock): one-shot default; Shift+Chop → note-on (gate while held).
    bool sample_note_on = false;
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

    // Waveform zoom (stock Shift+K on Trim) — display only, live-safe.
    float zoom_start = 0.f;
    float zoom_end = 0.f;
    float zoom_loop = 0.f;

    // Copy pad level into VoiceParams and push to every active voice slot.
    // Never note_on/note_off — editing SAMPLE must not choke or restart clips.
    void sync_edit_to_voice() {
        voice.level = level;
        for (auto& v : voices) {
            if (v.active()) v.live_params(voice);
        }
    }

    void load(std::shared_ptr<const LoadedSample> s) {
        store_sample(std::move(s));
        voice.start = 0.f;
        voice.end = 1.f;
        voice.loop_point = 0.f;
        sync_edit_to_voice();
    }

    void release_clip_voices() {
        for (unsigned i = 0; i < k_clip_voices; ++i) voices[i].force_stop();
    }

    void release_audit_voices() {
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) voices[i].note_off();
    }

    void release_all() {
        release_clip_voices();
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) voices[i].force_stop();
    }

    // Clip/seq hit — mono choke on the whole pad so fast loops never stack/double.
    void trigger_clip(float velocity, unsigned host_sr, const SeqStep* step_locks = nullptr) {
        auto keep = sample_ptr();
        if (!keep || !keep->ok()) return;
        sync_edit_to_voice();
        VoiceParams params = voice;
        if (step_locks) params = apply_step_locks(params, *step_locks);
        for (auto& v : voices) v.force_stop();
        voices[0].note_on(std::move(keep), params, velocity, host_sr);
    }

    // SAMPLE pad audition — default mono choke (poly deferred). Clip voices stop too
    // so one-shots / NOTE ON never stack on top of a looping clip voice.
    void trigger_audition(float velocity, unsigned host_sr, bool /*choke_audit*/ = true) {
        auto keep = sample_ptr();
        if (!keep || !keep->ok()) return;
        sync_edit_to_voice();
        for (auto& v : voices) v.force_stop();
        voices[k_clip_voices].note_on(std::move(keep), voice, velocity, host_sr);
    }

    // Browser preview only — local params; never writes pad loop/amp/launch.
    void trigger_preview(std::shared_ptr<const LoadedSample> preview, float velocity,
                         unsigned host_sr) {
        if (!preview || !preview->ok()) return;
        VoiceParams params = voice;
        params.loop_mode = LoopMode::OneShot;
        params.amp_mode = AmpEnvMode::Adsr;
        params.amp_attack_ms = 1.f;
        params.amp_decay_ms = 180.f;
        params.amp_sustain = 0.f; // preview-only local copy
        params.amp_release_ms = 40.f;
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) voices[i].force_stop();
        voices[k_clip_voices].note_on(std::move(preview), params, velocity, host_sr);
    }

    // Legacy helper used by tests / seq audition when clip idle.
    void trigger(float velocity, unsigned host_sr, bool /*gate_on*/,
                 const SeqStep* step_locks = nullptr, bool choke = true) {
        if (choke || step_locks) {
            trigger_clip(velocity, host_sr, step_locks);
            return;
        }
        trigger_audition(velocity, host_sr, true);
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
