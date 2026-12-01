// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/engine.h"
#include "sample_glitch/sample_io.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sg {
namespace {
float main_volume_gain_local(uint8_t value) {
    float position = (value > 127 ? 127 : value) / 127.0f;
    return position * position;
}
} // namespace

Engine::Engine() {
    for (unsigned i = 0; i < k_num_pads; ++i) {
        pads[i].index = i;
        pads[i].name = "Pad " + std::to_string(i + 1);
        // 32-step lanes so Ash can zoom into denser patterns; brace = active loop.
        pads[i].clip.ensure_length(32);
        pads[i].clip.loop_start = 0;
        pads[i].clip.loop_end = 15;
        pads[i].clip.clamp_brace();
        // Both pads start as audible micro-sound cells (Ash testable slice).
        pads[i].voice.amp_mode = AmpEnvMode::LoopAd;
        pads[i].voice.filter_mode = FilterEnvMode::LoopAd;
        pads[i].voice.filter_amount = 0.75f;
        if (i == 0) {
            for (unsigned s = 0; s < 16; s += 4) pads[i].clip.steps[s].on = true;
            pads[i].clip.steps[16].on = true;
            pads[i].clip.steps[20].on = true;
            pads[i].clip.steps[24].on = true;
            pads[i].clip.steps[28].on = true;
            pads[i].launch_mode = LaunchMode::Toggle;
            pads[i].voice.loop_mode = LoopMode::Forward;
            pads[i].voice.amp_loop_ms = 35.f;       // snappy pump
            pads[i].voice.filter_base = 0.55f;
            pads[i].voice.filter_loop_ms = 55.f;
            pads[i].voice.start = 0.f;
            pads[i].voice.end = 0.45f;
        } else {
            pads[i].clip.steps[2].on = true;
            pads[i].clip.steps[6].on = true;
            pads[i].clip.steps[10].on = true;
            pads[i].clip.steps[14].on = true;
            pads[i].clip.steps[18].on = true;
            pads[i].clip.steps[22].on = true;
            pads[i].clip.steps[26].on = true;
            pads[i].clip.steps[30].on = true;
            pads[i].clip.loop_end = 7; // shorter brace for denser clip feel
            pads[i].clip.clamp_brace();
            pads[i].launch_mode = LaunchMode::Toggle;
            pads[i].voice.loop_mode = LoopMode::PingPong;
            pads[i].voice.amp_loop_ms = 18.f;       // snappier
            pads[i].voice.filter_base = 0.28f;
            pads[i].voice.filter_loop_ms = 90.f;
            pads[i].voice.start = 0.08f;
            pads[i].voice.end = 0.42f;
            pads[i].voice.transpose_semitones = 12.f;
        }
    }
    refresh_card();
    queue_demo_if_empty();
}

void Engine::refresh_card() {
    std::lock_guard<std::mutex> guard(browser_lock);
    card = discover_card();
    if (browser_folder.empty()) browser_folder = card.default_folder;
    browser_entries = list_browser_folder(browser_folder, card, true);
    browser_cursor.store(0);
    browser_dirty.store(false);
    if (!card.card_top.empty())
        set_status("card " + card.card_top);
    else
        set_status("no card — demos");
}

void Engine::open_browser() {
    refresh_card();
    page.store(uint8_t(PadPage::Browser));
    set_status("Browse samples");
}

void Engine::browser_up() {
    std::lock_guard<std::mutex> guard(browser_lock);
    if (browser_folder.empty()) return;
    auto parent = std::filesystem::path(browser_folder).parent_path().string();
    if (!card.card_top.empty() && browser_folder == card.card_top) return;
    if (!card.card_top.empty() && parent.size() < card.card_top.size()) parent = card.card_top;
    browser_folder = parent.empty() ? card.card_top : parent;
    browser_entries = list_browser_folder(browser_folder, card, true);
    browser_cursor.store(0);
}

void Engine::browser_move(int delta) {
    std::lock_guard<std::mutex> guard(browser_lock);
    if (browser_entries.empty()) return;
    int n = int(browser_entries.size());
    int cur = browser_cursor.load();
    cur = (cur + delta) % n;
    if (cur < 0) cur += n;
    browser_cursor.store(cur);
}

void Engine::browser_activate() {
    BrowserEntry chosen;
    {
        std::lock_guard<std::mutex> guard(browser_lock);
        int cur = browser_cursor.load();
        if (cur < 0 || cur >= int(browser_entries.size())) return;
        chosen = browser_entries[size_t(cur)];
        if (chosen.is_folder) {
            browser_folder = chosen.path;
            browser_entries = list_browser_folder(browser_folder, card, true);
            browser_cursor.store(0);
            set_status(chosen.name);
            return;
        }
    }
    queue_load_file(focused.load(), chosen.path);
    set_sample_sub(SampleSub::Trim); // stock: load → SAMPLE trim
}

