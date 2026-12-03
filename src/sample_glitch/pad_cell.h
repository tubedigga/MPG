// SPDX-License-Identifier: AGPL-3.0-only
// One pad = sample edit + one-lane clip sequencer + launch modes.
#pragma once
#include "sample_glitch/clock.h"
#include "sample_glitch/insert_fx.h"
#include "sample_glitch/voice.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <string>

namespace sg {

// Full Pad Bank A — each pad is a full sample + sequence cell (Ash).
constexpr unsigned k_num_pads = 16;
constexpr unsigned k_max_steps = 512;
constexpr unsigned k_max_voices = 8;
// Split pools so SAMPLE audition stays polyphonic over a running clip.
// Clip/seq uses [0, k_clip_voices); SAMPLE pad hits use the rest (steal oldest).
// Browser preview is not in this pool — PadCell::preview_voice is an extra voice.
constexpr unsigned k_clip_voices = 4;
constexpr unsigned k_audit_voices = k_max_voices - k_clip_voices;
constexpr unsigned k_max_chops = 16;

// Ash final: pad launch modes are clip / one-shot / gate (envelopes apply).
enum class LaunchMode : uint8_t { Toggle, Gate, OneShot }; // Toggle == clip

// Primary modes = SAMPLE + SEQ hardware buttons (stock top-left).
enum class PrimaryMode : uint8_t { Sample, Seq };

// Stock-aligned SAMPLE soft columns (B1/B2/B3 each cycle their own pages):
//   B1: Trim → Mix → Send → AmpEnv
//   B2: Tune only (Play + Pitch Env pages dropped — Ash; Shift on Tune = pitch env)
//   B3: Filter → FiltEnv
// CHOP hardware button toggles Chop (replaces Trim knobs, stock-style).
enum class SampleSub : uint8_t {
    Trim,
    Mix,
    Env,
    Pitch,
    PitchEnv, // legacy — redirects to Tune
    Launch,   // legacy — redirects to Tune
    Filter,
    FiltEnv,
    Chop,
    Sends, // page after Mix — shared send 1 / send 2 editor
};

// Seq tool state while Shift held (Lock = param edit). Soft B1–B3 = lock shapes.
enum class SeqSub : uint8_t { Grid, Brace, Zoom, Lock };

// Soft B1 cycles lock shapes over the brace (Ash). B2/B3 ×2 / ÷2 resolution.
enum class LockShape : uint8_t { RampUp, RampDown, ZigZag2, Random, Count };

inline const char* lock_shape_name(LockShape s) {
    switch (s) {
    case LockShape::RampUp: return "RAMP UP";
    case LockShape::RampDown: return "RAMP DN";
    case LockShape::ZigZag2: return "ZZ x2";
    case LockShape::Random: return "RANDOM";
    default: return "?";
    }
}

inline const char* lock_shape_chip(LockShape s) {
    switch (s) {
    case LockShape::RampUp: return "RAMP\nUP";
    case LockShape::RampDown: return "RAMP\nDN";
    case LockShape::ZigZag2: return "ZZ\nx2";
    case LockShape::Random: return "RAND\n";
    default: return "?\n";
    }
}

// Concrete screen page (overlays + sample subs + seq grid).
enum class PadPage : uint8_t {
    Sequencer,
    Trim,
    Mix,
    Pitch,
    PitchEnv,
    Launch,
    Chop,
    Envs,
    Filter,
    FiltEnv,
    Browser,
    Global,
    Project,
    PadFx, // Pad FX button — per-pad insert editor (Ash)
    Sends, // after Mix — edit the two shared sends
    // Legacy aliases.
    Perform = Trim,
    SampleEdit = Envs,
};

// Soft B1–B3 on Pad FX page.
enum class PadFxView : uint8_t { Slots, Params, Mixer };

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
    case SampleSub::PitchEnv: return "TUNE"; // legacy → Tune
    case SampleSub::Launch: return "TUNE";   // legacy → Tune
    case SampleSub::Filter: return "FILTER";
    case SampleSub::FiltEnv: return "FILT ENV";
    case SampleSub::Chop: return "CHOP";
    case SampleSub::Sends: return "SEND";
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
    case SampleSub::PitchEnv: return "TUNE"; // legacy → Tune
    case SampleSub::Launch: return "TUNE";
    case SampleSub::Filter: return "FILTER";
    case SampleSub::FiltEnv: return "FENV";
    case SampleSub::Chop: return "CHOP";
    case SampleSub::Sends: return "SEND";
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
    case SampleSub::PitchEnv: return PadPage::Pitch; // Pitch Env page dropped
    case SampleSub::Launch: return PadPage::Pitch;   // Play dropped
    case SampleSub::Filter: return PadPage::Filter;
    case SampleSub::FiltEnv: return PadPage::FiltEnv;
    case SampleSub::Chop: return PadPage::Chop;
    case SampleSub::Sends: return PadPage::Sends;
    }
    return PadPage::Trim;
}

inline const char* page_label(PadPage page) {
    switch (page) {
    case PadPage::Sequencer: return "SEQ";
    case PadPage::Trim: return "TRIM";
    case PadPage::Mix: return "MIX";
    case PadPage::Pitch: return "TUNE";
    case PadPage::PitchEnv: return "TUNE"; // legacy → Tune
    case PadPage::Launch: return "TUNE";
    case PadPage::Chop: return "CHOP";
    case PadPage::Envs: return "AMP ENV";
    case PadPage::Filter: return "FILTER";
    case PadPage::FiltEnv: return "FILT ENV";
    case PadPage::Browser: return "BROWSER";
    case PadPage::Global: return "GLOBAL";
    case PadPage::Project: return "PROJECT";
    case PadPage::PadFx: return "PAD FX";
    case PadPage::Sends: return "SEND";
    }
    return "?";
}

// Stock: each soft button cycles its own column independently.
inline SampleSub sample_soft_column_page(unsigned soft_index, unsigned step) {
    static constexpr SampleSub col0[] = {
        SampleSub::Trim, SampleSub::Mix, SampleSub::Sends, SampleSub::Env};
    static constexpr SampleSub col1[] = {SampleSub::Pitch};
    static constexpr SampleSub col2[] = {SampleSub::Filter, SampleSub::FiltEnv};
    soft_index = std::min(soft_index, 2u);
    if (soft_index == 0) return col0[step % 4u];
    if (soft_index == 1) return col1[0];
    return col2[step % 2u];
}

inline unsigned sample_soft_column_len(unsigned soft_index) {
    soft_index = std::min(soft_index, 2u);
    if (soft_index == 0) return 4u; // Trim / Mix / Send / Amp
    if (soft_index == 1) return 1u; // Tune only
    return 2u; // Filter/FiltEnv
}

