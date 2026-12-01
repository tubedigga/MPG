// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/engine.h"
#include <cmath>
#include <filesystem>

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
        pads[i].clip.ensure_length(16);
        // Both pads start as audible micro-sound cells (Ash testable slice).
        pads[i].voice.amp_mode = AmpEnvMode::LoopAd;
        pads[i].voice.filter_mode = FilterEnvMode::LoopAd;
        pads[i].voice.filter_amount = 0.75f;
        if (i == 0) {
            for (unsigned s = 0; s < 16; s += 4) pads[i].clip.steps[s].on = true;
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
    page.store(uint8_t(PadPage::SampleEdit));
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
                const double step_f = double(abs) / frames_per_16th;
                if (!std::isfinite(step_f) || step_f < 0.0) continue;
                // fmod keeps us out of unsigned overflow / UB on long runs.
                const unsigned step = static_cast<unsigned>(std::fmod(step_f, double(len)));
                if (int(step) != p.clip.last_tick_step) {
                    p.clip.last_tick_step = int(step);
                    p.clip.step_index = step;
                    // Const access only — never ensure_length on the audio thread.
                    const auto& st = static_cast<const ClipLane&>(p.clip).step_at(step);
                    if (st.on) p.trigger(st.velocity, sr, false);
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
        p.trigger(velocity, sr, true);
        break;
    case LaunchMode::OneShot: {
        // Gate stays on with sustain 0 so attack→decay speaks once.
        VoiceParams snap = p.voice;
        snap.amp_mode = AmpEnvMode::Adsr;
        snap.amp_sustain = 0.f;
        snap.amp_decay_ms = std::max(snap.amp_decay_ms, 120.f);
        auto keep = p.sample_ptr();
        if (!keep || !keep->ok()) break;
        Voice* slot = &p.voices[0];
        for (auto& v : p.voices) {
            if (!v.active()) { slot = &v; break; }
        }
        slot->note_on(std::move(keep), snap, velocity, sr);
        break;
    }
    case LaunchMode::Toggle:
        p.clip_want_on = !p.clip.playing;
        clock.schedule(pad_index, p.clip_want_on, p.launch_quant, p.use_global_quant);
        if (p.clip_want_on && quant_beats(p.use_global_quant ? clock.global_quant() : p.launch_quant) <= 0.f)
            p.clip.playing = true;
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
    // Audition when turning a step on — never required for the toggle itself.
    if (on) p.trigger(velocity, clock.sample_rate(), false);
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

void Engine::enter_sequencer_page() {
    // Never stop transport or clip playback on mode change — edit notes live.
    page.store(uint8_t(PadPage::Sequencer));
    clamp_seq_cursor();
    set_status("SEQ — clip keeps playing");
}

void Engine::enter_edit_page() {
    page.store(uint8_t(PadPage::SampleEdit));
    set_status("EDIT/CHOP — LOOP=sample loop · knobs labeled");
}

void Engine::half_length() {
    focus().clip.half();
    clamp_seq_cursor();
}
void Engine::double_length() {
    focus().clip.double_length();
    clamp_seq_cursor();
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
    // HARD PATH (Ash wheel scroll): only touch an atomic int. No locks, no
    // ensure_length, no status, no sample access — anything heavier rebooted the SAMPLE.
    if (delta == 0) return;
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 16u : raw);
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < 0 || cur >= len) cur = 0;
    // Keep delta tiny (surface sends ±1..±63); avoid wild jumps from bad MIDI.
    if (delta > 8) delta = 8;
    if (delta < -8) delta = -8;
    int next = cur + delta;
    while (next < 0) next += len;
    while (next >= len) next -= len;
    seq_cursor.store(next, std::memory_order_relaxed);
}

void Engine::set_seq_cursor(int index) {
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 16u : raw);
    int next = index;
    if (len <= 0) { seq_cursor.store(0, std::memory_order_relaxed); return; }
    next %= len;
    if (next < 0) next += len;
    seq_cursor.store(next, std::memory_order_relaxed);
}

void Engine::toggle_step_at_cursor() {
    clamp_seq_cursor();
    focus().clip.toggle_step(unsigned(seq_cursor_clamped()));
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

} // namespace sg