void Engine::queue_load_file(int pad_index, const std::string& path) {
    std::lock_guard<std::mutex> guard(load_lock);
    pending_load.kind = LoadRequestKind::File;
    pending_load.pad = std::clamp(pad_index, 0, int(k_num_pads) - 1);
    pending_load.path = path;
    set_status("load " + std::filesystem::path(path).filename().string());
}

void Engine::queue_demo_if_empty() {
    std::lock_guard<std::mutex> guard(load_lock);
    // Always seed demos at boot; file loads replace them.
    pending_load.kind = LoadRequestKind::Demo;
    pending_load.pad = -1; // means both
    pending_load.path.clear();
}

bool Engine::service_loads() {
    LoadRequest req;
    {
        std::lock_guard<std::mutex> guard(load_lock);
        req = pending_load;
        pending_load.kind = LoadRequestKind::None;
    }
    if (req.kind == LoadRequestKind::None) return false;

    auto assign = [&](int pad, std::shared_ptr<const LoadedSample> sample) {
        if (pad < 0 || pad >= int(k_num_pads) || !sample || !sample->ok()) return;
        std::atomic_store_explicit(&live_samples[size_t(pad)], sample, std::memory_order_release);
        pads[size_t(pad)].load(sample);
        set_status(pads[size_t(pad)].name + " ← " + sample->name);
    };

    if (req.kind == LoadRequestKind::Demo) {
        assign(0, std::make_shared<LoadedSample>(synth_demo("kick")));
        assign(1, std::make_shared<LoadedSample>(synth_demo("glitch")));
        // Prefer card files when present (first wav in default folder).
        std::lock_guard<std::mutex> guard(browser_lock);
        auto entries = list_browser_folder(card.default_folder, card, false);
        std::vector<std::string> files;
        for (const auto& e : entries)
            if (!e.is_folder) files.push_back(e.path);
        if (!files.empty()) {
            auto a = std::make_shared<LoadedSample>(load_audio_file(files[0]));
            if (a->ok()) assign(0, a);
            if (files.size() > 1) {
                auto b = std::make_shared<LoadedSample>(load_audio_file(files[1]));
                if (b->ok()) assign(1, b);
            } else if (a->ok()) {
                assign(1, a);
            }
        }
        return true;
    }

    auto loaded = std::make_shared<LoadedSample>(load_audio_file(req.path));
    if (!loaded->ok()) {
        set_status("fail " + loaded->error);
        return true;
    }
    assign(req.pad, loaded);
    return true;
}

void Engine::audio_opened(unsigned rate) {
    clock.set_sample_rate(rate);
}

void Engine::apply_due_launches() {
    PendingLaunch due[4];
    unsigned n = clock.pop_due(due, 4);
    for (unsigned i = 0; i < n; ++i) {
        if (due[i].pad < 0 || due[i].pad >= int(k_num_pads)) continue;
        auto& p = pads[size_t(due[i].pad)];
        p.clip.playing = due[i].want_on;
        if (!due[i].want_on) {
            p.clip.last_tick_step = -1;
            p.release_all();
        }
    }
}

void Engine::render(float* interleaved_stereo, unsigned frames) {
    apply_due_launches();
    const unsigned sr = clock.sample_rate();
    const double spb = clock.samples_per_beat();
    const double frames_per_16th = spb * 0.25;

    for (unsigned i = 0; i < frames; ++i) {
        // Per-pad clip sequencers: independent lengths, tempo-locked.
        if (clock.running() && frames_per_16th > 1.0) {
            const int64_t abs = clock.sample_pos() + i;
            for (auto& p : pads) {
                if (!p.clip.playing || p.clip.muted) continue;
                const unsigned len = p.clip.safe_length();
                if (len == 0) continue;
                // Clip always loops the brace (active step range), not the full lane.
                const ClipLane& lane = static_cast<const ClipLane&>(p.clip);
                const unsigned ls = lane.safe_loop_start();
                const unsigned le = lane.safe_loop_end();
                const unsigned brace = le >= ls ? (le - ls + 1u) : 1u;
                const double step_f = double(abs) / frames_per_16th;
                if (!std::isfinite(step_f) || step_f < 0.0) continue;
                const unsigned step = ls + static_cast<unsigned>(std::fmod(step_f, double(brace)));
                if (int(step) != p.clip.last_tick_step) {
                    p.clip.last_tick_step = int(step);
                    p.clip.step_index = step;
                    // Const access only — never ensure_length on the audio thread.
                    const auto& st = lane.step_at(step);
                    // Choke prior voices — overlapping envs were stacking as doubles.
                    if (st.on) p.trigger(st.velocity, sr, false, &st, true);
                }
            }
        }

        float mix = 0.f;
        for (auto& p : pads) mix += p.render_voices();
        float g = main_volume_gain_local(main_volume.load());
        mix = std::clamp(mix * g, -0.95f, 0.95f);
        interleaved_stereo[2 * i] = mix;
        interleaved_stereo[2 * i + 1] = mix;
    }
    clock.advance(frames);
}