// Stock-style column chip: page name + dot cue for which subpage is active.
// Three dots on B2/B3. B1 has four pages (Trim/Mix/Send/Amp): "*..." "..*." 
inline void format_sample_column_chip(char* out, size_t n, unsigned soft_index, unsigned step) {
    soft_index = std::min(soft_index, 2u);
    const unsigned len = sample_soft_column_len(soft_index);
    const unsigned idx = len ? (step % len) : 0u;
    const SampleSub page = sample_soft_column_page(soft_index, idx);
    const unsigned slots = std::min(4u, std::max(3u, len));
    char dots[5] = {' ', ' ', ' ', ' ', '\0'};
    for (unsigned i = 0; i < slots; ++i) {
        if (i >= len) dots[i] = ' ';
        else dots[i] = (i == idx) ? '*' : '.';
    }
    dots[slots] = '\0';
    std::snprintf(out, n, "%s\n%s", sample_soft_chip(page), dots);
}

// Per-step automation / locks (stock Record while seq plays). Unlocked = pad default.
enum AutoParam : uint8_t {
    AutoStart = 0,
    AutoEnd,
    AutoLoop,
    AutoAmpAtk,
    AutoAmpDec,
    AutoAmpSus,
    AutoAmpRel,
    AutoPitch,
    AutoFine,
    AutoOct,
    AutoFiltCut,
    AutoFiltReso,
    AutoFiltType, // LP/HP/BP/Notch — stock automatable; never moves cutoff (Ash)
    AutoFiltAmt,
    AutoFiltAtk,
    AutoFiltDec,
    AutoFiltSus,
    // Step velocity / volume lock (Ash).
    AutoVelocity,
    // Chop slice index 0..15 — once pad is chopped (Ash).
    AutoChop,
    // Knob FX insert params for the step's fx_lock_slot (Ash: automatable).
    AutoFxA,
    AutoFxB,
    AutoFxC,
    AutoCount
};

inline const char* auto_param_name(AutoParam p) {
    switch (p) {
    case AutoStart: return "START";
    case AutoEnd: return "END";
    case AutoLoop: return "LOOP PT";
    case AutoAmpAtk: return "ATK";
    case AutoAmpDec: return "DEC";
    case AutoAmpSus: return "SUS";
    case AutoAmpRel: return "REL";
    case AutoPitch: return "SEM";
    case AutoFine: return "FIN";
    case AutoOct: return "OCT";
    case AutoFiltCut: return "CUT";
    case AutoFiltReso: return "RES";
    case AutoFiltType: return "TYPE";
    case AutoFiltAmt: return "DEP";
    case AutoFiltAtk: return "F ATK";
    case AutoFiltDec: return "F DEC";
    case AutoFiltSus: return "F SUS";
    case AutoVelocity: return "VEL";
    case AutoChop: return "CHOP";
    case AutoFxA: return "FX A";
    case AutoFxB: return "FX B";
    case AutoFxC: return "FX C";
    default: return "?";
    }
}

// SEQ lock bar: specific family names so amp ≠ pitch env (Ash).
inline const char* auto_param_lock_label(AutoParam p) {
    switch (p) {
    case AutoStart: return "trim start";
    case AutoEnd: return "trim end";
    case AutoLoop: return "loop point";
    case AutoAmpAtk: return "amp attack";
    case AutoAmpDec: return "amp decay";
    case AutoAmpSus: return "amp sustain";
    case AutoAmpRel: return "amp release";
    case AutoPitch: return "pitch sem";
    case AutoFine: return "pitch fine";
    case AutoOct: return "pitch oct";
    case AutoFiltCut: return "filt cut";
    case AutoFiltReso: return "filt reso";
    case AutoFiltType: return "filt type";
    case AutoFiltAmt: return "filt depth";
    case AutoFiltAtk: return "filt attack";
    case AutoFiltDec: return "filt decay";
    case AutoFiltSus: return "filt sustain";
    case AutoVelocity: return "velocity";
    case AutoChop: return "chop #";
    case AutoFxA: return "fx a";
    case AutoFxB: return "fx b";
    case AutoFxC: return "fx c";
    default: return "?";
    }
}

inline void format_auto_param_value(char* out, size_t n, AutoParam p, float v) {
    if (!out || n == 0) return;
    switch (p) {
    case AutoStart: case AutoEnd: case AutoLoop:
    case AutoFiltCut: case AutoFiltReso: case AutoFiltAmt:
    case AutoFxA: case AutoFxB: case AutoFxC:
        std::snprintf(out, n, "%.2f", double(v));
        break;
    case AutoVelocity:
        std::snprintf(out, n, "%.0f%%", double(v * 100.f));
        break;
    case AutoChop:
        std::snprintf(out, n, "#%d", int(v + 0.5f) + 1);
        break;
    case AutoFiltType:
        std::snprintf(out, n, "%s", filter_type_name(clamp_filter_type(int(v + 0.5f))));
        break;
    case AutoAmpAtk: case AutoAmpDec: case AutoAmpRel:
    case AutoFiltAtk: case AutoFiltDec:
        std::snprintf(out, n, "%d ms", int(v + (v >= 0.f ? 0.5f : -0.5f)));
        break;
    case AutoAmpSus: case AutoFiltSus:
        std::snprintf(out, n, "%.0f%%", double(v * 100.f));
        break;
    case AutoPitch:
        std::snprintf(out, n, "%+.0f st", double(v));
        break;
    case AutoFine:
        std::snprintf(out, n, "%+.0f ct", double(v));
        break;
    case AutoOct:
        std::snprintf(out, n, "%+.0f", double(v));
        break;
    default:
        std::snprintf(out, n, "%.2f", double(v));
        break;
    }
}

// Map lock values ↔ 0..1 for knobs / bar height (SEQ Shift edit).
inline float auto_param_to_unit(AutoParam p, float v) {
    switch (p) {
    case AutoStart: case AutoEnd: case AutoLoop:
    case AutoAmpSus: case AutoFiltCut: case AutoFiltReso: case AutoFiltAmt: case AutoFiltSus:
    case AutoVelocity:
    case AutoFxA: case AutoFxB: case AutoFxC:
        return std::clamp(v, 0.f, 1.f);
    case AutoChop:
        return std::clamp(v / float(k_max_chops - 1), 0.f, 1.f);
    case AutoFiltType:
        return std::clamp(v / float(int(FilterType::Count) - 1), 0.f, 1.f);
    case AutoAmpAtk: case AutoAmpDec: case AutoAmpRel:
    case AutoFiltAtk: case AutoFiltDec:
        return std::clamp(v / 900.f, 0.f, 1.f);
    case AutoPitch: return std::clamp((v + 72.f) / 144.f, 0.f, 1.f);
    case AutoFine: return std::clamp((v + 100.f) / 200.f, 0.f, 1.f);
    case AutoOct: return std::clamp((v + 6.f) / 12.f, 0.f, 1.f);
    default: return 0.f;
    }
}