void Engine::pad_press(int pad_index, float velocity) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    focused.store(pad_index);
    auto& p = pads[size_t(pad_index)];
    p.held = true;
    const unsigned sr = clock.sample_rate();

    switch (p.launch_mode) {
    case LaunchMode::Gate:
        // Don't layer a live Gate hit on top of an already-running clip lane.
        if (p.clip.playing) break;
        p.trigger(velocity, sr, true, nullptr, true);
        break;
    case LaunchMode::OneShot: {
        if (p.clip.playing) break; // clip owns the hits — no stacked one-shot
        // Gate stays on with sustain 0 so attack→decay speaks once.
        VoiceParams snap = p.voice;
        snap.amp_mode = AmpEnvMode::Adsr;
        snap.amp_sustain = 0.f;
        snap.amp_decay_ms = std::max(snap.amp_decay_ms, 120.f);
        auto keep = p.sample_ptr();
        if (!keep || !keep->ok()) break;
        for (auto& v : p.voices) v.note_off();
        p.voices[0].note_on(std::move(keep), snap, velocity, sr);
        break;
    }
    case LaunchMode::Toggle:
        p.clip_want_on = !p.clip.playing;
        clock.schedule(pad_index, p.clip_want_on, p.launch_quant, p.use_global_quant);
        if (p.clip_want_on && quant_beats(p.use_global_quant ? clock.global_quant() : p.launch_quant) <= 0.f) {
            p.clip.playing = true;
            p.clip.last_tick_step = -1; // allow first brace step to fire cleanly
        }
        if (!p.clip_want_on && quant_beats(p.use_global_quant ? clock.global_quant() : p.launch_quant) <= 0.f) {
            p.clip.playing = false;
            p.clip.last_tick_step = -1;
            p.release_all();
        }
        break;
    }
}

void Engine::pad_release(int pad_index) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    auto& p = pads[size_t(pad_index)];
    p.held = false;
    if (p.launch_mode == LaunchMode::Gate) p.release_all();
}

void Engine::seq_pad_note_entry(int pad_index, float velocity) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    focused.store(pad_index);
    auto& p = pads[size_t(pad_index)];
    p.clip.ensure_length(p.clip.safe_length());
    clamp_seq_cursor();
    const unsigned step = unsigned(seq_cursor_clamped());
    p.clip.toggle_step(step, velocity);
    const bool on = p.clip.step_at(step).on;
    // Audition only when the clip is idle. If the lane is already playing, the
    // audio-thread step tick owns the hit — auditioning here doubles the note.
    if (on && !p.clip.playing)
        p.trigger(velocity, clock.sample_rate(), false, nullptr, true);
    set_status(p.name + (on ? " step on " : " step off ") + std::to_string(step + 1));
}

void Engine::set_status(std::string_view text) {
    // Write the inactive buffer, then publish with a release on the epoch.
    const unsigned epoch = status_epoch_.load(std::memory_order_relaxed);
    auto& buf = ((epoch + 1) & 1u) ? status_buf1_ : status_buf0_;
    const size_t n = std::min(text.size(), buf.size() - 1);
    if (n) std::memcpy(buf.data(), text.data(), n);
    buf[n] = '\0';
    status_epoch_.store(epoch + 1, std::memory_order_release);
}

std::string Engine::status_text() const {
    const unsigned epoch = status_epoch_.load(std::memory_order_acquire);
    const auto& buf = (epoch & 1u) ? status_buf1_ : status_buf0_;
    return std::string(buf.data());
}

void Engine::select_pad(int pad_index) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    focused.store(pad_index);
    set_status(pads[size_t(pad_index)].name + " selected");
}

void Engine::enter_sample_mode() {
    primary.store(uint8_t(PrimaryMode::Sample));
    set_sample_sub(SampleSub(sample_sub.load()));
}

void Engine::enter_seq_mode() {
    primary.store(uint8_t(PrimaryMode::Seq));
    page.store(uint8_t(PadPage::Sequencer));
    clamp_seq_cursor();
    follow_seq_view();
    set_status("SEQ — wheel scroll+press enter notes · each pad own lane");
}

void Engine::set_sample_sub(SampleSub sub) {
    primary.store(uint8_t(PrimaryMode::Sample));
    sample_sub.store(uint8_t(sub));
    page.store(uint8_t(page_for_sample_sub(sub)));
    set_status(std::string("SAMPLE · ") + sample_sub_label(sub)
               + " — pad selects (no trigger)");
}

void Engine::set_seq_sub(SeqSub sub) {
    primary.store(uint8_t(PrimaryMode::Seq));
    seq_sub.store(uint8_t(sub));
    page.store(uint8_t(PadPage::Sequencer));
    clamp_seq_cursor();
    follow_seq_view();
    set_status(std::string("SEQ · ") + seq_sub_label(sub));
}

void Engine::flip_sample_soft_bank() {
    sample_soft_bank.store(uint8_t(sample_soft_bank.load() ^ 1u));
    const unsigned b = sample_soft_bank.load();
    set_status(b ? "soft: FILT | CHOP | LAUNCH" : "soft: TRIM | ENV | PITCH");
}

void Engine::apply_sample_soft(unsigned soft_index) {
    const unsigned bank = sample_soft_bank.load() & 1u;
    if (bank && soft_index == 2u) {
        // Bank1 B3 = cycle launch mode (clip/gate/one-shot).
        cycle_launch_mode(focused.load());
        return;
    }
    set_sample_sub(sample_soft_choice(bank, soft_index));
}

void Engine::apply_seq_soft(unsigned soft_index) {
    switch (soft_index) {
    case 0: set_seq_sub(SeqSub::Brace); break;
    case 1: set_seq_sub(SeqSub::Zoom); break;
    case 2:
        // Notes are wheel-only — B3 arms step locks for knobs.
        set_seq_sub(SeqSub::Lock);
        arm_lock_step_at_cursor();
        break;
    default: set_seq_sub(SeqSub::Grid); break;
    }
}

void Engine::enter_sequencer_page() {
    enter_seq_mode();
}

void Engine::enter_trim_page() {
    set_sample_sub(SampleSub::Trim);
}

void Engine::enter_pitch_page() {
    set_sample_sub(SampleSub::Pitch);
}

void Engine::enter_chop_page() {
    set_sample_sub(SampleSub::Chop);
}

void Engine::enter_envs_page() {
    set_sample_sub(SampleSub::Env);
}

void Engine::enter_filter_page() {
    set_sample_sub(SampleSub::Filter);
}

void Engine::arm_lock_step_at_cursor() {
    clamp_seq_cursor();
    const int step = seq_cursor_clamped();
    lock_step.store(step, std::memory_order_relaxed);
    set_status("armed step " + std::to_string(step + 1) + " — knobs = step locks");
}

void Engine::half_length() {
    focus().clip.half();
    clamp_seq_cursor();
    follow_seq_view();
    set_status(focus().name + " HALF SEQ len " + std::to_string(focus().clip.safe_length()));
}
void Engine::double_length() {
    focus().clip.double_length();
    clamp_seq_cursor();
    follow_seq_view();
    set_status(focus().name + " DOUBLE SEQ len " + std::to_string(focus().clip.safe_length()));
}
void Engine::half_speed() {
    focus().clip.half_speed();
    clamp_seq_cursor();
    follow_seq_view();
    set_status(focus().name + " HALF SPEED");
}
void Engine::double_speed() {
    focus().clip.double_speed();
    clamp_seq_cursor();
    follow_seq_view();
    set_status(focus().name + " DOUBLE SPEED");
}

void Engine::cycle_launch_mode(int pad_index) {
    auto& p = pad(pad_index);
    p.launch_mode = LaunchMode((uint8_t(p.launch_mode) + 1) % 3);
    set_status(std::string("LAUNCH ") + launch_name(p.launch_mode));
}

void Engine::cycle_sample_loop(int pad_index) {
    auto& p = pad(pad_index);
    auto& v = p.voice;
    v.loop_mode = LoopMode((uint8_t(v.loop_mode) + 1) % 5);
    if (v.loop_mode == LoopMode::Scrub && v.loop_length_ms <= 0.f)
        v.loop_length_ms = 40.f;
    p.sync_edit_to_voice();
    set_status(std::string("SAMPLE LOOP ") + loop_mode_name(v.loop_mode));
}