inline float auto_param_from_unit(AutoParam p, float t) {
    t = std::clamp(t, 0.f, 1.f);
    switch (p) {
    case AutoStart: case AutoEnd: case AutoLoop:
    case AutoAmpSus: case AutoFiltCut: case AutoFiltReso: case AutoFiltAmt: case AutoFiltSus:
    case AutoVelocity:
    case AutoFxA: case AutoFxB: case AutoFxC:
        return t;
    case AutoChop:
        return std::round(t * float(k_max_chops - 1));
    case AutoFiltType:
        return float(clamp_filter_type(int(std::round(t * float(int(FilterType::Count) - 1)))));
    case AutoAmpAtk: case AutoAmpDec: case AutoAmpRel:
    case AutoFiltAtk: case AutoFiltDec:
        return 0.2f + t * 899.8f;
    case AutoPitch: return (t - 0.5f) * 144.f;
    case AutoFine: return (t - 0.5f) * 200.f;
    case AutoOct: return std::round((t - 0.5f) * 12.f);
    default: return 0.f;
    }
}

// FUI: lock bars white; FX locks orange-red highlight only (Ash).
inline uint32_t auto_param_argb(AutoParam p) {
    switch (p) {
    case AutoFxA: case AutoFxB: case AutoFxC:
        return 0xffff4500; // FX highlight
    default:
        return 0xffffffff;
    }
}

// Start/end markers: sample trim + SEQ loop brace (Ash — green start, red end).
constexpr uint32_t k_marker_start_argb = 0xff22c55e; // green
constexpr uint32_t k_marker_end_argb = 0xffef4444;   // red
// SEQ note-grid playhead (Ash). Must not match edit/lock blue (0xff38bdf8 / 0xff3b82f6).
// Top orange transport bar stays separate; this is the in-grid vertical column.
constexpr uint32_t k_seq_playhead_argb = 0xfff5d547; // yellow
inline uint32_t marker_start_argb() { return k_marker_start_argb; }
inline uint32_t marker_end_argb() { return k_marker_end_argb; }
inline uint32_t seq_playhead_argb() { return k_seq_playhead_argb; }

struct SeqStep {
    bool on = false;
    float velocity = 1.f;
    // Legacy bool locks (still used by older LOCK soft-tool path).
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
    // Stock-style automation mask + values (Record while playing).
    uint32_t auto_mask = 0;
    float loop_point = 0.f;
    float amp_attack_ms = 1.f;
    float amp_decay_ms = 80.f;
    float amp_sustain = 0.85f;
    float amp_release_ms = 40.f;
    float fine_cents = 0.f;
    float octave = 0.f;
    float filter_reso = 0.2f;
    float filter_type = 0.f; // AutoFiltType — FilterType index
    float filter_amount = 0.f;
    float filter_attack_ms = 5.f;
    float filter_decay_ms = 100.f;
    float filter_sustain = 0.5f;
    // Pad FX insert automation (targets fx_lock_slot).
    uint8_t fx_lock_slot = 0;
    float fx_a = 0.35f;
    float fx_b = 0.35f;
    float fx_c = 0.25f;
    float chop_index = 0.f; // AutoChop — 0-based slice

    bool has_auto(AutoParam p) const { return (auto_mask & (1u << unsigned(p))) != 0; }
    bool has_any_filter_auto() const {
        return has_auto(AutoFiltCut) || has_auto(AutoFiltReso) || has_auto(AutoFiltType)
            || has_auto(AutoFiltAmt) || has_auto(AutoFiltAtk) || has_auto(AutoFiltDec)
            || has_auto(AutoFiltSus);
    }
    bool has_any_amp_auto() const {
        return has_auto(AutoAmpAtk) || has_auto(AutoAmpDec)
            || has_auto(AutoAmpSus) || has_auto(AutoAmpRel);
    }
    bool has_any_pitch_auto() const {
        return has_auto(AutoPitch) || has_auto(AutoFine) || has_auto(AutoOct);
    }
    void set_auto(AutoParam p, float v) {
        // Modern lanes: auto_mask bit only. Never raise legacy lock_* — that caused
        // crosstalk (e.g. recording reso latched cutoff via lock_filt).
        auto_mask |= (1u << unsigned(p));
        switch (p) {
        case AutoStart: start = v; break;
        case AutoEnd: end = v; break;
        case AutoLoop: loop_point = v; break;
        case AutoAmpAtk: amp_attack_ms = v; break;
        case AutoAmpDec: amp_decay_ms = v; break;
        case AutoAmpSus: amp_sustain = v; break;
        case AutoAmpRel: amp_release_ms = v; break;
        case AutoPitch: pitch = v; break;
        case AutoFine: fine_cents = v; break;
        case AutoOct: octave = v; break;
        case AutoFiltCut: filter_base = v; break;
        case AutoFiltReso: filter_reso = v; break;
        case AutoFiltType:
            filter_type = float(clamp_filter_type(int(std::round(v))));
            break;
        case AutoFiltAmt: filter_amount = v; break;
        case AutoFiltAtk: filter_attack_ms = v; break;
        case AutoFiltDec: filter_decay_ms = v; break;
        case AutoFiltSus: filter_sustain = v; break;
        case AutoVelocity: velocity = std::clamp(v, 0.f, 1.f); break;
        case AutoChop:
            chop_index = std::clamp(std::round(v), 0.f, float(k_max_chops - 1));
            break;
        case AutoFxA: fx_a = v; break;
        case AutoFxB: fx_b = v; break;
        case AutoFxC: fx_c = v; break;
        default: break;
        }
    }
    void clear_auto(AutoParam p) {
        auto_mask &= ~(1u << unsigned(p));
        // Legacy lock_* only cleared when that family has no modern bits left.
        switch (p) {
        case AutoStart:
            if (!has_auto(AutoStart)) lock_start = false;
            break;
        case AutoEnd:
            if (!has_auto(AutoEnd)) lock_end = false;
            break;
        case AutoPitch: case AutoFine: case AutoOct:
            if (!has_any_pitch_auto()) lock_pitch = false;
            break;
        case AutoAmpAtk: case AutoAmpDec: case AutoAmpSus: case AutoAmpRel:
            if (!has_any_amp_auto()) lock_amp = false;
            break;
        case AutoFiltCut: case AutoFiltReso: case AutoFiltType: case AutoFiltAmt:
        case AutoFiltAtk: case AutoFiltDec: case AutoFiltSus:
            if (!has_any_filter_auto()) lock_filt = false;
            break;
        default: break;
        }
    }
};