void Engine::clamp_seq_cursor() {
    const int len = int(focus().clip.safe_length());
    if (len <= 0) { seq_cursor.store(0, std::memory_order_relaxed); return; }
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < 0 || cur >= len) {
        cur = ((cur % len) + len) % len;
        seq_cursor.store(cur, std::memory_order_relaxed);
    }
}

int Engine::seq_cursor_clamped() const {
    const int len = int(pads[size_t(std::clamp(focused.load(), 0, int(k_num_pads) - 1))].clip.safe_length());
    if (len <= 0) return 0;
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < 0 || cur >= len) return ((cur % len) + len) % len;
    return cur;
}

void Engine::move_seq_cursor(int delta) {
    // HARD PATH (Ash wheel scroll): atomics only. No locks / status / sample.
    if (delta == 0) return;
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < 0 || cur >= len) cur = 0;
    // Keep delta tiny (surface sends ±1..±63); avoid wild jumps from bad MIDI.
    if (delta > 8) delta = 8;
    if (delta < -8) delta = -8;
    int next = cur + delta;
    while (next < 0) next += len;
    while (next >= len) next -= len;
    seq_cursor.store(next, std::memory_order_relaxed);
    follow_seq_view();
}

void Engine::set_seq_cursor(int index) {
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    int next = index;
    if (len <= 0) { seq_cursor.store(0, std::memory_order_relaxed); return; }
    next %= len;
    if (next < 0) next += len;
    seq_cursor.store(next, std::memory_order_relaxed);
    follow_seq_view();
}

void Engine::toggle_step_at_cursor() {
    clamp_seq_cursor();
    const unsigned step = unsigned(seq_cursor_clamped());
    focus().clip.toggle_step(step);
    const bool on = focus().clip.step_at(step).on;
    set_status(std::string("step ") + std::to_string(step + 1) + (on ? " ON" : " OFF"));
}

void Engine::clear_focused_lane() {
    auto& c = focus().clip;
    c.ensure_length(c.safe_length());
    for (unsigned i = 0; i < c.safe_length(); ++i) c.steps[i] = {};
    clear_seq_selection();
    clamp_seq_cursor();
    set_status(focus().name + " lane cleared");
}

void Engine::clear_seq_selection() {
    seq_sel_anchor.store(-1, std::memory_order_relaxed);
    seq_sel_end.store(-1, std::memory_order_relaxed);
}

void Engine::begin_seq_multiselect() {
    clamp_seq_cursor();
    const int cur = seq_cursor_clamped();
    seq_sel_anchor.store(cur, std::memory_order_relaxed);
    seq_sel_end.store(cur, std::memory_order_relaxed);
    set_status("multi-select from step " + std::to_string(cur + 1) + " · wheel extends");
}

void Engine::move_seq_cursor_selecting(int delta) {
    if (delta == 0) return;
    if (seq_sel_anchor.load(std::memory_order_relaxed) < 0)
        begin_seq_multiselect();
    move_seq_cursor(delta);
    seq_sel_end.store(seq_cursor_clamped(), std::memory_order_relaxed);
    set_status("select " + std::to_string(seq_sel_lo() + 1) + "-"
               + std::to_string(seq_sel_hi() + 1));
}

bool Engine::seq_selection_active() const {
    return seq_sel_anchor.load(std::memory_order_relaxed) >= 0
        && seq_sel_end.load(std::memory_order_relaxed) >= 0;
}

int Engine::seq_sel_lo() const {
    const int a = seq_sel_anchor.load(std::memory_order_relaxed);
    const int b = seq_sel_end.load(std::memory_order_relaxed);
    if (a < 0 || b < 0) return seq_cursor_clamped();
    return std::min(a, b);
}

int Engine::seq_sel_hi() const {
    const int a = seq_sel_anchor.load(std::memory_order_relaxed);
    const int b = seq_sel_end.load(std::memory_order_relaxed);
    if (a < 0 || b < 0) return seq_cursor_clamped();
    return std::max(a, b);
}

void Engine::copy_seq_selection() {
    auto& c = focus().clip;
    c.ensure_length(c.safe_length());
    const int lo = seq_selection_active() ? seq_sel_lo() : seq_cursor_clamped();
    const int hi = seq_selection_active() ? seq_sel_hi() : seq_cursor_clamped();
    const int len = int(c.safe_length());
    seq_clip_len_ = 0;
    for (int i = lo; i <= hi && i < len && seq_clip_len_ < k_max_steps; ++i)
        seq_clip_[seq_clip_len_++] = c.steps[size_t(i)];
    set_status("copied " + std::to_string(seq_clip_len_) + " step(s) · Shift+wheel-press paste");
}

void Engine::paste_seq_at_cursor() {
    if (seq_clip_len_ == 0) {
        set_status("clipboard empty — Shift+Erase to copy");
        return;
    }
    auto& c = focus().clip;
    c.ensure_length(c.safe_length());
    clamp_seq_cursor();
    const unsigned start = unsigned(seq_cursor_clamped());
    const unsigned need = start + seq_clip_len_;
    if (need > c.safe_length())
        c.ensure_length(std::min(k_max_steps, need));
    for (unsigned i = 0; i < seq_clip_len_; ++i) {
        const unsigned dst = start + i;
        if (dst >= c.safe_length()) break;
        c.steps[dst] = seq_clip_[i];
    }
    set_status("pasted " + std::to_string(seq_clip_len_) + " at step "
               + std::to_string(start + 1));
}

void Engine::set_loop_brace_start(unsigned step) {
    auto& c = focus().clip;
    c.ensure_length(c.safe_length());
    const unsigned len = c.safe_length();
    c.loop_start = std::min(step, len - 1);
    if (c.loop_end < c.loop_start) c.loop_end = c.loop_start;
    c.clamp_brace();
    set_status("BRACE " + std::to_string(c.safe_loop_start() + 1) + "-"
        + std::to_string(c.safe_loop_end() + 1) + " (clip loops here)");
}

void Engine::set_loop_brace_end(unsigned step) {
    auto& c = focus().clip;
    c.ensure_length(c.safe_length());
    const unsigned len = c.safe_length();
    c.loop_end = std::min(step, len - 1);
    if (c.loop_end < c.loop_start) c.loop_start = c.loop_end;
    c.clamp_brace();
    set_status("BRACE " + std::to_string(c.safe_loop_start() + 1) + "-"
        + std::to_string(c.safe_loop_end() + 1) + " (clip loops here)");
}

int Engine::seq_zoom_clamped() const {
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    int z = seq_zoom.load(std::memory_order_relaxed);
    if (z < 4) z = 4;
    if (z > 64) z = 64;
    if (z > len) z = std::max(1, len);
    return z;
}

int Engine::seq_view_clamped() const {
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    const int z = seq_zoom_clamped();
    int v = seq_view.load(std::memory_order_relaxed);
    const int max_v = std::max(0, len - z);
    if (v < 0) v = 0;
    if (v > max_v) v = max_v;
    return v;
}

void Engine::follow_seq_view() {
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    int z = seq_zoom.load(std::memory_order_relaxed);
    if (z < 4) z = 4;
    if (z > 64) z = 64;
    if (z > len) z = std::max(1, len);
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < 0 || cur >= len) cur = 0;
    int v = seq_view.load(std::memory_order_relaxed);
    if (cur < v) v = cur;
    else if (cur >= v + z) v = cur - z + 1;
    const int max_v = std::max(0, len - z);
    if (v < 0) v = 0;
    if (v > max_v) v = max_v;
    seq_view.store(v, std::memory_order_relaxed);
    seq_zoom.store(z, std::memory_order_relaxed);
}

void Engine::nudge_seq_zoom(int direction) {
    if (direction == 0) return;
    int z = seq_zoom_clamped();
    if (direction < 0) z = std::max(4, z / 2);       // zoom in = fewer bars
    else z = std::min(64, std::max(4, z * 2));        // zoom out
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    if (z > len) z = std::max(1, len);
    seq_zoom.store(z, std::memory_order_relaxed);
    follow_seq_view();
    set_status("ZOOM " + std::to_string(z) + " steps  (Shift−/+ also)");
}

void Engine::set_seq_zoom_from_knob(float t01) {
    t01 = std::clamp(t01, 0.f, 1.f);
    // Discrete: 4 / 8 / 16 / 32 / 64
    static constexpr int stops[] = {4, 8, 16, 32, 64};
    const int idx = std::clamp(int(t01 * 4.999f), 0, 4);
    int z = stops[idx];
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    if (z > len) z = std::max(1, len);
    seq_zoom.store(z, std::memory_order_relaxed);
    follow_seq_view();
}