inline float seq_step_auto_value(const SeqStep& st, AutoParam p, const VoiceParams& seed) {
    if (st.has_auto(p)) {
        switch (p) {
        case AutoStart: return st.start;
        case AutoEnd: return st.end;
        case AutoLoop: return st.loop_point;
        case AutoAmpAtk: return st.amp_attack_ms;
        case AutoAmpDec: return st.amp_decay_ms;
        case AutoAmpSus: return st.amp_sustain;
        case AutoAmpRel: return st.amp_release_ms;
        case AutoPitch: return st.pitch;
        case AutoFine: return st.fine_cents;
        case AutoOct: return st.octave;
        case AutoFiltCut: return st.filter_base;
        case AutoFiltReso: return st.filter_reso;
        case AutoFiltType: return st.filter_type;
        case AutoFiltAmt: return st.filter_amount;
        case AutoFiltAtk: return st.filter_attack_ms;
        case AutoFiltDec: return st.filter_decay_ms;
        case AutoFiltSus: return st.filter_sustain;
        case AutoVelocity: return st.velocity;
        case AutoChop: return st.chop_index;
        case AutoFxA: return st.fx_a;
        case AutoFxB: return st.fx_b;
        case AutoFxC: return st.fx_c;
        default: break;
        }
    }
    // Seed from pad voice so bars move from a sensible baseline before first write.
    switch (p) {
    case AutoStart: return seed.start;
    case AutoEnd: return seed.end;
    case AutoLoop: return seed.loop_point;
    case AutoAmpAtk: return seed.amp_attack_ms;
    case AutoAmpDec: return seed.amp_decay_ms;
    case AutoAmpSus: return seed.amp_sustain;
    case AutoAmpRel: return seed.amp_release_ms;
    case AutoPitch: return seed.transpose_semitones;
    case AutoFine: return seed.fine_cents;
    case AutoOct: return seed.octave;
    case AutoFiltCut: return seed.filter_base;
    case AutoFiltReso: return seed.filter_reso;
    case AutoFiltType: return float(seed.filter_type);
    case AutoFiltAmt: return seed.filter_amount;
    case AutoFiltAtk: return seed.filter_attack_ms;
    case AutoFiltDec: return seed.filter_decay_ms;
    case AutoFiltSus: return seed.filter_sustain;
    case AutoVelocity: return st.velocity > 0.f ? st.velocity : 1.f;
    case AutoChop: return st.chop_index;
    case AutoFxA: case AutoFxB: case AutoFxC: return 0.35f;
    default: return 0.f;
    }
}

// Fill 0..1 through the focused pad's loop brace, from the master clock.
// Same phase as clip playback: offset = fmod(sample_pos / 16th, brace length).
// Not gated on clip.playing — a stopped clock keeps the last fraction, and
// sample position 0 is the start of the region. Wraps when the region loops.
inline float brace_transport_fraction(int64_t sample_pos, double samples_per_beat,
                                      unsigned brace_len) {
    if (brace_len == 0) return 0.f;
    if (!(samples_per_beat > 0.0) || !std::isfinite(samples_per_beat)) return 0.f;
    const double frames_per_16th = samples_per_beat * 0.25;
    if (!(frames_per_16th > 1.0)) return 0.f;
    if (sample_pos < 0) return 0.f;
    const double step_f = double(sample_pos) / frames_per_16th;
    if (!std::isfinite(step_f) || step_f < 0.0) return 0.f;
    const double pos = std::fmod(step_f, double(brace_len));
    const double frac = pos / double(brace_len);
    if (!std::isfinite(frac)) return 0.f;
    return float(std::clamp(frac, 0.0, 1.0));
}

// Continuous absolute step coordinate inside [brace_start, brace_start + brace_len).
// Same phase as brace_transport_fraction / clip stepping — for the SEQ grid playhead.
inline float brace_playhead_step(int64_t sample_pos, double samples_per_beat,
                                 unsigned brace_start, unsigned brace_len) {
    if (brace_len == 0) return float(brace_start);
    const float frac = brace_transport_fraction(sample_pos, samples_per_beat, brace_len);
    return float(brace_start) + frac * float(brace_len);
}

struct ClipLane {
    unsigned length = 32;
    // Active clip loop brace (inclusive). Playback always wraps inside this range.
    unsigned loop_start = 0;
    unsigned loop_end = 15;
    std::array<SeqStep, k_max_steps> steps {};
    bool playing = false;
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
        // Legacy whole-lane copy (tests / fallback). Prefer double_brace().
        unsigned old = safe_length();
        ensure_length(std::min(k_max_steps, old * 2));
        if (length == old * 2) {
            for (unsigned i = 0; i < old; ++i) steps[old + i] = steps[i];
        }
    }
    // Stock Shift+DOUBLE: duplicate steps inside the brace; push later steps out.
    // Brace expands to cover both copies so it can be re-braced and doubled again.
    void double_brace() {
        clamp_brace();
        const unsigned ls = safe_loop_start();
        const unsigned le = safe_loop_end();
        const unsigned blen = le - ls + 1u;
        const unsigned old_len = safe_length();
        if (blen == 0 || ls + blen * 2u > k_max_steps) return;
        const unsigned after_count = old_len > le + 1u ? old_len - (le + 1u) : 0u;
        const unsigned new_len = std::min(k_max_steps, ls + blen * 2u + after_count);
        std::array<SeqStep, k_max_steps> next {};
        for (unsigned i = 0; i < ls; ++i) next[i] = steps[i];
        for (unsigned i = 0; i < blen; ++i) {
            next[ls + i] = steps[ls + i];
            next[ls + blen + i] = steps[ls + i];
        }
        for (unsigned i = 0; i < after_count && ls + blen * 2u + i < k_max_steps; ++i)
            next[ls + blen * 2u + i] = steps[le + 1u + i];
        steps = next;
        ensure_length(new_len);
        loop_start = ls;
        loop_end = std::min(ls + blen * 2u - 1u, length - 1);
        clamp_brace();
    }
    // Elektron-style: rotate notes+locks inside the brace. Brace start/end stay put.
    // delta > 0 = rotate left (events move earlier; step ls+delta lands on ls).
    // delta < 0 = rotate right. Outside-brace steps untouched.
    void rotate_brace(int delta) {
        clamp_brace();
        const unsigned ls = safe_loop_start();
        const unsigned le = safe_loop_end();
        const unsigned blen = le - ls + 1u;
        if (blen <= 1u) return;
        int d = delta % int(blen);
        if (d < 0) d += int(blen);
        if (d == 0) return;
        std::array<SeqStep, k_max_steps> ring {};
        for (unsigned i = 0; i < blen; ++i) ring[i] = steps[ls + i];
        for (unsigned i = 0; i < blen; ++i)
            steps[ls + i] = ring[(i + unsigned(d)) % blen];
    }

    // Shift+TRIM secondary: delete outside brace; condense groove to brace range.
    void trim_to_brace() {
        clamp_brace();
        const unsigned ls = safe_loop_start();
        const unsigned le = safe_loop_end();
        const unsigned blen = le - ls + 1u;
        std::array<SeqStep, k_max_steps> next {};
        for (unsigned i = 0; i < blen; ++i) next[i] = steps[ls + i];
        steps = next;
        ensure_length(blen);
        loop_start = 0;
        loop_end = blen - 1;
        clamp_brace();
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
    case PadPage::PitchEnv: return PadPage::Chop;
    case PadPage::Chop: return PadPage::Envs;
    case PadPage::Envs: return PadPage::Sequencer;
    case PadPage::Filter: return PadPage::Chop;
    case PadPage::Mix: return PadPage::Sends;
    case PadPage::Sends: return PadPage::Envs;
    case PadPage::Launch: return PadPage::Filter;
    case PadPage::FiltEnv: return PadPage::Chop;
    default: return PadPage::Sequencer;
    }
}