void Engine::nudge_edit(int which, float delta) {
    auto& v = focus().voice;
    if (which == 0) v.start = std::clamp(v.start + delta, 0.f, 1.f);
    else if (which == 1) v.end = std::clamp(v.end + delta, 0.f, 1.f);
    else if (which == 2) v.transpose_semitones = std::clamp(v.transpose_semitones + delta, -72.f, 72.f);
    else if (which == 3) {
        v.amp_mode = AmpEnvMode::LoopAd;
        v.amp_loop_ms = std::clamp(v.amp_loop_ms + delta, 5.f, 2000.f);
    } else if (which == 4) {
        v.filter_mode = FilterEnvMode::LoopAd;
        v.filter_base = std::clamp(v.filter_base + delta, 0.f, 1.f);
        if (v.filter_amount < 0.25f) v.filter_amount = 0.7f;
    } else if (which == 5) {
        v.filter_mode = FilterEnvMode::LoopAd;
        v.filter_loop_ms = std::clamp(v.filter_loop_ms + delta, 5.f, 2000.f);
        if (v.filter_amount < 0.25f) v.filter_amount = 0.7f;
    }
    focus().sync_edit_to_voice();
}

void Engine::enter_project_page() {
    // Stock: Shift+Pad16 PROJECT. 2-pad app: Pad FX opens Project. Never stops clips.
    page.store(uint8_t(PadPage::Project));
    set_status("PROJECT — B1 save · B2 load · B3 new");
}

bool Engine::save_focused_sample() {
    // Stock: Shift+Sample Select = SAVE SAMPLE.
    refresh_card();
    auto sample = focus().sample_ptr();
    if (!sample || !sample->ok()) {
        set_status("save sample: empty pad");
        return false;
    }
    std::string dir;
    if (!card.card_top.empty()) {
        dir = (std::filesystem::path(card.card_top) / "MPG" / "samples").string();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    }
    if (dir.empty()) {
        set_status("save sample: no card");
        return false;
    }
    std::string base = sample->name.empty() ? ("pad" + std::to_string(focused.load() + 1)) : sample->name;
    auto dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    for (char& c : base)
        if (c == '/' || c == '\\' || c == ' ') c = '_';
    const std::string path = (std::filesystem::path(dir) / (base + ".wav")).string();
    std::string err;
    if (!write_wav_mono(path, sample->mono, sample->sample_rate ? sample->sample_rate : 44100, err)) {
        set_status("save fail " + err);
        return false;
    }
    set_status("saved " + std::filesystem::path(path).filename().string());
    browser_dirty.store(true);
    return true;
}

namespace {
std::string project_path_for(const CardDiscovery& card) {
    if (card.card_top.empty()) return {};
    auto dir = std::filesystem::path(card.card_top) / "MPG" / "projects";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / "glitch2pad.txt").string();
}
} // namespace

bool Engine::save_project() {
    refresh_card();
    const std::string path = project_path_for(card);
    if (path.empty()) {
        set_status("save project: no card");
        return false;
    }
    std::ofstream out(path);
    if (!out) {
        set_status("save project: cannot write");
        return false;
    }
    out << "sg2pad 1\n";
    out << "tempo " << clock.tempo() << "\n";
    out << "quant " << int(clock.global_quant()) << "\n";
    for (unsigned i = 0; i < k_num_pads; ++i) {
        const auto& p = pads[i];
        auto sample = p.sample_ptr();
        out << "pad " << i << "\n";
        out << "path " << (sample ? sample->path : "") << "\n";
        out << "name " << (sample ? sample->name : "") << "\n";
        out << "launch " << int(p.launch_mode) << "\n";
        out << "loop " << int(p.voice.loop_mode) << "\n";
        out << "start " << p.voice.start << " end " << p.voice.end << "\n";
        out << "pitch " << p.voice.transpose_semitones << "\n";
        out << "amp " << int(p.voice.amp_mode) << " " << p.voice.amp_loop_ms << "\n";
        out << "filt " << int(p.voice.filter_mode) << " " << p.voice.filter_base << " "
            << p.voice.filter_amount << " " << p.voice.filter_loop_ms << "\n";
        out << "level " << p.level << "\n";
        out << "len " << p.clip.safe_length() << " brace " << p.clip.safe_loop_start() << " "
            << p.clip.safe_loop_end() << "\n";
        out << "steps";
        const unsigned len = p.clip.safe_length();
        for (unsigned s = 0; s < len; ++s) out << " " << (p.clip.steps[s].on ? 1 : 0);
        out << "\n";
    }
    set_status("project saved MPG/projects/glitch2pad.txt");
    return true;
}

bool Engine::load_project() {
    refresh_card();
    const std::string path = project_path_for(card);
    if (path.empty()) {
        set_status("load project: no card");
        return false;
    }
    std::ifstream in(path);
    if (!in) {
        set_status("load project: missing");
        return false;
    }
    std::string tag;
    in >> tag;
    int ver = 0;
    in >> ver;
    if (tag != "sg2pad" || ver < 1) {
        set_status("load project: bad file");
        return false;
    }
    // Keep clips running — only replace pad sound/seq state.
    std::string key;
    int cur = -1;
    while (in >> key) {
        if (key == "tempo") {
            float t = 120.f;
            in >> t;
            clock.set_tempo(t);
        } else if (key == "quant") {
            int q = 0;
            in >> q;
            clock.set_global_quant(LaunchQuant(std::clamp(q, 0, int(LaunchQuant::Count) - 1)));
        } else if (key == "pad") {
            in >> cur;
        } else if (cur < 0 || cur >= int(k_num_pads)) {
            continue;
        } else if (key == "path") {
            std::string ppath;
            std::getline(in >> std::ws, ppath);
            if (!ppath.empty() && ppath != "demo" && std::filesystem::exists(ppath))
                queue_load_file(cur, ppath);
        } else if (key == "name") {
            std::string ignore;
            std::getline(in >> std::ws, ignore);
        } else if (key == "launch") {
            int v = 0;
            in >> v;
            pads[size_t(cur)].launch_mode = LaunchMode(std::clamp(v, 0, 2));
        } else if (key == "loop") {
            int v = 0;
            in >> v;
            pads[size_t(cur)].voice.loop_mode = LoopMode(std::clamp(v, 0, 4));
        } else if (key == "start") {
            float s = 0, e = 1;
            std::string end_key;
            in >> s >> end_key >> e;
            pads[size_t(cur)].voice.start = s;
            pads[size_t(cur)].voice.end = e;
        } else if (key == "pitch") {
            in >> pads[size_t(cur)].voice.transpose_semitones;
        } else if (key == "amp") {
            int mode = 0;
            float ms = 60.f;
            in >> mode >> ms;
            pads[size_t(cur)].voice.amp_mode = AmpEnvMode(std::clamp(mode, 0, 2));
            pads[size_t(cur)].voice.amp_loop_ms = ms;
        } else if (key == "filt") {
            int mode = 0;
            float base = 1, amt = 0, ms = 90;
            in >> mode >> base >> amt >> ms;
            pads[size_t(cur)].voice.filter_mode = FilterEnvMode(std::clamp(mode, 0, 3));
            pads[size_t(cur)].voice.filter_base = base;
            pads[size_t(cur)].voice.filter_amount = amt;
            pads[size_t(cur)].voice.filter_loop_ms = ms;
        } else if (key == "level") {
            in >> pads[size_t(cur)].level;
            pads[size_t(cur)].sync_edit_to_voice();
        } else if (key == "len") {
            unsigned len = 16, a = 0, b = 15;
            std::string brace;
            in >> len >> brace >> a >> b;
            pads[size_t(cur)].clip.ensure_length(len);
            pads[size_t(cur)].clip.loop_start = a;
            pads[size_t(cur)].clip.loop_end = b;
            pads[size_t(cur)].clip.clamp_brace();
        } else if (key == "steps") {
            auto& c = pads[size_t(cur)].clip;
            c.ensure_length(c.safe_length());
            for (unsigned s = 0; s < c.safe_length(); ++s) {
                int on = 0;
                in >> on;
                c.steps[s].on = on != 0;
            }
        }
    }
    set_status("project loaded");
    return true;
}

void Engine::new_project() {
    // Reset sound design / lanes; leave currently playing flags alone (Ash keep-playing).
    for (unsigned i = 0; i < k_num_pads; ++i) {
        pads[i].clip.ensure_length(32);
        pads[i].clip.loop_start = 0;
        pads[i].clip.loop_end = (i == 0) ? 15u : 7u;
        pads[i].clip.clamp_brace();
        for (auto& st : pads[i].clip.steps) st = {};
        if (i == 0) {
            for (unsigned s = 0; s < 16; s += 4) pads[i].clip.steps[s].on = true;
        } else {
            for (unsigned s = 2; s < 32; s += 4) pads[i].clip.steps[s].on = true;
        }
        pads[i].voice = VoiceParams {};
        pads[i].voice.amp_mode = AmpEnvMode::LoopAd;
        pads[i].voice.filter_mode = FilterEnvMode::LoopAd;
        pads[i].voice.filter_amount = 0.75f;
        pads[i].voice.amp_loop_ms = (i == 0) ? 35.f : 18.f;
        pads[i].level = 0.9f;
        pads[i].sync_edit_to_voice();
    }
    queue_demo_if_empty();
    set_status("new project — demos queued");
}

} // namespace sg