inline VoiceParams apply_step_locks(VoiceParams base, const SeqStep& st) {
    // One recorded knob = one param only. Never latch siblings (Ash: cutoff
    // must not move when another filter/amp/pitch/trim lane is written).
    if (st.has_auto(AutoStart)) base.start = st.start;
    else if (st.lock_start) base.start = st.start;

    if (st.has_auto(AutoEnd)) base.end = st.end;
    else if (st.lock_end) base.end = st.end;

    if (st.has_auto(AutoLoop)) base.loop_point = st.loop_point;
    // Loop must stay inside the (possibly locked) start/end window.
    clamp_trim_markers(base);

    if (st.has_auto(AutoPitch)) base.transpose_semitones = st.pitch;
    else if (st.lock_pitch && !st.has_any_pitch_auto())
        base.transpose_semitones = st.pitch;

    if (st.has_auto(AutoFine)) base.fine_cents = st.fine_cents;
    if (st.has_auto(AutoOct)) base.octave = st.octave;

    if (st.has_auto(AutoAmpAtk)) base.amp_attack_ms = st.amp_attack_ms;
    if (st.has_auto(AutoAmpDec)) base.amp_decay_ms = st.amp_decay_ms;
    if (st.has_auto(AutoAmpSus)) base.amp_sustain = st.amp_sustain;
    if (st.has_auto(AutoAmpRel)) base.amp_release_ms = st.amp_release_ms;
    if (st.lock_amp && !st.has_any_amp_auto()) {
        // Legacy LOCK soft-tool only (no modern amp autos on this step).
        base.amp_mode = AmpEnvMode::LoopAd;
        base.amp_loop_ms = st.amp_loop_ms;
    }

    // Modern AutoFilt* bits only. Legacy lock_filt must NOT move cutoff when a
    // sibling filter lane (reso/atk/…) is written — that looked like phantom CUT jumps.
    if (st.has_auto(AutoFiltCut)) base.filter_base = st.filter_base;
    if (st.has_auto(AutoFiltReso)) base.filter_reso = st.filter_reso;
    // Type lock never writes cutoff (Ash — same isolation as reso).
    if (st.has_auto(AutoFiltType))
        base.filter_type = clamp_filter_type(int(std::round(st.filter_type)));
    if (st.has_auto(AutoFiltAmt)) base.filter_amount = st.filter_amount;
    if (st.has_auto(AutoFiltAtk)) base.filter_attack_ms = st.filter_attack_ms;
    if (st.has_auto(AutoFiltDec)) base.filter_decay_ms = st.filter_decay_ms;
    if (st.has_auto(AutoFiltSus)) base.filter_sustain = st.filter_sustain;
    return base;
}

// Continuous RECORD automation (Ash): glide between adjacent step locks.
// Discrete params (type / chop / oct / velocity) stay step-locked.
inline bool auto_param_smooth(AutoParam p) {
    switch (p) {
    case AutoFiltType:
    case AutoChop:
    case AutoOct:
    case AutoVelocity:
        return false;
    default:
        return true;
    }
}

// Fractional offset inside the brace (0 .. brace_len), same clock as clip playback.
inline float brace_step_position(int64_t sample_pos, double samples_per_beat,
                                 unsigned brace_len) {
    if (brace_len == 0) return 0.f;
    if (!(samples_per_beat > 0.0) || !std::isfinite(samples_per_beat)) return 0.f;
    const double frames_per_16th = samples_per_beat * 0.25;
    if (!(frames_per_16th > 1.0) || sample_pos < 0) return 0.f;
    const double step_f = double(sample_pos) / frames_per_16th;
    if (!std::isfinite(step_f) || step_f < 0.0) return 0.f;
    const double pos = std::fmod(step_f, double(brace_len));
    if (!std::isfinite(pos)) return 0.f;
    return float(pos < 0.0 ? pos + double(brace_len) : pos);
}

// Resolve one automation lane at a fractional brace position.
// Smooth params lerp when this step and the next both lock the lane; otherwise
// hold the current step (manual locks stay stepped across empty neighbours).
inline float smooth_auto_value(const ClipLane& lane, unsigned loop_start,
                               unsigned brace_len, float pos_in_brace,
                               AutoParam param, float pad_default) {
    if (brace_len == 0) return pad_default;
    float pos = pos_in_brace;
    if (!std::isfinite(pos) || pos < 0.f) pos = 0.f;
    unsigned i0 = unsigned(pos);
    if (i0 >= brace_len) i0 = brace_len - 1;
    float frac = pos - float(i0);
    if (frac < 0.f) frac = 0.f;
    if (frac > 1.f) frac = 1.f;
    const unsigned step0 = loop_start + i0;
    const unsigned step1 = loop_start + ((i0 + 1u) % brace_len);
    const SeqStep& a = lane.step_at(step0);
    const SeqStep& b = lane.step_at(step1);
    if (!a.has_auto(param)) return pad_default;
    const float va = seq_step_auto_value(a, param, VoiceParams {});
    if (!auto_param_smooth(param) || !b.has_auto(param) || frac <= 0.f)
        return va;
    const float vb = seq_step_auto_value(b, param, VoiceParams {});
    return va + (vb - va) * frac;
}

inline VoiceParams apply_smooth_step_locks(VoiceParams base, const ClipLane& lane,
                                          unsigned loop_start, unsigned brace_len,
                                          float pos_in_brace) {
    // Same isolation rules as apply_step_locks — one lane never latches siblings.
    auto take = [&](AutoParam p, float& dest) {
        const unsigned i0 = brace_len == 0 ? 0u
            : std::min(unsigned(std::max(0.f, pos_in_brace)), brace_len - 1u);
        const SeqStep& st = lane.step_at(loop_start + i0);
        if (!st.has_auto(p)) return;
        dest = smooth_auto_value(lane, loop_start, brace_len, pos_in_brace, p, dest);
    };
    take(AutoStart, base.start);
    take(AutoEnd, base.end);
    take(AutoLoop, base.loop_point);
    take(AutoPitch, base.transpose_semitones);
    take(AutoFine, base.fine_cents);
    take(AutoOct, base.octave);
    take(AutoAmpAtk, base.amp_attack_ms);
    take(AutoAmpDec, base.amp_decay_ms);
    take(AutoAmpSus, base.amp_sustain);
    take(AutoAmpRel, base.amp_release_ms);
    take(AutoFiltCut, base.filter_base);
    take(AutoFiltReso, base.filter_reso);
    {
        const unsigned i0 = brace_len == 0 ? 0u
            : std::min(unsigned(std::max(0.f, pos_in_brace)), brace_len - 1u);
        const SeqStep& st = lane.step_at(loop_start + i0);
        if (st.has_auto(AutoFiltType)) {
            const float v = smooth_auto_value(
                lane, loop_start, brace_len, pos_in_brace, AutoFiltType, float(base.filter_type));
            base.filter_type = clamp_filter_type(int(std::round(v)));
        }
    }
    take(AutoFiltAmt, base.filter_amount);
    take(AutoFiltAtk, base.filter_attack_ms);
    take(AutoFiltDec, base.filter_decay_ms);
    take(AutoFiltSus, base.filter_sustain);

    // Legacy LOCK soft-tool (no modern bits): still step-snapped.
    {
        const unsigned i0 = brace_len == 0 ? 0u
            : std::min(unsigned(std::max(0.f, pos_in_brace)), brace_len - 1u);
        const SeqStep& st = lane.step_at(loop_start + i0);
        if (st.lock_start && !st.has_auto(AutoStart)) base.start = st.start;
        if (st.lock_end && !st.has_auto(AutoEnd)) base.end = st.end;
        if (st.lock_pitch && !st.has_any_pitch_auto())
            base.transpose_semitones = st.pitch;
        if (st.lock_amp && !st.has_any_amp_auto()) {
            base.amp_mode = AmpEnvMode::LoopAd;
            base.amp_loop_ms = st.amp_loop_ms;
        }
    }
    return base;
}

// While RECORD is latched, keep the last written value across newly entered steps
// so a held knob does not drop back to the pad default between gestures.
inline void sticky_propagate_autos(SeqStep& dest, const SeqStep& src) {
    for (uint8_t i = 0; i < uint8_t(AutoCount); ++i) {
        const AutoParam p = AutoParam(i);
        if (!src.has_auto(p) || dest.has_auto(p)) continue;
        dest.set_auto(p, seq_step_auto_value(src, p, VoiceParams {}));
        if (p == AutoFxA || p == AutoFxB || p == AutoFxC)
            dest.fx_lock_slot = src.fx_lock_slot;
    }
}

struct PadCell {
    unsigned index = 0;
    std::string name;
    std::shared_ptr<const LoadedSample> sample;
    VoiceParams voice {};
    ClipLane clip {};
    LaunchMode launch_mode = LaunchMode::Toggle; // SEQ clip launch (Toggle=clip)
    // SAMPLE play (stock): one-shot default; Shift+Chop → NOTE ON
    // (pad: gate while held; seq: gate for one step / note length).
    bool sample_note_on = false;
    bool use_global_quant = true;
    LaunchQuant launch_quant = LaunchQuant::Step16th;
    // Audio mute (Ash): does NOT stop the clip sequencer. Dry silent; FX tails may remain.
    std::atomic<bool> audio_muted {false};
    LaunchQuant mute_quant = LaunchQuant::Bar; // mute/unmute lands on this grid
    std::atomic<bool> mute_pending {false};
    std::atomic<bool> mute_want {false};
    std::atomic<int64_t> mute_when {0};
    bool held = false;
    bool clip_want_on = false;
    float level = 0.9f;
    std::array<Voice, k_max_voices> voices {};
    // Sample Select audition. Outside `voices` so a sequence hit cannot choke it
    // and it cannot steal a pad or clip slot (Ash).
    Voice preview_voice {};

    // Pad FX — 4 insert slots (Ash). Soft B1 slots / B2 params / B3 mixer.
    std::array<InsertSlot, k_insert_slots> inserts {};
    InsertChain fx_chain {};
    uint8_t fx_slot = 0;          // selected insert 0..3
    int fx_catalog = 1;           // wheel cursor in InsertFx suite (skip Off at 0 for assign)
    PadFxView fx_view = PadFxView::Slots;

    // Sample Select raw preview (not pad trim/pitch/filter/FX).
    bool browser_preview_ = false;
    std::atomic<float> preview_gain {0.85f};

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

    // Waveform zoom (Shift+K1 start / Shift+K2 end) — display only. No zoom-level knob.
    float zoom_start = 0.f;
    float zoom_end = 0.f;
    float zoom_loop = 0.f; // unused (legacy)

    // RAM edit: normalize / trim-to-region. Project save writes a copy; library file stays.
    bool ram_edited = false;
    std::string library_path;

    // Chop slices (stock-like lazy + equal splits). Positions are sorted 0..1 starts.
    // Slice i plays [chops[i], chops[i+1]) with chops[chop_count]=1 implicitly.
    // Multi-pad lights are a Chop-mode overlay only — chops stay on this pad.
    std::array<float, k_max_chops> chops {};
    // Hardware pad that owns slice i during Chop overlay (-1 = unassigned).
    std::array<int8_t, k_max_chops> chop_pad {{
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}};
    unsigned chop_count = 0;
    bool chop_lazy_armed = false; // lazy session: further pads drop chops at playhead
    int chop_selected = -1;       // waveform/edit focus (slice index); -1 = none

    void clear_chops() {
        chops.fill(0.f);
        chop_pad.fill(int8_t(-1));
        chop_count = 0;
        chop_lazy_armed = false;
        chop_selected = -1;
    }

    // Equal splits: any n in 2..16 across the sample; pad i owns slice i (Ash).
    void equal_chop_split(unsigned n) {
        n = std::clamp(n, 2u, k_max_chops);
        chop_count = n;
        for (unsigned i = 0; i < n; ++i) {
            chops[i] = float(i) / float(n);
            chop_pad[i] = int8_t(i);
        }
        for (unsigned i = n; i < k_max_chops; ++i) {
            chops[i] = 0.f;
            chop_pad[i] = int8_t(-1);
        }
        chop_lazy_armed = false;
        chop_selected = 0;
    }

    // Slice index owned by hardware pad, or -1.
    int slice_for_pad(int pad_index) const {
        if (pad_index < 0 || pad_index >= int(k_num_pads)) return -1;
        for (unsigned i = 0; i < chop_count; ++i) {
            if (int(chop_pad[i]) == pad_index) return int(i);
        }
        return -1;
    }

    bool pad_has_chop(int pad_index) const { return slice_for_pad(pad_index) >= 0; }

    // Insert a chop at normalized pos for owner_pad; keep sorted; max k_max_chops.
    // Returns slice index or -1.
    int add_chop_at(float pos01, int owner_pad = -1) {
        pos01 = std::clamp(pos01, 0.f, 1.f);
        if (owner_pad < -1 || owner_pad >= int(k_num_pads)) owner_pad = -1;
        if (chop_count == 0) {
            chops[0] = 0.f;
            chop_pad[0] = int8_t(owner_pad);
            chop_count = 1;
            if (pos01 <= 0.001f) return 0;
        }
        // Reject near-duplicates (re-assign pad ownership to the press).
        for (unsigned i = 0; i < chop_count; ++i) {
            if (std::fabs(chops[i] - pos01) < 0.004f) {
                if (owner_pad >= 0) chop_pad[i] = int8_t(owner_pad);
                return int(i);
            }
        }
        if (chop_count >= k_max_chops) return -1;
        // Insert sorted — shift parallel chop_pad with chops.
        unsigned insert = chop_count;
        for (unsigned i = 0; i < chop_count; ++i) {
            if (pos01 < chops[i]) { insert = i; break; }
        }
        for (unsigned i = chop_count; i > insert; --i) {
            chops[i] = chops[i - 1];
            chop_pad[i] = chop_pad[i - 1];
        }
        chops[insert] = pos01;
        chop_pad[insert] = int8_t(owner_pad);
        ++chop_count;
        return int(insert);
    }

    // Slice i = [chops[i], next start) — last slice ends at sample end (Ash).
    bool chop_bounds(unsigned index, float& start01, float& end01) const {
        if (chop_count == 0) {
            start01 = 0.f;
            end01 = 1.f;
            return false;
        }
        index = std::min(index, chop_count - 1);
        start01 = chops[index];
        end01 = (index + 1 < chop_count) ? chops[index + 1] : 1.f;
        if (end01 <= start01) end01 = std::min(1.f, start01 + 0.01f);
        return true;
    }

    // Force VoiceParams into a slice window. Used by Chop overlay + AutoChop P-locks
    // so live_params cannot reopen end to the full sample (Ash: chop 12/16 bug).
    void apply_chop_bounds(VoiceParams& params, unsigned index,
                           bool force_one_shot = true) const {
        float a = 0.f, b = 1.f;
        if (!chop_bounds(index, a, b)) return;
        params.start = a;
        params.end = b;
        params.loop_point = std::clamp(params.loop_point, a, b);
        if (force_one_shot) params.loop_mode = LoopMode::OneShot;
        clamp_trim_markers(params);
    }

    void apply_chop_lock(VoiceParams& params, const SeqStep* step_locks) const {
        if (!step_locks || !step_locks->has_auto(AutoChop) || chop_count == 0) return;
        const unsigned idx = unsigned(std::clamp(
            int(step_locks->chop_index + 0.5f), 0, int(chop_count) - 1));
        apply_chop_bounds(params, idx, true);
    }

    // Move selected slice start (and previous end) / end (next start). Keeps order.
    // Markers only — never mutates pad.voice trim (Ash: unchopped playback stays).
    void nudge_chop_edge(unsigned index, bool edit_end, float pos01) {
        if (chop_count == 0 || index >= chop_count) return;
        pos01 = std::clamp(pos01, 0.f, 1.f);
        if (!edit_end) {
            const float lo = (index == 0) ? 0.f : chops[index - 1] + 0.004f;
            const float hi = (index + 1 < chop_count) ? chops[index + 1] - 0.004f : 0.996f;
            chops[index] = std::clamp(pos01, lo, hi);
        } else {
            // End of slice i is start of slice i+1 (or sample end for last).
            if (index + 1 >= chop_count) return; // last slice end fixed at 1
            const float lo = chops[index] + 0.004f;
            const float hi = (index + 2 < chop_count) ? chops[index + 2] - 0.004f : 0.996f;
            chops[index + 1] = std::clamp(pos01, lo, hi);
        }
    }

    // Remap / clear AutoChop locks after a slice is removed.
    void remap_autochop_after_remove(unsigned removed) {
        const unsigned len = clip.safe_length();
        for (unsigned s = 0; s < len; ++s) {
            auto& st = clip.steps[s];
            if (!st.has_auto(AutoChop)) continue;
            if (chop_count == 0) {
                st.clear_auto(AutoChop);
                continue;
            }
            int ci = int(st.chop_index + 0.5f);
            if (ci > int(removed)) --ci;
            ci = std::clamp(ci, 0, int(chop_count) - 1);
            st.chop_index = float(ci);
        }
    }

    // Erase one chop marker (Chop overlay Erase+pad). Sample assignment stays.
    // Returns true if a chop was removed.
    bool remove_chop(unsigned index) {
        if (chop_count == 0 || index >= chop_count) return false;
        for (unsigned i = index; i + 1 < chop_count; ++i) {
            chops[i] = chops[i + 1];
            chop_pad[i] = chop_pad[i + 1];
        }
        --chop_count;
        if (chop_count < k_max_chops) {
            chops[chop_count] = 0.f;
            chop_pad[chop_count] = int8_t(-1);
        }
        if (chop_selected == int(index))
            chop_selected = chop_count == 0 ? -1 : int(std::min(index, chop_count - 1));
        else if (chop_selected > int(index))
            --chop_selected;
        if (chop_count == 0) chop_lazy_armed = false;
        remap_autochop_after_remove(index);
        return true;
    }

    // Erase the chop owned by a hardware pad in the Chop overlay.
    bool remove_chop_for_pad(int pad_index) {
        const int idx = slice_for_pad(pad_index);
        if (idx < 0) return false;
        return remove_chop(unsigned(idx));
    }

    // Audition one slice on the Chop overlay (bounded start→next). Never launches
    // clip and never stops a running sequence — audit pool only (Ash isolation).
    void trigger_chop_slice(unsigned index, float velocity, unsigned host_sr) {
        auto keep = sample_ptr();
        if (!keep || !keep->ok() || chop_count == 0) return;
        index = std::min(index, chop_count - 1);
        chop_selected = int(index);
        VoiceParams params = voice;
        apply_chop_bounds(params, index, /*force_one_shot=*/params.loop_mode == LoopMode::OneShot);
        // Always bound end; if pad is looping, loop stays inside the slice window.
        float a = 0.f, b = 1.f;
        chop_bounds(index, a, b);
        params.start = a;
        params.end = b;
        clamp_trim_markers(params);
        // Leave clip voices alone so sequenced full-sample playback continues.
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) voices[i].force_stop();
        voices[k_clip_voices].note_on(std::move(keep), params, velocity, host_sr);
    }

    // Copy pad level into VoiceParams and push to every active voice slot.
    // Never note_on/note_off — editing SAMPLE must not choke or restart clips.
    void sync_edit_to_voice() {
        // Pull loop inside [start, end] whenever trim markers move (Ash).
        clamp_trim_markers(voice);
        voice.level = level;
        for (auto& v : voices) {
            if (v.active()) v.live_params(voice);
        }
    }

    void load(std::shared_ptr<const LoadedSample> s) {
        if (s) library_path = s->path;
        store_sample(std::move(s));
        voice.start = 0.f;
        voice.end = 1.f;
        voice.loop_point = 0.f;
        ram_edited = false;
        clear_chops();
        sync_edit_to_voice();
    }

    void release_clip_voices() {
        for (unsigned i = 0; i < k_clip_voices; ++i) voices[i].force_stop();
    }

    // NOTE ON seq: release at note length (amp release), not hard-stop.
    void gate_off_clip_voices() {
        for (unsigned i = 0; i < k_clip_voices; ++i) voices[i].note_off();
    }

    void release_audit_voices() {
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) voices[i].note_off();
    }

    void release_all() {
        release_clip_voices();
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) voices[i].force_stop();
        clear_browser_preview();
    }

    // Service / UI thread only — free deferred Voice sample buffers after stop.
    void release_sample_holds() {
        for (auto& v : voices) v.release_sample_holds();
        preview_voice.release_sample_holds();
        browser_preview_ = false;
    }

    // Clip/seq hit — mono choke inside the pad pool so fast loops never stack.
    // preview_voice is not in that pool: a running sequence must not stop,
    // restart, or mute the browser audition.
    void trigger_clip(float velocity, unsigned host_sr, const SeqStep* step_locks = nullptr) {
        auto keep = sample_ptr();
        if (!keep || !keep->ok()) return;
        sync_edit_to_voice();
        VoiceParams params = voice;
        if (step_locks) params = apply_step_locks(params, *step_locks);
        // AutoChop: slice start→next (or sample end). Must win over pad end=1.
        apply_chop_lock(params, step_locks);
        if (step_locks && step_locks->has_auto(AutoVelocity))
            velocity = step_locks->velocity;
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

    // Browser preview — the whole file Assign would load (raw buffer, start→end).
    // Not pad trim, pitch, filter, or inserts. Extra voice: does not steal a
    // pad/seq slot and does not stop those voices. Replacing this voice is how
    // moving to another file stops the previous preview only.
    void trigger_preview(std::shared_ptr<const LoadedSample> preview, float /*velocity*/,
                         unsigned host_sr) {
        if (!preview || !preview->ok()) {
            clear_browser_preview();
            return;
        }
        VoiceParams params {};
        params.start = 0.f;
        params.end = 1.f;
        params.loop_point = 0.f;
        params.reverse = false;
        params.loop_mode = LoopMode::OneShot;
        params.amp_mode = AmpEnvMode::Adsr;
        params.amp_attack_ms = 1.f;
        params.amp_decay_ms = 1.f;
        params.amp_sustain = 1.f; // hold full level until the file ends
        params.amp_release_ms = 20.f;
        params.filter_mode = FilterEnvMode::Off;
        params.filter_base = 1.f;
        params.filter_amount = 0.f;
        params.filter_reso = 0.f;
        params.pitch_env_mode = PitchEnvMode::Off;
        params.pitch_env_amount = 0.f;
        params.level = 1.f;
        // note_on retires any prior preview buffer before publishing the new one
        // (scroll audition must not UAF the audio thread — Ash blank-boot reset).
        preview_voice.note_on(std::move(preview), params, 1.f, host_sr);
        browser_preview_ = preview_voice.active();
    }

    void set_preview_gain(float g) { preview_gain.store(std::clamp(g, 0.05f, 1.f)); }
    void clear_browser_preview() {
        browser_preview_ = false;
        preview_voice.force_stop();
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

    // send_a / send_b are post-fader, post-insert taps (nullptr = ignore).
    // Browser preview stays dry and does not feed the sends.
    float render_voices(unsigned host_sr = 44100, float* send_a = nullptr,
                        float* send_b = nullptr) {
        float pad_sum = 0.f;
        for (unsigned i = 0; i < k_max_voices; ++i) {
            if (voices[i].active()) pad_sum += voices[i].process();
        }
        pad_sum *= std::clamp(level, 0.f, 1.f);
        // Audio mute: dry silent into FX so delay/reverb tails can keep ringing.
        // Preview is mixed after the chain so a mute cannot cut the audition.
        if (audio_muted.load(std::memory_order_relaxed) && !browser_preview_)
            pad_sum = 0.f;
        pad_sum = fx_chain.process(pad_sum, inserts, host_sr);
        // Mix K2/K3 = send amount into the two shared returns. Level stays pad.level.
        const float tap_a = browser_preview_ ? 0.f
            : pad_sum * std::clamp(voice.delay_mix, 0.f, 1.f);
        const float tap_b = browser_preview_ ? 0.f
            : pad_sum * std::clamp(voice.reverb_mix, 0.f, 1.f);
        if (send_a) *send_a = tap_a;
        if (send_b) *send_b = tap_b;
        // Raw preview: no pad level / inserts; live gain from right knob.
        // Own voice — a sequence choke of `voices` does not end it early.
        float preview_sum = 0.f;
        if (preview_voice.active()) preview_sum = preview_voice.process();
        return pad_sum + preview_sum * preview_gain.load();
    }

    void reorder_insert(int direction) {
        const int n = int(k_insert_slots);
        int from = int(fx_slot) % n;
        int to = from + direction;
        if (to < 0 || to >= n) return;
        std::swap(inserts[size_t(from)], inserts[size_t(to)]);
        fx_slot = uint8_t(to);
    }

    void assign_catalog_to_slot() {
        // Legacy Crush/Decimate bytes become Sample; anything else unknown is Off.
        const int raw = std::clamp(fx_catalog, 0, 255);
        inserts[fx_slot % k_insert_slots].type = insert_fx_from_raw(uint8_t(raw));
    }
};

inline void apply_step_insert_locks(PadCell& p, const SeqStep& st) {
    if (!st.has_auto(AutoFxA) && !st.has_auto(AutoFxB) && !st.has_auto(AutoFxC)) return;
    const unsigned s = st.fx_lock_slot % k_insert_slots;
    if (st.has_auto(AutoFxA)) p.inserts[s].a = st.fx_a;
    if (st.has_auto(AutoFxB)) p.inserts[s].b = st.fx_b;
    if (st.has_auto(AutoFxC)) p.inserts[s].c = st.fx_c;
}

inline void apply_smooth_insert_locks(PadCell& p, const ClipLane& lane,
                                      unsigned loop_start, unsigned brace_len,
                                      float pos_in_brace) {
    const unsigned i0 = brace_len == 0 ? 0u
        : std::min(unsigned(std::max(0.f, pos_in_brace)), brace_len - 1u);
    const SeqStep& st = lane.step_at(loop_start + i0);
    if (!st.has_auto(AutoFxA) && !st.has_auto(AutoFxB) && !st.has_auto(AutoFxC)) return;
    const unsigned s = st.fx_lock_slot % k_insert_slots;
    if (st.has_auto(AutoFxA))
        p.inserts[s].a = smooth_auto_value(
            lane, loop_start, brace_len, pos_in_brace, AutoFxA, p.inserts[s].a);
    if (st.has_auto(AutoFxB))
        p.inserts[s].b = smooth_auto_value(
            lane, loop_start, brace_len, pos_in_brace, AutoFxB, p.inserts[s].b);
    if (st.has_auto(AutoFxC))
        p.inserts[s].c = smooth_auto_value(
            lane, loop_start, brace_len, pos_in_brace, AutoFxC, p.inserts[s].c);
}

} // namespace sg
