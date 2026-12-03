// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/engine.h"
#include "sample_glitch/sample_io.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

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
        // Blank boot = New Project: no notes, no samples, fresh one-shot defaults (Ash).
        pads[i].clip.ensure_length(32);
        pads[i].clip.loop_start = 0;
        pads[i].clip.loop_end = 15;
        pads[i].clip.clamp_brace();
        pads[i].voice.loop_mode = LoopMode::OneShot;
        pads[i].voice.amp_mode = AmpEnvMode::Adsr;
        pads[i].voice.amp_attack_ms = 2.f;
        pads[i].voice.amp_decay_ms = 80.f;
        pads[i].voice.amp_sustain = 0.75f;
        pads[i].voice.amp_release_ms = 60.f;
        pads[i].voice.filter_mode = FilterEnvMode::Off;
        pads[i].voice.filter_amount = 0.f;
        pads[i].voice.pitch_env_mode = PitchEnvMode::Off;
        pads[i].sample_note_on = false; // ONE SHOT play
        pads[i].launch_mode = LaunchMode::Toggle;
        pads[i].voice.start = 0.f;
        pads[i].voice.end = 1.f;
        pads[i].sync_edit_to_voice();
    }
    // Mix knobs feed these. Send 1 starts as Delay, send 2 as Reverb.
    sends[0].set_type(InsertFx::Delay);
    sends[0].set_b(0.55f);
    sends[0].set_c(0.55f);
    sends[0].prime();
    sends[1].set_type(InsertFx::Reverb);
    sends[1].set_b(0.70f);
    sends[1].set_c(0.35f);
    sends[1].prime();
    refresh_card();
    // No demo pad load on cold start — Sample Select / load-demo only.
}

void Engine::refresh_card() {
    std::lock_guard<std::mutex> guard(browser_lock);
    card = discover_card();
    if (browser_root.empty())
        browser_root = card.default_folder.empty() ? card.card_top : card.default_folder;
    if (browser_folder.empty()) browser_folder = browser_root;
    // Prefer staying under Sample Library/; if current folder vanished, snap back.
    if (!browser_root.empty() && !browser_folder.empty()
        && browser_folder.rfind(browser_root, 0) != 0)
        browser_folder = browser_root;
    const int old_cur = browser_cursor.load();
    // Never inject card-top root dump — Sample Select stays under library root.
    browser_entries = list_browser_folder(browser_folder, card, false);
    inject_browser_parent_row();
    if (old_cur < 0 || old_cur >= int(browser_entries.size()))
        browser_cursor.store(0);
    else
        browser_cursor.store(old_cur);
    browser_dirty.store(false);
    if (!card.card_top.empty())
        set_status("card " + card.card_top);
    else
        set_status("no card — Sample Select needs SD");
}

void Engine::open_browser() {
    // Remember prior screen so Soft B1 Back at library root can restore SAMPLE/SEQ.
    browser_return_primary.store(primary.load());
    browser_return_page.store(page.load());
    browser_return_sample_sub.store(sample_sub.load());
    // Sample Select: SD "Sample Library" (nested folders). Wheel previews files.
    {
        std::lock_guard<std::mutex> guard(browser_lock);
        card = discover_card();
        browser_root = card.default_folder.empty() ? card.card_top : card.default_folder;
        browser_folder = browser_root;
        browser_entries = list_browser_folder(browser_folder, card, false);
        inject_browser_parent_row();
        browser_cursor.store(0);
        browser_dirty.store(false);
    }
    page.store(uint8_t(PadPage::Browser));
    const int focus = focused.load();
    set_status("Sample Library → Pad " + std::to_string(focus + 1)
               + " · scroll=preview · click=assign · K3=vol · B1=Back");
    set_preview_volume(preview_volume.load());
    maybe_preview_cursor();
}

void Engine::browser_back() {
    // Soft B1 Back: climb one folder when nested; leave browser only at root.
    bool at_root = true;
    {
        std::lock_guard<std::mutex> guard(browser_lock);
        at_root = browser_root.empty() || browser_folder.empty()
                  || browser_folder == browser_root;
    }
    if (!at_root) {
        browser_up();
        return;
    }
    for (auto& p : pads) p.clear_browser_preview();
    const auto pri = PrimaryMode(browser_return_primary.load());
    if (pri == PrimaryMode::Seq) {
        enter_seq_mode();
        return;
    }
    // Restore SAMPLE soft page that was active before browse.
    set_sample_sub(SampleSub(browser_return_sample_sub.load()));
}

void Engine::inject_browser_parent_row() {
    // Caller holds browser_lock. ".." for back-out when below library root.
    if (browser_root.empty() || browser_folder.empty()) return;
    if (browser_folder == browser_root) return;
    BrowserEntry up;
    up.path = std::filesystem::path(browser_folder).parent_path().string();
    if (up.path.size() < browser_root.size() || up.path.rfind(browser_root, 0) != 0)
        up.path = browser_root;
    up.name = "..";
    up.is_folder = true;
    browser_entries.insert(browser_entries.begin(), std::move(up));
}

void Engine::browser_up() {
    std::lock_guard<std::mutex> guard(browser_lock);
    if (browser_folder.empty()) return;
    if (!browser_root.empty() && browser_folder == browser_root) {
        set_status("Sample Library/");
        return;
    }
    auto parent = std::filesystem::path(browser_folder).parent_path().string();
    if (!browser_root.empty()) {
        if (parent.size() < browser_root.size() || parent.rfind(browser_root, 0) != 0)
            parent = browser_root;
    }
    browser_folder = parent.empty() ? browser_root : parent;
    browser_entries = list_browser_folder(browser_folder, card, false);
    inject_browser_parent_row();
    browser_cursor.store(0);
    set_status(browser_folder == browser_root
                   ? "Sample Library/"
                   : ("Sample Library/" + std::filesystem::path(browser_folder).filename().string()));
}

void Engine::browser_move(int delta) {
    // Wheel scroll = list + preview focused WAV/AIFF (Ash).
    {
        std::lock_guard<std::mutex> guard(browser_lock);
        if (browser_entries.empty()) return;
        int n = int(browser_entries.size());
        int cur = browser_cursor.load();
        cur = (cur + delta) % n;
        if (cur < 0) cur += n;
        browser_cursor.store(cur);
    }
    maybe_preview_cursor();
}

void Engine::maybe_preview_cursor() {
    BrowserEntry chosen;
    {
        std::lock_guard<std::mutex> guard(browser_lock);
        const int cur = browser_cursor.load();
        if (cur < 0 || cur >= int(browser_entries.size())) return;
        chosen = browser_entries[size_t(cur)];
    }
    if (chosen.is_folder || chosen.path.empty() || chosen.name == "..") return;
    if (!is_audio_filename(chosen.name)) return;
    queue_preview_file(focused.load(), chosen.path);
}

void Engine::set_preview_volume(float v01) {
    const float v = std::clamp(v01, 0.05f, 1.f);
    preview_volume.store(v);
    for (auto& p : pads) p.set_preview_gain(v);
    set_status("preview volume " + std::to_string(int(v * 100.f)) + "%");
}

void Engine::nudge_preview_volume(float delta01) {
    set_preview_volume(preview_volume.load() + delta01);
}

void Engine::flash_assign_banner(std::string_view name, int pad0) {
    const int pad_n = std::clamp(pad0, 0, int(k_num_pads) - 1) + 1;
    const size_t n = std::min(name.size(), assign_banner_name.size() - 1);
    if (n) std::memcpy(assign_banner_name.data(), name.data(), n);
    assign_banner_name[n] = '\0';
    assign_banner_pad.store(pad_n);
    assign_banner_ns.store(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count()));
    char line[96];
    std::snprintf(line, sizeof(line), "%s  assign to pad %d",
                  assign_banner_name.data(), pad_n);
    set_status(line);
}

void Engine::flash_confirm(std::string_view text) {
    const size_t n = std::min(text.size(), confirm_text.size() - 1);
    if (n) std::memcpy(confirm_text.data(), text.data(), n);
    confirm_text[n] = '\0';
    confirm_ns.store(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count()));
    set_status(confirm_text.data());
}

void Engine::arm_copy() {
    // Shift+Erase latches copy from focused pad. Release Shift, then pad pastes
    // (no launch / no Shift+pad). SAMPLE=sample only; SEQ=sequence only (Ash).
    const int src = std::clamp(focused.load(), 0, int(k_num_pads) - 1);
    copy_source_pad.store(src);
    if (in_sample_mode()) {
        copy_kind.store(uint8_t(CopyKind::Sample));
        flash_confirm("copy sample");
        set_status("copy sample — release Shift · pad to paste");
        return;
    }
    if (in_seq_mode()) {
        copy_kind.store(uint8_t(CopyKind::Sequence));
        flash_confirm("copy sequence");
        set_status("copy sequence — release Shift · pad to paste");
        return;
    }
    copy_kind.store(uint8_t(CopyKind::None));
    copy_source_pad.store(-1);
    set_status("copy — enter SAMPLE or SEQ");
}

void Engine::cancel_copy() {
    copy_kind.store(uint8_t(CopyKind::None));
    copy_source_pad.store(-1);
}

bool Engine::paste_copy_to(int dest_pad) {
    const auto kind = CopyKind(copy_kind.load());
    if (kind == CopyKind::None) return false;
    const int src = copy_source_pad.load();
    if (src < 0 || src >= int(k_num_pads) || dest_pad < 0 || dest_pad >= int(k_num_pads)) {
        cancel_copy();
        return false;
    }
    if (dest_pad == src) {
        set_status("copy — pick a different pad");
        return true; // stay armed
    }
    break_undo_coalesce();
    push_undo(kind == CopyKind::Sample ? "sample copy" : "sequence copy");
    auto& from = pads[size_t(src)];
    auto& to = pads[size_t(dest_pad)];
    if (kind == CopyKind::Sample) {
        // Sample only — leave destination sequence untouched.
        auto sample = from.sample_ptr();
        to.store_sample(sample);
        std::atomic_store_explicit(&live_samples[size_t(dest_pad)], sample, std::memory_order_release);
        to.library_path = from.library_path;
        to.ram_edited = from.ram_edited;
        to.voice = from.voice;
        to.chops = from.chops;
        to.chop_pad = from.chop_pad;
        to.chop_count = from.chop_count;
        to.chop_selected = from.chop_selected;
        to.chop_lazy_armed = false;
        to.sample_note_on = from.sample_note_on;
        to.level = from.level;
        to.sync_edit_to_voice();
        cancel_copy();
        focused.store(dest_pad);
        flash_confirm("sample copied");
        return true;
    }
    // Sequence only — leave destination sample/voice untouched.
    to.clip.length = from.clip.length;
    to.clip.loop_start = from.clip.loop_start;
    to.clip.loop_end = from.clip.loop_end;
    to.clip.steps = from.clip.steps;
    to.clip.clamp_brace();
    // Keep transport state on dest.
    cancel_copy();
    focused.store(dest_pad);
    flash_confirm("sequence copied");
    return true;
}

void Engine::browser_activate() {
    // Wheel click: ".." / folder → enter; WAV/AIFF → assign to focused pad (stay in browser).
    BrowserEntry chosen;
    bool entered_folder = false;
    {
        std::lock_guard<std::mutex> guard(browser_lock);
        int cur = browser_cursor.load();
        if (browser_entries.empty()) {
            set_status("Sample Library empty — add WAV/AIFF");
            return;
        }
        if (cur < 0 || cur >= int(browser_entries.size())) {
            browser_cursor.store(0);
            cur = 0;
        }
        chosen = browser_entries[size_t(cur)];
        std::error_code ec;
        const bool dir_on_disk = !chosen.path.empty()
            && std::filesystem::is_directory(chosen.path, ec);
        if (chosen.is_folder || dir_on_disk) {
            // Parent ".." or nested subfolder.
            std::string next = chosen.path;
            if (chosen.name == "..") {
                next = std::filesystem::path(browser_folder).parent_path().string();
                if (!browser_root.empty()
                    && (next.size() < browser_root.size() || next.rfind(browser_root, 0) != 0))
                    next = browser_root;
            }
            browser_folder = next.empty() ? browser_root : next;
            browser_entries = list_browser_folder(browser_folder, card, false);
            inject_browser_parent_row();
            browser_cursor.store(0);
            entered_folder = true;
            set_status(chosen.name == ".."
                           ? "Sample Library/"
                           : (std::string("entered ") + chosen.name));
        }
    }
    if (entered_folder) {
        maybe_preview_cursor();
        return;
    }
    if (chosen.path.empty() || chosen.is_folder) {
        set_status("cannot open selection");
        return;
    }
    // Commit assign; stay in browser — Soft B1 Back climbs folders / exits at root.
    const int pad = focused.load();
    flash_assign_banner(chosen.name, pad);
    queue_load_file(pad, chosen.path);
    page.store(uint8_t(PadPage::Browser));
}

void Engine::queue_load_file(int pad_index, const std::string& path) {
    std::lock_guard<std::mutex> guard(load_lock);
    pending_load.kind = LoadRequestKind::File;
    pending_load.pad = std::clamp(pad_index, 0, int(k_num_pads) - 1);
    pending_load.path = path;
}

void Engine::queue_preview_file(int pad_index, const std::string& path) {
    std::lock_guard<std::mutex> guard(load_lock);
    // Coalesce: a newer scroll preview replaces a pending one (or pending File stays).
    if (pending_load.kind == LoadRequestKind::File) return;
    pending_load.kind = LoadRequestKind::Preview;
    pending_load.pad = std::clamp(pad_index, 0, int(k_num_pads) - 1);
    pending_load.path = path;
}

void Engine::queue_demo_if_empty() {
    std::lock_guard<std::mutex> guard(load_lock);
    // Explicit load-demo / host tool only — never called from boot or New Project.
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
        // Clear raw preview once the pad owns the file.
        pads[size_t(pad)].clear_browser_preview();
        flash_assign_banner(sample->name, pad);
    };

    if (req.kind == LoadRequestKind::Demo) {
        // Prefer stock Samples/ WAV/AIFF onto pads. Synth demos only if no usable
        // card audio (host tests / empty SD / unreadable files). Cold boot and
        // New Project never call this — load-demo / self-test only (Ash).
        std::vector<std::string> files;
        {
            std::lock_guard<std::mutex> guard(browser_lock);
            if (card.default_folder.empty()) card = discover_card();
            auto entries = list_browser_folder(card.default_folder, card, false);
            for (const auto& e : entries)
                if (!e.is_folder) files.push_back(e.path);
        }
        bool loaded = false;
        if (!files.empty()) {
            auto a = std::make_shared<LoadedSample>(load_audio_file(files[0]));
            if (a->ok()) {
                assign(0, a);
                loaded = true;
            }
            if (files.size() > 1) {
                auto b = std::make_shared<LoadedSample>(load_audio_file(files[1]));
                if (b->ok()) {
                    assign(1, b);
                    loaded = true;
                } else if (a->ok()) {
                    assign(1, a);
                }
            } else if (a->ok()) {
                assign(1, a);
            }
            if (loaded) {
                set_status("loaded from Sample Library/");
                return true;
            }
        }
        assign(0, std::make_shared<LoadedSample>(synth_demo("kick")));
        assign(1, std::make_shared<LoadedSample>(synth_demo("glitch")));
        set_status("no Sample Library audio — use Sample Select on SD");
        return true;
    }

    auto loaded = std::make_shared<LoadedSample>(load_audio_file(req.path));
    if (!loaded->ok()) {
        set_status("fail " + loaded->error);
        return true;
    }
    if (req.kind == LoadRequestKind::Preview) {
        if (req.pad >= 0 && req.pad < int(k_num_pads)) {
            // One audition at a time. Stop only other pads' preview voices —
            // clip and pad slots keep running.
            for (int i = 0; i < int(k_num_pads); ++i) {
                if (i == req.pad) continue;
                pads[size_t(i)].clear_browser_preview();
            }
            pads[size_t(req.pad)].set_preview_gain(preview_volume.load());
            pads[size_t(req.pad)].trigger_preview(
                loaded, preview_volume.load(), clock.sample_rate());
        }
        set_status("preview " + loaded->name + " · K3=preview volume · click=assign");
        return true;
    }
    assign(req.pad, loaded);
    return true;
}

void Engine::audio_opened(unsigned rate) {
    clock.set_sample_rate(rate);
}

void Engine::start_clock() {
    // Resume pads that were launched before Stop — unlaunched stay off (Ash).
    clock.set_running(true);
    for (auto& p : pads) {
        if (!p.clip_want_on) continue;
        p.clip.playing = true;
        p.clip.last_tick_step = -1;
    }
    set_status("clock run");
}

void Engine::stop_clock() {
    // Silence voices but keep clip_want_on so Play can resume launched pads.
    clock.set_running(false);
    for (auto& p : pads) {
        p.clip.playing = false;
        p.clip.last_tick_step = -1;
        p.release_clip_voices();
        p.release_audit_voices();
    }
    metro_click_i_ = -1;
    set_status("clock stop");
}

void Engine::apply_due_launches() {
    PendingLaunch due[16];
    unsigned n = clock.pop_due(due, 16);
    for (unsigned i = 0; i < n; ++i) {
        if (due[i].pad < 0 || due[i].pad >= int(k_num_pads)) continue;
        auto& p = pads[size_t(due[i].pad)];
        p.clip.playing = due[i].want_on;
        if (!due[i].want_on) {
            p.clip.last_tick_step = -1;
            p.release_clip_voices();
        }
    }
}

void Engine::request_pad_audio_mute(int pad_index, bool muted) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    auto& p = pads[size_t(pad_index)];
    const int64_t when = clock.next_quant_sample(p.mute_quant);
    if (when <= clock.sample_pos() || p.mute_quant == LaunchQuant::Immediate) {
        p.audio_muted.store(muted, std::memory_order_relaxed);
        p.mute_pending.store(false, std::memory_order_relaxed);
        set_status(p.name + (muted ? " MUTE" : " unmute"));
        return;
    }
    p.mute_want.store(muted, std::memory_order_relaxed);
    p.mute_when.store(when, std::memory_order_relaxed);
    p.mute_pending.store(true, std::memory_order_relaxed);
    set_status(p.name + (muted ? " mute @" : " unmute @")
               + quant_name(p.mute_quant));
}

void Engine::toggle_pad_audio_mute(int pad_index) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    auto& p = pads[size_t(pad_index)];
    bool cur = p.audio_muted.load(std::memory_order_relaxed);
    if (p.mute_pending.load(std::memory_order_relaxed))
        cur = p.mute_want.load(std::memory_order_relaxed);
    request_pad_audio_mute(pad_index, !cur);
}

void Engine::mute_all_pads() {
    for (int i = 0; i < int(k_num_pads); ++i)
        request_pad_audio_mute(i, true);
    set_status("MUTE ALL");
}

void Engine::apply_due_mutes() {
    const int64_t now = clock.sample_pos();
    for (auto& p : pads) {
        if (!p.mute_pending.load(std::memory_order_relaxed)) continue;
        if (p.mute_when.load(std::memory_order_relaxed) > now) continue;
        p.audio_muted.store(p.mute_want.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
        p.mute_pending.store(false, std::memory_order_relaxed);
    }
}

void Engine::render(float* interleaved_stereo, unsigned frames) {
    apply_due_launches();
    apply_due_mutes();
    const unsigned sr = clock.sample_rate();
    const double spb = clock.samples_per_beat();
    const double frames_per_16th = spb * 0.25;

    // Continuous automation: push smoothed playhead locks once per buffer so
    // recorded knob moves glide between steps instead of stair-stepping (Ash).
    if (clock.running() && frames_per_16th > 1.0) {
        const int64_t abs0 = clock.sample_pos();
        for (auto& p : pads) {
            if (!p.clip.playing) continue;
            const ClipLane& lane = static_cast<const ClipLane&>(p.clip);
            const unsigned ls = lane.safe_loop_start();
            const unsigned le = lane.safe_loop_end();
            const unsigned brace = le >= ls ? (le - ls + 1u) : 1u;
            const float pos = brace_step_position(abs0, spb, brace);
            VoiceParams live = apply_smooth_step_locks(p.voice, lane, ls, brace, pos);
            // Re-apply AutoChop slice end every buffer — otherwise live_params
            // reopens end to pad.voice.end (usually 1) and chop N plays the rest
            // of the sample (Ash: chop 12 of 16).
            {
                const unsigned i0 = brace == 0 ? 0u
                    : std::min(unsigned(std::max(0.f, pos)), brace - 1u);
                p.apply_chop_lock(live, &lane.step_at(ls + i0));
            }
            // Clip pool only — never push seq locks onto Chop/lazy audit voices
            // (would kill real-time marker placement and slice audition).
            for (unsigned vi = 0; vi < k_clip_voices; ++vi) {
                if (p.voices[vi].active()) p.voices[vi].live_params(live);
            }
            apply_smooth_insert_locks(p, lane, ls, brace, pos);
        }
    }

    for (unsigned i = 0; i < frames; ++i) {
        // Per-pad clip sequencers: independent lengths, tempo-locked.
        // Audio mute never stops stepping (Ash).
        if (clock.running() && frames_per_16th > 1.0) {
            const int64_t abs = clock.sample_pos() + i;
            for (auto& p : pads) {
                if (!p.clip.playing) continue;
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
                    const int prev = p.clip.last_tick_step;
                    p.clip.last_tick_step = int(step);
                    p.clip.step_index = step;
                    // While RECORD is latched, carry forward the last written
                    // automation so a held knob stays continuous across steps.
                    if (auto_record.load() && prev >= 0
                        && unsigned(prev) < p.clip.safe_length()
                        && step < p.clip.safe_length()) {
                        sticky_propagate_autos(p.clip.steps[step], p.clip.steps[unsigned(prev)]);
                    }
                    // Const access only — never ensure_length on the audio thread.
                    const auto& st = lane.step_at(step);
                    if (st.on) {
                        // Build a momentary step with smoothed continuous params
                        // so note-ons hear the glide, not a step snap.
                        SeqStep hit = st;
                        const float pos = float(std::fmod(step_f, double(brace)));
                        VoiceParams smoothed = apply_smooth_step_locks(
                            p.voice, lane, ls, brace, pos);
                        // Re-pack continuous autos from smoothed voice into hit
                        // so trigger_clip's apply_step_locks matches the glide.
                        if (st.has_auto(AutoStart)) hit.start = smoothed.start;
                        if (st.has_auto(AutoEnd)) hit.end = smoothed.end;
                        if (st.has_auto(AutoLoop)) hit.loop_point = smoothed.loop_point;
                        if (st.has_auto(AutoPitch)) hit.pitch = smoothed.transpose_semitones;
                        if (st.has_auto(AutoFine)) hit.fine_cents = smoothed.fine_cents;
                        if (st.has_auto(AutoAmpAtk)) hit.amp_attack_ms = smoothed.amp_attack_ms;
                        if (st.has_auto(AutoAmpDec)) hit.amp_decay_ms = smoothed.amp_decay_ms;
                        if (st.has_auto(AutoAmpSus)) hit.amp_sustain = smoothed.amp_sustain;
                        if (st.has_auto(AutoAmpRel)) hit.amp_release_ms = smoothed.amp_release_ms;
                        if (st.has_auto(AutoFiltCut)) hit.filter_base = smoothed.filter_base;
                        if (st.has_auto(AutoFiltReso)) hit.filter_reso = smoothed.filter_reso;
                        if (st.has_auto(AutoFiltAmt)) hit.filter_amount = smoothed.filter_amount;
                        if (st.has_auto(AutoFiltAtk)) hit.filter_attack_ms = smoothed.filter_attack_ms;
                        if (st.has_auto(AutoFiltDec)) hit.filter_decay_ms = smoothed.filter_decay_ms;
                        if (st.has_auto(AutoFiltSus)) hit.filter_sustain = smoothed.filter_sustain;
                        p.trigger_clip(hit.velocity, sr, &hit);
                        apply_smooth_insert_locks(p, lane, ls, brace, pos);
                    } else if (p.sample_note_on) {
                        // NOTE ON: plotted note length is one step — gate off when
                        // the playhead leaves the hit for an empty step. ONE SHOT
                        // leaves the voice alone (sample loop / amp run their course).
                        p.gate_off_clip_voices();
                    }
                    // Automation-only steps: buffer-rate smooth push above covers them.
                }
            }
        }

        float mix = 0.f;
        float send_a = 0.f;
        float send_b = 0.f;
        for (size_t pi = 0; pi < pads.size(); ++pi) {
            float tap_a = 0.f;
            float tap_b = 0.f;
            const float s = pads[pi].render_voices(sr, &tap_a, &tap_b);
            mix += s;
            send_a += tap_a;
            send_b += tap_b;
            // Peak hold with fast decay for Mix VU meters.
            const float abs_s = std::fabs(s);
            float pk = pad_peak[pi].load(std::memory_order_relaxed);
            pk = abs_s > pk ? abs_s : pk * 0.995f;
            pad_peak[pi].store(pk, std::memory_order_relaxed);
        }
        // One shared return per Mix send. Pads only contribute an amount.
        mix += sends[0].process(send_a, sr);
        mix += sends[1].process(send_b, sr);

        // Metronome: audible quarter-note click while latched + clock running (Ash).
        if (metronome.load(std::memory_order_relaxed) && clock.running() && spb > 1.0) {
            const int64_t abs = clock.sample_pos() + int64_t(i);
            const int64_t beat = int64_t(std::floor(double(abs) / spb));
            if (beat != metro_last_beat_ && beat >= 0) {
                metro_last_beat_ = beat;
                metro_click_i_ = 0;
                const bool downbeat = (beat % 4) == 0;
                metro_click_freq_ = downbeat ? 2000.f : 1400.f;
                metro_click_amp_ = downbeat ? 0.42f : 0.28f;
            }
        }
        if (metro_click_i_ >= 0 && sr > 0) {
            constexpr int k_metro_len = 2205; // ~50 ms @ 44.1k
            if (metro_click_i_ < k_metro_len) {
                const float t = float(metro_click_i_) / float(sr);
                const float click = std::exp(-t * 90.f)
                    * std::sin(6.2831853f * metro_click_freq_ * t) * metro_click_amp_;
                mix += click;
                ++metro_click_i_;
            } else {
                metro_click_i_ = -1;
            }
        }

        float g = main_volume_gain_local(main_volume.load());
        mix = std::clamp(mix * g, -0.95f, 0.95f);
        interleaved_stereo[2 * i] = mix;
        interleaved_stereo[2 * i + 1] = mix;
    }
    clock.advance(frames);
}

void Engine::pad_press(int pad_index, float velocity) {
    // SEQ: launch/stop that pad's looping clip only (even with no notes) — never sample trigger.
    // Toggle clip_want_on (not playing) so Stop→Play resume and stopped un-launch stay correct.
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    focused.store(pad_index);
    auto& p = pads[size_t(pad_index)];
    p.held = true;
    p.clip_want_on = !p.clip_want_on;
    clock.schedule(pad_index, p.clip_want_on, p.launch_quant, p.use_global_quant);
    if (p.clip_want_on && quant_beats(p.use_global_quant ? clock.global_quant() : p.launch_quant) <= 0.f) {
        p.clip.playing = true;
        p.clip.last_tick_step = -1;
    }
    if (!p.clip_want_on && quant_beats(p.use_global_quant ? clock.global_quant() : p.launch_quant) <= 0.f) {
        p.clip.playing = false;
        p.clip.last_tick_step = -1;
        p.release_clip_voices(); // leave SAMPLE audition voices alone
    }
    set_status(p.name + (p.clip_want_on ? " clip ON" : " clip OFF"));
    (void)velocity;
}

void Engine::pad_press_sample(int pad_index, float velocity) {
    // SAMPLE: mono-choke audition. Launch mode (ONE SHOT / NOTE ON) only controls
    // gate-on-release — never mutates sample loop mode or amp envelope settings.
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    focused.store(pad_index);
    auto& p = pads[size_t(pad_index)];
    p.held = true;
    const unsigned sr = clock.sample_rate();
    if (!p.has_sample()) {
        set_status(p.name + " empty");
        return;
    }
    // Fire with pad voice as-is. ONE SHOT: pad_release will not note_off.
    // NOTE ON: pad_release gates off. Sample LoopMode + amp_mode stay independent.
    p.trigger_audition(velocity, sr, true);
    set_status(p.name + (p.sample_note_on ? " NOTE ON" : " ONE SHOT"));
}

void Engine::pad_release(int pad_index) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    auto& p = pads[size_t(pad_index)];
    p.held = false;
    // NOTE ON release: stop audit gates only — clip keeps running.
    if (p.sample_note_on) p.release_audit_voices();
}

void Engine::toggle_sample_note_on() {
    // Shift+Chop — SAMPLE pages never draw status_text(), so use the same mid
    // confirm toast as Metro / Shift+pad length (Ash: ~1s on/off flash).
    auto& p = focus();
    p.sample_note_on = !p.sample_note_on;
    flash_confirm(p.sample_note_on ? "NOTE ON" : "ONE SHOT");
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

void Engine::live_record_pad_note(int pad_index, float velocity) {
    // Ash: Record+pad writes into that pad's lane while playback continues.
    // Never launch/stop clips; never choke sounding clip voices.
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    break_undo_coalesce();
    push_undo();
    focused.store(pad_index);
    auto& p = pads[size_t(pad_index)];
    p.clip.ensure_length(p.clip.safe_length());
    p.clip.clamp_brace();
    unsigned step = p.clip.step_index;
    if (!p.clip.playing || step >= p.clip.safe_length()) {
        // Idle lane: write at brace start (still no launch).
        step = p.clip.safe_loop_start();
    }
    auto& st = p.clip.steps[step];
    st.on = true;
    st.velocity = std::clamp(velocity, 0.05f, 1.f);
    const bool was_playing = p.clip.playing;
    set_status(p.name + " REC note @" + std::to_string(step + 1)
               + (was_playing ? " (playing)" : ""));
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

void Engine::toggle_tempo_overlay() {
    const bool on = !tempo_overlay.load();
    tempo_overlay.store(on);
    if (on) {
        char line[48];
        std::snprintf(line, sizeof(line), "TEMPO %.1f · wheel / Shift+wheel fine",
                      double(clock.tempo()));
        set_status(line);
    } else {
        set_status("tempo overlay off");
    }
}

void Engine::toggle_metronome() {
    // Shift+Tap Tempo — stock metro latch; confirm box; Tap alone stays overlay (Ash).
    const bool on = !metronome.load();
    metronome.store(on);
    if (!on) {
        metro_click_i_ = -1;
        metro_last_beat_ = -1;
    }
    flash_confirm(on ? "Metro on" : "Metro off");
}

void Engine::nudge_tempo_from_wheel(int delta, bool fine) {
    if (delta == 0) return;
    const float step = fine ? 0.1f : 1.f;
    clock.nudge_tempo(float(delta) * step);
    char line[40];
    std::snprintf(line, sizeof(line), "TEMPO %.1f BPM", double(clock.tempo()));
    set_status(line);
}

void Engine::select_pad(int pad_index) {
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    focused.store(pad_index);
    set_status(pads[size_t(pad_index)].name + " selected");
}

void Engine::enter_sample_mode() {
    primary.store(uint8_t(PrimaryMode::Sample));
    // SAMPLE knobs are pad-level only — clear any SEQ step-lock arm so pitch/trim
    // never stay step-locked after leaving LOCK.
    lock_step.store(-1, std::memory_order_relaxed);
    // Leave Chop overlay when returning via SAMPLE button (stock: CHOP toggles).
    if (SampleSub(sample_sub.load()) == SampleSub::Chop)
        sample_sub.store(uint8_t(soft_column_current(soft_active_col.load() % 3u)));
    sync_page_from_soft_columns();
    set_status("SAMPLE — soft B1/B2/B3 cycle pages · Shift+soft = secondaries");
}

void Engine::enter_seq_mode() {
    primary.store(uint8_t(PrimaryMode::Seq));
    page.store(uint8_t(PadPage::Sequencer));
    // Drop Chop overlay when entering SEQ so Chop LED / in_chop_mode cannot
    // linger and steal pad/wheel UX. In-pad chops stay for AutoChop P-locks.
    if (SampleSub(sample_sub.load()) == SampleSub::Chop) {
        focus().chop_lazy_armed = false;
        focus().chop_selected = -1;
        sample_sub.store(uint8_t(soft_column_current(soft_active_col.load() % 3u)));
    }
    clamp_seq_cursor();
    follow_seq_view();
    set_status("SEQ — wheel scroll+press enter notes · each pad own lane");
}

void Engine::set_sample_sub(SampleSub sub) {
    primary.store(uint8_t(PrimaryMode::Sample));
    // Soft-page changes must not carry SEQ lock arm into SAMPLE sound design.
    lock_step.store(-1, std::memory_order_relaxed);
    // Leaving Chop overlay via softs: keep chops, drop temporary pad selection.
    if (SampleSub(sample_sub.load()) == SampleSub::Chop && sub != SampleSub::Chop) {
        focus().chop_lazy_armed = false;
        focus().chop_selected = -1;
    }
    // Play + Pitch Env pages dropped — legacy softs redirect to Tune (Ash).
    if (sub == SampleSub::Launch || sub == SampleSub::PitchEnv) sub = SampleSub::Pitch;
    sample_sub.store(uint8_t(sub));
    page.store(uint8_t(page_for_sample_sub(sub)));
    // Keep soft-column indices coherent when jumped via CHOP / dedicated buttons.
    switch (sub) {
    case SampleSub::Trim: soft_col0.store(0); soft_active_col.store(0); break;
    case SampleSub::Mix: soft_col0.store(1); soft_active_col.store(0); break;
    case SampleSub::Sends: soft_col0.store(2); soft_active_col.store(0); break;
    case SampleSub::Env: soft_col0.store(3); soft_active_col.store(0); break;
    case SampleSub::Pitch: soft_col1.store(0); soft_active_col.store(1); break;
    case SampleSub::PitchEnv: soft_col1.store(0); soft_active_col.store(1); break;
    case SampleSub::Launch: soft_col1.store(0); soft_active_col.store(1); break;
    case SampleSub::Filter: soft_col2.store(0); soft_active_col.store(2); break;
    case SampleSub::FiltEnv: soft_col2.store(1); soft_active_col.store(2); break;
    case SampleSub::Chop: soft_active_col.store(0); break;
    }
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
    // Legacy no-op: stock does not flip a forever TRIM/ENV/PITCH footer.
    // SAMPLE re-press just refreshes SAMPLE mode on the current soft row.
    enter_sample_mode();
}

SampleSub Engine::soft_column_current(unsigned soft_index) const {
    soft_index = std::min(soft_index, 2u);
    const unsigned step = soft_index == 0 ? soft_col0.load()
        : soft_index == 1 ? soft_col1.load() : soft_col2.load();
    return sample_soft_column_page(soft_index, step);
}

void Engine::sync_page_from_soft_columns() {
    const unsigned col = soft_active_col.load() % 3u;
    // If Chop is active (CHOP button), keep it until soft press leaves.
    if (SampleSub(sample_sub.load()) == SampleSub::Chop) {
        page.store(uint8_t(PadPage::Chop));
        return;
    }
    set_sample_sub(soft_column_current(col));
}

void Engine::apply_sample_soft(unsigned soft_index) {
    soft_index = std::min(soft_index, 2u);
    const bool same_col = soft_active_col.load() == soft_index
        && SampleSub(sample_sub.load()) != SampleSub::Chop;
    // First press on a column selects its current page; re-press cycles (stock-like).
    if (same_col) {
        if (soft_index == 0)
            soft_col0.store(uint8_t((soft_col0.load() + 1u) % sample_soft_column_len(0)));
        else if (soft_index == 1)
            soft_col1.store(uint8_t((soft_col1.load() + 1u) % sample_soft_column_len(1)));
        else
            soft_col2.store(uint8_t((soft_col2.load() + 1u) % sample_soft_column_len(2)));
    }
    soft_active_col.store(uint8_t(soft_index));
    set_sample_sub(soft_column_current(soft_index));
}

void Engine::apply_sample_shift_soft(unsigned soft_index) {
    soft_index = std::min(soft_index, 2u);
    // Real secondaries only (Ash): B1 Loop Lock · B2 normalize region · B3 none.
    if (soft_index == 0) {
        const bool on = !loop_lock.load();
        loop_lock.store(on);
        if (on) {
            focus().voice.loop_point = focus().voice.start;
            focus().sync_edit_to_voice();
        }
        // Same brief confirm toast as NOTE ON / Metro (status_text invisible on SAMPLE).
        flash_confirm(on ? "Loop Lock ON" : "Loop Lock OFF");
        return;
    }
    if (soft_index == 1) {
        // Shift+Tune soft = normalize peak between start/end (Ash).
        normalize_trim_region();
        return;
    }
    // B3: no Shift secondary — Filter soft label/behavior unchanged.
}

void Engine::normalize_trim_region() {
    auto& p = focus();
    auto src = p.sample_ptr();
    if (!src || !src->ok() || src->mono.empty()) {
        set_status("normalize: empty pad");
        return;
    }
    const size_t n = src->mono.size();
    float a = std::clamp(p.voice.start, 0.f, 1.f);
    float b = std::clamp(p.voice.end, 0.f, 1.f);
    if (b < a) std::swap(a, b);
    size_t i0 = size_t(a * float(n - 1));
    size_t i1 = size_t(b * float(n - 1)) + 1;
    if (i1 <= i0) i1 = std::min(n, i0 + 1);
    if (i1 > n) i1 = n;
    float peak = 0.f;
    for (size_t i = i0; i < i1; ++i)
        peak = std::max(peak, std::fabs(src->mono[i]));
    if (peak < 1e-6f) {
        set_status("normalize: silence");
        return;
    }
    auto edited = std::make_shared<LoadedSample>(*src);
    const float g = 1.f / peak;
    for (size_t i = i0; i < i1; ++i)
        edited->mono[i] = std::clamp(edited->mono[i] * g, -1.f, 1.f);
    if (p.library_path.empty()) p.library_path = src->path;
    p.store_sample(edited);
    p.ram_edited = true;
    p.sync_edit_to_voice();
    flash_confirm("Normalized");
}

void Engine::trim_sample_to_region() {
    // Shift+Pad13: crop pad sample to start–end in RAM. Sample Library file untouched.
    auto& p = focus();
    auto src = p.sample_ptr();
    if (!src || !src->ok() || src->mono.empty()) {
        set_status("trim: empty pad");
        return;
    }
    const size_t n = src->mono.size();
    float a = std::clamp(p.voice.start, 0.f, 1.f);
    float b = std::clamp(p.voice.end, 0.f, 1.f);
    if (b < a) std::swap(a, b);
    size_t i0 = size_t(a * float(n - 1));
    size_t i1 = size_t(b * float(n - 1)) + 1;
    if (i1 <= i0) i1 = std::min(n, i0 + 1);
    if (i1 > n) i1 = n;
    auto edited = std::make_shared<LoadedSample>();
    edited->name = src->name.empty() ? ("pad" + std::to_string(p.index + 1) + "-trim")
                                     : (src->name + "-trim");
    edited->sample_rate = src->sample_rate ? src->sample_rate : 44100;
    edited->path = src->path; // display only until project save writes a copy
    edited->mono.assign(src->mono.begin() + ptrdiff_t(i0), src->mono.begin() + ptrdiff_t(i1));
    if (edited->mono.empty()) {
        set_status("trim: empty region");
        return;
    }
    if (p.library_path.empty()) p.library_path = src->path;
    p.store_sample(edited);
    p.voice.start = 0.f;
    p.voice.end = 1.f;
    p.voice.loop_point = 0.f;
    p.ram_edited = true;
    p.sync_edit_to_voice();
    flash_confirm("sample trimmed");
}

void Engine::apply_seq_soft(unsigned soft_index) {
    // Ash: brace/zoom already on knobs — softs write lock shapes over the brace.
    switch (soft_index) {
    case 0: cycle_lock_shape(); break;
    case 1: double_lock_shape_res(); break;
    case 2: half_lock_shape_res(); break;
    default: break;
    }
}

void Engine::apply_seq_shift_soft(unsigned soft_index) {
    // Shift→Trim secondary dropped — softs stay lock-shape tools.
    apply_seq_soft(soft_index);
}

void Engine::cycle_lock_shape() {
    const unsigned n = unsigned(LockShape::Count);
    const unsigned next = (unsigned(lock_shape.load()) + 1u) % n;
    lock_shape.store(uint8_t(next));
    apply_lock_shape_to_brace();
}

void Engine::double_lock_shape_res() {
    const unsigned r = std::min(16u, unsigned(std::max(uint8_t(1), lock_shape_res.load())) * 2u);
    lock_shape_res.store(uint8_t(r));
    apply_lock_shape_to_brace();
}

void Engine::half_lock_shape_res() {
    const unsigned r = std::max(1u, unsigned(lock_shape_res.load()) / 2u);
    lock_shape_res.store(uint8_t(r));
    apply_lock_shape_to_brace();
}

void Engine::apply_lock_shape_to_brace() {
    break_undo_coalesce();
    push_undo();
    auto& p = focus();
    p.clip.clamp_brace();
    const unsigned ls = p.clip.safe_loop_start();
    const unsigned le = p.clip.safe_loop_end();
    const unsigned blen = le >= ls ? (le - ls + 1u) : 1u;
    const AutoParam ap = current_lock_param();
    const LockShape shape = current_lock_shape();
    unsigned periods = std::max(uint8_t(1), lock_shape_res.load());
    if (shape == LockShape::ZigZag2) periods = std::max(2u, periods * 2u);

    // Simple LCG for Random — reseed every apply so each select / regenerate
    // yields a new pattern (was fixed from periods+param only → same forever).
    uint32_t rng = 0xA5u ^ (periods * 0x9E37u) ^ unsigned(ap) * 17u;
    if (shape == LockShape::Random) {
        const uint32_t salt = lock_rand_seed.fetch_add(0x9E3779B9u, std::memory_order_relaxed);
        rng ^= salt ? salt : 1u;
    }
    auto rnd01 = [&]() {
        rng = rng * 1664525u + 1013904223u;
        return float((rng >> 8) & 0xffffu) / 65535.f;
    };

    for (unsigned i = 0; i < blen; ++i) {
        auto& st = p.clip.steps[ls + i];
        // Single-period ramps include both endpoints; multi-period uses i/blen phase.
        float phase = 0.f;
        if (periods <= 1u) {
            phase = blen <= 1u ? 0.f : float(i) / float(blen - 1u);
        } else {
            phase = std::fmod((float(i) / float(blen)) * float(periods), 1.f);
            if (phase < 0.f) phase += 1.f;
        }
        float unit = 0.f;
        switch (shape) {
        case LockShape::RampUp:
            unit = phase;
            break;
        case LockShape::RampDown:
            unit = 1.f - phase;
            break;
        case LockShape::ZigZag2:
            unit = (phase < 0.5f) ? (phase * 2.f) : ((1.f - phase) * 2.f);
            break;
        case LockShape::Random:
            unit = rnd01();
            break;
        default:
            unit = phase;
            break;
        }
        const float v = auto_param_from_unit(ap, unit);
        st.set_auto(ap, v);
        if (ap == AutoFxA || ap == AutoFxB || ap == AutoFxC)
            st.fx_lock_slot = p.fx_slot % k_insert_slots;
    }
    apply_playhead_automation(p);
    char line[72];
    std::snprintf(line, sizeof(line), "SHAPE %s ×%u → %s over brace",
                  lock_shape_name(shape), unsigned(lock_shape_res.load()),
                  auto_param_lock_label(ap));
    set_status(line);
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
    // Stock CHOP toggles: on = chop overlay + waveform; again leaves overlay
    // (chops stay on the focused pad for SEQ P-locks / re-entry).
    if (SampleSub(sample_sub.load()) == SampleSub::Chop) {
        auto& p = focus();
        p.chop_lazy_armed = false;
        p.chop_selected = -1;
        set_sample_sub(soft_column_current(soft_active_col.load() % 3u));
        set_status("CHOP off — single sample");
        return;
    }
    set_sample_sub(SampleSub::Chop);
    auto& p = focus();
    if (p.chop_count > 0 && p.chop_selected < 0) p.chop_selected = 0;
    set_status("CHOP — pads=lazy/slices · B1=x2 B2=/2 B3=CLR · K3=2..16");
}

void Engine::equal_chop_split(unsigned n) {
    auto& p = focus();
    if (!p.has_sample()) {
        set_status("chop: empty pad");
        return;
    }
    break_undo_coalesce();
    push_undo();
    p.equal_chop_split(n);
    set_status(std::string("EQUAL ") + std::to_string(n) + " chops");
}

void Engine::set_chop_edge(bool edit_end, float pos01) {
    auto& p = focus();
    if (p.chop_count == 0 || p.chop_selected < 0) return;
    ensure_undo_point(); // coalesce continuous K1/K2 moves
    p.nudge_chop_edge(unsigned(p.chop_selected), edit_end, pos01);
    // Markers only — never rewrite pad.voice trim / live clip params (Ash).
    // If the Chop audition voice is sounding this slice, update its window only.
    if (p.voices[k_clip_voices].active()) {
        VoiceParams params = p.voice;
        p.apply_chop_bounds(params, unsigned(p.chop_selected),
                            /*force_one_shot=*/params.loop_mode == LoopMode::OneShot);
        p.voices[k_clip_voices].live_params(params);
    }
}

void Engine::erase_chop_for_pad(int pad_index) {
    // Chop mode Erase+pad: delete that pad's slice marker only — never the sample.
    auto& p = focus();
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    if (!p.has_sample()) {
        set_status("chop: empty pad");
        return;
    }
    const int idx = p.slice_for_pad(pad_index);
    if (idx < 0) {
        set_status(std::string("CHOP — pad") + std::to_string(pad_index + 1)
                   + " has no chop");
        return;
    }
    break_undo_coalesce();
    push_undo("erase chop");
    if (!p.remove_chop_for_pad(pad_index)) {
        set_status("CHOP — erase failed");
        return;
    }
    char line[48];
    std::snprintf(line, sizeof(line), "chop erased · %u left", p.chop_count);
    set_status(line);
}

void Engine::clear_all_chops() {
    // Soft B3 in Chop — wipe markers only; sample + sequence stay (Ash).
    auto& p = focus();
    if (!p.has_sample()) {
        set_status("chop: empty pad");
        return;
    }
    if (p.chop_count == 0) {
        set_status("CHOP — no chops");
        return;
    }
    break_undo_coalesce();
    push_undo("clear chops");
    // Drop AutoChop locks so notes revert to full-sample playback.
    const unsigned len = p.clip.safe_length();
    for (unsigned s = 0; s < len; ++s)
        p.clip.steps[s].clear_auto(AutoChop);
    p.clear_chops();
    set_status("CHOP — all chops cleared");
}

void Engine::chop_equal_double() {
    // Soft B1: equal-slice ladder 2 → 4 → 8 → 16 (Ash).
    auto& p = focus();
    if (!p.has_sample()) {
        set_status("chop: empty pad");
        return;
    }
    const unsigned cur = p.chop_count;
    unsigned n = 2;
    if (cur >= 16) n = 16;
    else if (cur >= 8) n = 16;
    else if (cur >= 4) n = 8;
    else if (cur >= 2) n = 4;
    equal_chop_split(n);
}

void Engine::chop_equal_halve() {
    // Soft B2: equal-slice ladder 16 → 8 → 4 → 2 (Ash).
    auto& p = focus();
    if (!p.has_sample()) {
        set_status("chop: empty pad");
        return;
    }
    const unsigned cur = p.chop_count;
    if (cur < 2) {
        set_status("CHOP — no chops to halve");
        return;
    }
    unsigned n = 2;
    if (cur > 8) n = 8;
    else if (cur > 4) n = 4;
    else if (cur > 2) n = 2;
    else n = 2;
    equal_chop_split(n);
}

void Engine::chop_pad_press(int pad_index) {
    // Chop overlay on the focused sample only (Ash):
    // - Lazy armed: pad press drops a marker at the playhead and owns that slice.
    // - Else if pad already owns a slice: select + audition that bounded slice.
    // - Else (no chops / fresh lazy): first pad starts playback as slice 1.
    // Markers never rewrite pad.voice trim; clip voices keep playing (isolation).
    auto& p = focus();
    if (!p.has_sample()) {
        set_status("chop: empty pad");
        return;
    }
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    const unsigned sr = clock.sample_rate() ? clock.sample_rate() : 44100;

    auto any_playhead = [&](float& pos_out) -> bool {
        // Prefer clip voices (running sequence) so lazy can stamp without
        // restarting an already-playing full sample.
        for (unsigned i = 0; i < k_clip_voices; ++i) {
            if (p.voices[i].active()) {
                pos_out = p.voices[i].norm_pos();
                return true;
            }
        }
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) {
            if (p.voices[i].active()) {
                pos_out = p.voices[i].norm_pos();
                return true;
            }
        }
        return false;
    };

    auto start_lazy_audit_play = [&]() {
        VoiceParams play = p.voice;
        // Full-file scrub for marker drops — never rewrite pad.voice trim.
        play.start = 0.f;
        play.end = 1.f;
        play.loop_mode = LoopMode::OneShot;
        play.amp_mode = AmpEnvMode::Adsr;
        play.amp_sustain = 1.f;
        play.amp_release_ms = 40.f;
        for (unsigned i = k_clip_voices; i < k_max_voices; ++i) p.voices[i].force_stop();
        p.voices[k_clip_voices].note_on(p.sample_ptr(), play, 1.f, sr);
    };

    if (p.chop_lazy_armed) {
        float pos = 0.f;
        bool got = any_playhead(pos);
        if (!got) {
            // Playback ended mid-lazy: resume scrub from the last marker. This
            // press restarts play only — next presses stamp as the playhead moves.
            if (p.chop_count >= k_max_chops) {
                p.chop_lazy_armed = false;
                set_status("CHOP — max 16 slices");
                return;
            }
            pos = p.chop_count > 0 ? p.chops[p.chop_count - 1] : 0.f;
            VoiceParams play = p.voice;
            play.start = pos;
            play.end = 1.f;
            play.loop_mode = LoopMode::OneShot;
            play.amp_mode = AmpEnvMode::Adsr;
            play.amp_sustain = 1.f;
            play.amp_release_ms = 40.f;
            for (unsigned i = k_clip_voices; i < k_max_voices; ++i) p.voices[i].force_stop();
            p.voices[k_clip_voices].note_on(p.sample_ptr(), play, 1.f, sr);
            set_status("CHOP lazy — resumed · hit pads to drop");
            return;
        }
        break_undo_coalesce();
        push_undo();
        const int idx = p.add_chop_at(pos, pad_index);
        if (idx < 0) {
            set_status("CHOP — max 16 slices");
            return;
        }
        p.chop_selected = idx;
        char line[48];
        std::snprintf(line, sizeof(line), "chop #%d → pad%d @ %.2f",
                      idx + 1, pad_index + 1, double(pos));
        set_status(line);
        return;
    }

    const int existing = p.slice_for_pad(pad_index);
    if (existing >= 0) {
        p.trigger_chop_slice(unsigned(existing), 1.f, sr);
        float a = 0.f, b = 1.f;
        p.chop_bounds(unsigned(existing), a, b);
        // Do not write a/b into pad.voice — markers stay independent of trim.
        char line[40];
        std::snprintf(line, sizeof(line), "slice %d  %.2f–%.2f",
                      existing + 1, double(a), double(b));
        set_status(line);
        return;
    }

    // Soft-restart lazy only when there are no chops yet (don't wipe equal/lazy).
    if (p.chop_count > 0) {
        set_status("CHOP — pad has no slice · Erase+pad or EQ · lazy from empty");
        return;
    }

    // Start lazy chop: this pad becomes slice 1 at 0; further pads drop markers.
    // Never stop a running clip — stamp against its playhead, or start an audit scrub.
    break_undo_coalesce();
    push_undo();
    p.clear_chops();
    p.chops[0] = 0.f;
    p.chop_pad[0] = int8_t(pad_index);
    p.chop_count = 1;
    p.chop_selected = 0;
    p.chop_lazy_armed = true;
    float ignore = 0.f;
    if (!any_playhead(ignore))
        start_lazy_audit_play();
    set_status(std::string("CHOP lazy — pad") + std::to_string(pad_index + 1)
               + " play · hit pads to drop");
}

void Engine::enter_envs_page() {
    set_sample_sub(SampleSub::Env);
}

void Engine::enter_filter_page() {
    set_sample_sub(SampleSub::Filter);
}

void Engine::select_pad_fx(int pad_index) {
    // Hold Pad FX + pad. Focus only — clip launch, stop, and retrigger stay put.
    // Keep the slots / params / mixer page the editor was already on.
    if (pad_index < 0 || pad_index >= int(k_num_pads)) return;
    const bool on_fx = PadPage(page.load()) == PadPage::PadFx;
    const auto view = on_fx ? focus().fx_view : PadFxView::Slots;
    focused.store(pad_index);
    auto& p = pads[size_t(pad_index)];
    p.fx_view = view;
    if (!on_fx) {
        pad_fx_return_primary.store(primary.load());
        pad_fx_return_sample_sub.store(sample_sub.load());
        page.store(uint8_t(PadPage::PadFx));
    }
    set_status(p.name + " FX");
}

void Engine::enter_pad_fx_page() {
    // Toggle: Pad FX opens insert editor; again returns to prior SAMPLE/SEQ screen.
    if (PadPage(page.load()) == PadPage::PadFx) {
        if (PrimaryMode(pad_fx_return_primary.load()) == PrimaryMode::Seq) {
            enter_seq_mode();
            return;
        }
        set_sample_sub(SampleSub(pad_fx_return_sample_sub.load()));
        return;
    }
    pad_fx_return_primary.store(primary.load());
    pad_fx_return_sample_sub.store(sample_sub.load());
    page.store(uint8_t(PadPage::PadFx));
    focus().fx_view = PadFxView::Slots;
    set_status("PAD FX — B1 slots · B2 params · B3 mix · wheel=list · click=assign · ± reorder");
}

void Engine::set_pad_fx_view(PadFxView v) {
    focus().fx_view = v;
    page.store(uint8_t(PadPage::PadFx));
    switch (v) {
    case PadFxView::Slots: set_status("PAD FX · SLOTS — wheel list · click assign"); break;
    case PadFxView::Params: set_status("PAD FX · PARAMS — knobs = insert A/B/C"); break;
    case PadFxView::Mixer: set_status("PAD FX · MIX — knobs = slot wet"); break;
    }
}

void Engine::nudge_pad_fx_catalog(int delta) {
    if (delta == 0) return;
    auto& p = focus();
    // Compact catalog: skip the retired Decimate id so the wheel never lands on it.
    const int n = int(k_insert_fx_catalog_count);
    int idx = insert_fx_catalog_index(insert_fx_from_raw(
        uint8_t(std::clamp(p.fx_catalog, 0, 255))));
    idx = (idx + delta) % n;
    if (idx < 0) idx += n;
    p.fx_catalog = int(insert_fx_catalog_at(unsigned(idx)));
    set_status(std::string("FX ") + insert_fx_name(InsertFx(p.fx_catalog)));
}

void Engine::assign_pad_fx_from_catalog() {
    auto& p = focus();
    p.assign_catalog_to_slot();
    set_status(std::string("slot ") + std::to_string(int(p.fx_slot) + 1) + " ← "
               + insert_fx_name(p.inserts[p.fx_slot % k_insert_slots].type));
}

void Engine::reorder_pad_fx_slot(int direction) {
    focus().reorder_insert(direction);
    set_status(std::string("slot ") + std::to_string(int(focus().fx_slot) + 1));
}

void Engine::arm_lock_step_at_cursor() {
    clamp_seq_cursor();
    const int step = seq_cursor_clamped();
    lock_step.store(step, std::memory_order_relaxed);
    set_status("armed step " + std::to_string(step + 1) + " — knobs = step locks");
}

void Engine::half_length() {
    break_undo_coalesce();
    push_undo();
    focus().clip.half();
    clamp_seq_cursor();
    follow_seq_view();
    flash_confirm("sequence halved");
}
void Engine::double_length() {
    // Stock Shift+DOUBLE: duplicate brace contents; push later steps; expand brace.
    break_undo_coalesce();
    push_undo();
    focus().clip.double_brace();
    clamp_seq_cursor();
    follow_seq_view();
    flash_confirm("sequence doubled");
}
void Engine::trim_seq_to_brace() {
    break_undo_coalesce();
    push_undo();
    focus().clip.trim_to_brace();
    clamp_seq_cursor();
    follow_seq_view();
    set_status(focus().name + " TRIM to brace len " + std::to_string(focus().clip.safe_length()));
}
void Engine::half_speed() {
    focus().clip.half_speed();
    clamp_seq_cursor();
    follow_seq_view();
    flash_confirm("half speed");
}
void Engine::double_speed() {
    focus().clip.double_speed();
    clamp_seq_cursor();
    follow_seq_view();
    flash_confirm("double speed");
}

void Engine::cycle_launch_mode(int pad_index) {
    auto& p = pad(pad_index);
    p.launch_mode = LaunchMode((uint8_t(p.launch_mode) + 1) % 3);
    set_status(std::string("LAUNCH ") + launch_name(p.launch_mode));
}

void Engine::cycle_sample_loop(int pad_index) {
    // Loop button: One-shot → Forward → Ping-pong. Never touches launch or amp env.
    auto& p = pad(pad_index);
    auto& v = p.voice;
    v.loop_mode = LoopMode((uint8_t(clamp_loop_mode(int(v.loop_mode))) + 1) % 3);
    // Live param push only — no note_on / choke / amp or launch latch.
    live_push_pad(pad_index);
    set_status(loop_mode_name(v.loop_mode));
}

void Engine::toggle_sample_reverse(int pad_index) {
    // Stock Shift+Loop = reverse. SAMPLE only — SEQ Shift+Loop is brace jump (Ash).
    auto& p = pad(pad_index);
    p.voice.reverse = !p.voice.reverse;
    live_push_pad(pad_index);
    flash_confirm(p.voice.reverse ? "Reverse ON" : "Reverse OFF");
}

void Engine::toggle_auto_record() {
    // Latch (press on / press off) — never SAMPLE↔SEQ flip, never stop clips.
    const bool on = !auto_record.load();
    auto_record.store(on);
    erase_auto_param.store(-1);
    auto_cleared_banner.store(-1);
    // Close the current automation undo gesture when REC flips (Ash).
    break_undo_coalesce();
    // SEQ while latched: pads write notes (no launch). SAMPLE pads still trigger.
    set_status(on ? "REC latch — SEQ pads=notes · SAMPLE=trig · knobs=auto"
                  : "REC off — SEQ pads launch again");
}

void Engine::record_auto(AutoParam param, float value) {
    if (!auto_record.load()) return;
    auto& p = focus();
    if (!p.clip.playing || !clock.running()) return;
    const unsigned step = p.clip.step_index;
    if (step >= p.clip.safe_length()) return;
    // One undo frame per REC gesture — captured before lane writes so Shift+−
    // removes automation without restoring an older unrelated pitch (Ash).
    ensure_undo_point("automation");
    p.clip.steps[step].set_auto(param, value);
    if (param == AutoFxA || param == AutoFxB || param == AutoFxC)
        p.clip.steps[step].fx_lock_slot = p.fx_slot % k_insert_slots;
    // Live push so automation is audible immediately without retrigger.
    apply_playhead_automation(p);
    if (param == AutoFxA || param == AutoFxB || param == AutoFxC)
        apply_step_insert_locks(p, p.clip.steps[step]);
}

void Engine::request_erase_auto(AutoParam param) {
    // Immediate clear + mid-screen confirm toast (same as Metro / Shift+pad — Ash).
    // Top-of-graphic white text was lost under chop markers / soft chips.
    clear_auto_param(focused.load(), param);
    erase_auto_param.store(-1);
    auto_cleared_banner.store(-1);
    auto_cleared_ns.store(0);
    flash_confirm(std::string("cleared ") + auto_param_name(param));
}

void Engine::confirm_erase_auto() {
    const int p = erase_auto_param.load();
    if (p < 0 || p >= int(AutoCount)) {
        erase_auto_param.store(-1);
        return;
    }
    request_erase_auto(AutoParam(p));
}

void Engine::cancel_erase_auto() {
    if (erase_auto_param.load() < 0) return;
    erase_auto_param.store(-1);
    flash_confirm("Erase cancelled");
}

AutoParam Engine::current_lock_param() const {
    return AutoParam(std::min(uint8_t(AutoCount - 1), lock_param.load()));
}

UndoFrame Engine::capture_undo_frame() const {
    UndoFrame frame {};
    frame.focused = focused.load();
    frame.lock_param = lock_param.load();
    for (unsigned i = 0; i < k_num_pads; ++i) {
        const auto& p = pads[i];
        auto& s = frame.pads[i];
        s.length = p.clip.safe_length();
        s.loop_start = p.clip.loop_start;
        s.loop_end = p.clip.loop_end;
        s.steps = p.clip.steps;
        s.voice = p.voice;
        s.chops = p.chops;
        s.chop_pad = p.chop_pad;
        s.chop_count = p.chop_count;
        s.chop_selected = p.chop_selected;
        s.level = p.level;
        s.sample_note_on = p.sample_note_on;
        s.sample = p.sample_ptr();
        s.library_path = p.library_path;
        s.ram_edited = p.ram_edited;
        s.launch_mode = p.launch_mode;
        s.inserts = p.inserts;
        s.fx_slot = p.fx_slot;
        s.fx_catalog = p.fx_catalog;
    }
    return frame;
}

void Engine::apply_undo_frame(const UndoFrame& frame) {
    undo_suppress_ = true;
    focused.store(std::clamp(frame.focused, 0, int(k_num_pads) - 1));
    lock_param.store(frame.lock_param);
    for (unsigned i = 0; i < k_num_pads; ++i) {
        auto& p = pads[i];
        const auto& s = frame.pads[i];
        const bool playing = p.clip.playing;
        const unsigned step_i = p.clip.step_index;
        const int last = p.clip.last_tick_step;
        p.clip.length = s.length;
        p.clip.loop_start = s.loop_start;
        p.clip.loop_end = s.loop_end;
        p.clip.steps = s.steps;
        p.clip.clamp_brace();
        p.clip.playing = playing;
        p.clip.step_index = step_i;
        p.clip.last_tick_step = last;
        p.voice = s.voice;
        p.chops = s.chops;
        p.chop_pad = s.chop_pad;
        p.chop_count = s.chop_count;
        p.chop_selected = s.chop_selected;
        p.level = s.level;
        p.sample_note_on = s.sample_note_on;
        p.store_sample(s.sample);
        std::atomic_store_explicit(&live_samples[i], s.sample, std::memory_order_release);
        p.library_path = s.library_path;
        p.ram_edited = s.ram_edited;
        p.launch_mode = s.launch_mode;
        p.inserts = s.inserts;
        p.fx_slot = s.fx_slot;
        p.fx_catalog = s.fx_catalog;
        p.sync_edit_to_voice();
    }
    clamp_seq_cursor();
    follow_seq_view();
    undo_suppress_ = false;
    undo_coalesce_ = false;
}

void Engine::push_undo(const char* label) {
    if (undo_suppress_) return;
    UndoFrame frame = capture_undo_frame();
    frame.label.fill('\0');
    if (label && label[0]) {
        const size_t n = std::min(std::strlen(label), frame.label.size() - 1);
        std::memcpy(frame.label.data(), label, n);
    } else {
        std::memcpy(frame.label.data(), "edit", 4);
    }
    undo_stack_.push_back(std::move(frame));
    while (undo_stack_.size() > k_undo_depth) undo_stack_.pop_front();
    redo_stack_.clear();
    undo_coalesce_ = true;
}

void Engine::ensure_undo_point(const char* label) {
    if (undo_suppress_ || undo_coalesce_) return;
    push_undo(label && label[0] ? label : "edit");
}

void Engine::break_undo_coalesce() {
    undo_coalesce_ = false;
}

bool Engine::undo() {
    if (undo_stack_.empty()) {
        flash_confirm("UNDO — empty");
        return false;
    }
    const UndoFrame frame = undo_stack_.back();
    undo_stack_.pop_back();
    UndoFrame current = capture_undo_frame();
    current.label = frame.label; // same action name for Redo toast
    redo_stack_.push_back(std::move(current));
    while (redo_stack_.size() > k_undo_depth) redo_stack_.pop_front();
    apply_undo_frame(frame);
    const char* name = frame.label.data()[0] ? frame.label.data() : "edit";
    flash_confirm(std::string("Undo ") + name);
    return true;
}

bool Engine::redo() {
    if (redo_stack_.empty()) {
        flash_confirm("REDO — empty");
        return false;
    }
    const UndoFrame frame = redo_stack_.back();
    redo_stack_.pop_back();
    UndoFrame current = capture_undo_frame();
    current.label = frame.label;
    undo_stack_.push_back(std::move(current));
    while (undo_stack_.size() > k_undo_depth) undo_stack_.pop_front();
    apply_undo_frame(frame);
    const char* name = frame.label.data()[0] ? frame.label.data() : "edit";
    flash_confirm(std::string("Redo ") + name);
    return true;
}

void Engine::cycle_lock_param(int direction) {
    int cur = int(lock_param.load());
    cur = (cur + direction) % int(AutoCount);
    if (cur < 0) cur += int(AutoCount);
    lock_param.store(uint8_t(cur));
    set_status(std::string("LOCK ") + auto_param_lock_label(AutoParam(cur)));
}

void Engine::set_lock_param_from_knob(float t01) {
    // Shift+K1: select lock parameter (stock-like). Does not write a step.
    t01 = std::clamp(t01, 0.f, 1.f);
    const int idx = std::clamp(int(t01 * float(AutoCount - 1) + 0.5f), 0, int(AutoCount) - 1);
    lock_param.store(uint8_t(idx));
    set_status(std::string("LOCK ") + auto_param_lock_label(AutoParam(idx))
               + " · K2 = value");
}

void Engine::set_lock_value_from_unit(float t01) {
    // Shift+K2: write current lock param on hover step (empty OK).
    ensure_undo_point();
    auto& p = focus();
    clamp_seq_cursor();
    const int cur = seq_cursor_clamped();
    if (cur < 0 || cur >= int(p.clip.safe_length())) return;
    auto& st = p.clip.steps[size_t(cur)];
    const AutoParam ap = current_lock_param();
    float v = auto_param_from_unit(ap, t01);
    if (ap == AutoChop) {
        const float max_i = p.chop_count > 0 ? float(p.chop_count - 1) : float(k_max_chops - 1);
        v = std::clamp(std::round(v), 0.f, max_i);
    }
    st.set_auto(ap, v);
    if (ap == AutoFxA || ap == AutoFxB || ap == AutoFxC)
        st.fx_lock_slot = p.fx_slot % k_insert_slots;
    apply_playhead_automation(p);
    char val[24];
    format_auto_param_value(val, sizeof(val), ap, v);
    set_status(std::string("LOCK ") + auto_param_lock_label(ap) + " @"
               + std::to_string(cur + 1) + " = " + val);
}

void Engine::begin_seq_shift_locks() {
    // Shift held: K1 = lock param, K2 = value, wheel scrolls steps. ± = undo/redo.
    seq_sub_before_shift.store(seq_sub.load());
    set_seq_sub(SeqSub::Lock);
    arm_lock_step_at_cursor();
    set_status(std::string("LOCK ") + auto_param_lock_label(current_lock_param())
               + " · K1 param · K2 value · K3 ROTATE");
}

void Engine::end_seq_shift_locks() {
    // Release Shift → note-position scroll + brace knobs again.
    break_undo_coalesce();
    const auto prev = SeqSub(seq_sub_before_shift.load());
    if (prev == SeqSub::Lock) set_seq_sub(SeqSub::Brace);
    else set_seq_sub(prev == SeqSub::Grid ? SeqSub::Brace : prev);
    lock_step.store(-1, std::memory_order_relaxed);
    // Accidental Sample Select during Shift often lands in Browser — bail back to SEQ.
    if (PadPage(page.load()) == PadPage::Browser
        && PrimaryMode(browser_return_primary.load()) == PrimaryMode::Seq) {
        browser_back();
        return;
    }
    set_status("SEQ — wheel scrolls steps · knobs = brace");
}

void Engine::nudge_lock_param_value(int wheel_delta) {
    // Legacy / host tests: nudge current lock on hover (Shift+wheel now scrolls steps).
    if (wheel_delta == 0) return;
    ensure_undo_point();
    auto& p = focus();
    clamp_seq_cursor();
    const int cur = seq_cursor_clamped();
    if (cur < 0 || cur >= int(p.clip.safe_length())) return;
    auto& st = p.clip.steps[size_t(cur)];
    const AutoParam ap = current_lock_param();
    VoiceParams base = apply_step_locks(p.voice, st);
    float v = 0.f;
    float step = 0.02f;
    switch (ap) {
    case AutoStart: v = base.start; break;
    case AutoEnd: v = base.end; break;
    case AutoLoop: v = base.loop_point; break;
    case AutoAmpAtk: v = base.amp_attack_ms; step = 8.f; break;
    case AutoAmpDec: v = base.amp_decay_ms; step = 10.f; break;
    case AutoAmpSus: v = base.amp_sustain; break;
    case AutoAmpRel: v = base.amp_release_ms; step = 10.f; break;
    case AutoPitch: v = base.transpose_semitones; step = 1.f; break;
    case AutoFine: v = base.fine_cents; step = 5.f; break;
    case AutoOct: v = base.octave; step = 1.f; break;
    case AutoFiltCut: v = base.filter_base; break;
    case AutoFiltReso: v = base.filter_reso; break;
    case AutoFiltType: v = float(base.filter_type); step = 1.f; break;
    case AutoFiltAmt: v = base.filter_amount; break;
    case AutoFiltAtk: v = base.filter_attack_ms; step = 5.f; break;
    case AutoFiltDec: v = base.filter_decay_ms; step = 8.f; break;
    case AutoFiltSus: v = base.filter_sustain; break;
    case AutoVelocity: v = st.has_auto(AutoVelocity) ? st.velocity
                        : (st.on ? st.velocity : 1.f); break;
    case AutoChop: v = st.has_auto(AutoChop) ? st.chop_index : 0.f; step = 1.f; break;
    case AutoFxA: case AutoFxB: case AutoFxC: {
        const unsigned s = (st.has_auto(ap) ? st.fx_lock_slot : p.fx_slot) % k_insert_slots;
        if (ap == AutoFxA) v = st.has_auto(AutoFxA) ? st.fx_a : p.inserts[s].a;
        else if (ap == AutoFxB) v = st.has_auto(AutoFxB) ? st.fx_b : p.inserts[s].b;
        else v = st.has_auto(AutoFxC) ? st.fx_c : p.inserts[s].c;
        break;
    }
    default: break;
    }
    v += float(wheel_delta) * step;
    switch (ap) {
    case AutoStart: case AutoEnd: case AutoLoop:
    case AutoAmpSus: case AutoFiltCut: case AutoFiltReso: case AutoFiltAmt: case AutoFiltSus:
    case AutoVelocity:
    case AutoFxA: case AutoFxB: case AutoFxC:
        v = std::clamp(v, 0.f, 1.f); break;
    case AutoFiltType:
        v = float(clamp_filter_type(int(std::round(v))));
        break;
    case AutoChop: {
        const float max_i = p.chop_count > 0 ? float(p.chop_count - 1) : float(k_max_chops - 1);
        v = std::clamp(std::round(v), 0.f, max_i);
        break;
    }
    case AutoAmpAtk: case AutoAmpDec: case AutoAmpRel:
    case AutoFiltAtk: case AutoFiltDec:
        v = std::clamp(v, 0.2f, 900.f); break;
    case AutoPitch: v = std::clamp(v, -72.f, 72.f); break;
    case AutoFine: v = std::clamp(v, -100.f, 100.f); break;
    case AutoOct: v = std::clamp(std::round(v), -6.f, 6.f); break;
    default: break;
    }
    st.set_auto(ap, v);
    if (ap == AutoFxA || ap == AutoFxB || ap == AutoFxC)
        st.fx_lock_slot = p.fx_slot % k_insert_slots;
    apply_playhead_automation(p);
    set_status(std::string("LOCK ") + auto_param_lock_label(ap) + " @" + std::to_string(cur + 1));
}

void Engine::clear_auto_param(int pad_index, AutoParam param) {
    auto& p = pad(pad_index);
    const unsigned len = p.clip.safe_length();
    for (unsigned i = 0; i < len; ++i)
        p.clip.steps[i].clear_auto(param);
    apply_playhead_automation(p);
}

void Engine::apply_playhead_automation(PadCell& p) {
    // Merge smoothed playhead locks into sounding voices — no note_on.
    VoiceParams params = p.voice;
    if (p.clip.playing) {
        const ClipLane& lane = static_cast<const ClipLane&>(p.clip);
        const unsigned ls = lane.safe_loop_start();
        const unsigned le = lane.safe_loop_end();
        const unsigned brace = le >= ls ? (le - ls + 1u) : 1u;
        const float pos = brace_step_position(
            clock.sample_pos(), clock.samples_per_beat(), brace);
        params = apply_smooth_step_locks(params, lane, ls, brace, pos);
        const unsigned i0 = brace == 0 ? 0u
            : std::min(unsigned(std::max(0.f, pos)), brace - 1u);
        p.apply_chop_lock(params, &lane.step_at(ls + i0));
        apply_smooth_insert_locks(p, lane, ls, brace, pos);
    }
    // Clip pool only — Chop audit / lazy scrub keep their own windows.
    for (unsigned vi = 0; vi < k_clip_voices; ++vi) {
        if (p.voices[vi].active()) p.voices[vi].live_params(params);
    }
}

void Engine::live_push_pad(int pad_index) {
    // Sound-design knob path: update pad defaults into ringing voices without
    // note_on / choke. While the clip runs, keep playhead locks applied so a
    // decay (etc.) edit cannot briefly strip AutoStart and snap pos_ (Ash).
    auto& p = pad(pad_index);
    clamp_trim_markers(p.voice);
    p.voice.level = p.level;
    if (p.clip.playing && clock.running()) {
        apply_playhead_automation(p);
        // Still push pad defaults into Chop audit (slice audition) when present.
        if (in_chop_mode() && focused.load() == pad_index
            && p.voices[k_clip_voices].active() && p.chop_selected >= 0) {
            VoiceParams audit = p.voice;
            p.apply_chop_bounds(audit, unsigned(p.chop_selected),
                                /*force_one_shot=*/audit.loop_mode == LoopMode::OneShot);
            p.voices[k_clip_voices].live_params(audit);
        }
        return;
    }
    for (auto& v : p.voices) {
        if (v.active()) v.live_params(p.voice);
    }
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
    // No wrap — stop at first/last sequence step (not brace). Backward past 1 stays (Ash).
    if (delta == 0) return;
    const int fi = std::clamp(focused.load(std::memory_order_relaxed), 0, int(k_num_pads) - 1);
    unsigned raw = pads[size_t(fi)].clip.length;
    const int len = int(raw == 0 || raw > k_max_steps ? 32u : raw);
    if (len <= 0) return;
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < 0 || cur >= len) cur = 0;
    // Keep delta tiny (surface sends ±1..±63); avoid wild jumps from bad MIDI.
    if (delta > 8) delta = 8;
    if (delta < -8) delta = -8;
    int next = cur + delta;
    if (next < 0) next = 0;
    if (next >= len) next = len - 1;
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
    break_undo_coalesce();
    push_undo();
    clamp_seq_cursor();
    const unsigned step = unsigned(seq_cursor_clamped());
    focus().clip.toggle_step(step);
    const bool on = focus().clip.step_at(step).on;
    set_status(std::string("step ") + std::to_string(step + 1) + (on ? " ON" : " OFF"));
}

void Engine::seq_wheel_click(bool shift_held) {
    // Click adds/toggles the note at the hover step, including while Shift is
    // held, so the note can be dropped and its lock set without releasing Shift.
    // Independent of lock_param — AutoChop must not block note entry (Ash).
    // Shift+wheel still scrolls; Shift+K1/K2/K3 stay param / value / rotate.
    if (shift_held)
        arm_lock_step_at_cursor();
    toggle_step_at_cursor();
}

void Engine::clear_pad_lane(int pad) {
    if (pad < 0 || pad >= int(k_num_pads)) return;
    break_undo_coalesce();
    push_undo("erase notes");
    focused.store(pad);
    auto& c = pads[size_t(pad)].clip;
    c.ensure_length(c.safe_length());
    // Notes + step locks only — never wipe sample / pad voice params (Ash).
    for (unsigned i = 0; i < c.safe_length(); ++i) c.steps[i] = {};
    clamp_seq_cursor();
    set_status(pads[size_t(pad)].name + " lane cleared");
}

void Engine::clear_focused_lane() {
    clear_pad_lane(focused.load());
}

void Engine::clear_pad_sample(int pad) {
    if (pad < 0 || pad >= int(k_num_pads)) return;
    break_undo_coalesce();
    push_undo("erase sample");
    focused.store(pad);
    // Drop a queued file load aimed at this pad so it cannot reappear.
    {
        std::lock_guard<std::mutex> guard(load_lock);
        if (pending_load.kind == LoadRequestKind::File && pending_load.pad == pad)
            pending_load = {};
    }
    auto& p = pads[size_t(pad)];
    p.release_all();
    p.release_sample_holds();
    p.store_sample(nullptr);
    std::atomic_store_explicit(&live_samples[size_t(pad)], std::shared_ptr<const LoadedSample> {},
                               std::memory_order_release);
    p.library_path.clear();
    p.ram_edited = false;
    p.clear_chops();
    // Sequence lane + pad voice params stay (Ash: clear assignment only).
    set_status(p.name + " sample cleared");
}

void Engine::set_loop_brace_start(unsigned step) {
    ensure_undo_point();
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
    ensure_undo_point();
    auto& c = focus().clip;
    c.ensure_length(c.safe_length());
    const unsigned len = c.safe_length();
    c.loop_end = std::min(step, len - 1);
    if (c.loop_end < c.loop_start) c.loop_start = c.loop_end;
    c.clamp_brace();
    set_status("BRACE " + std::to_string(c.safe_loop_start() + 1) + "-"
        + std::to_string(c.safe_loop_end() + 1) + " (clip loops here)");
}

void Engine::rotate_brace(int delta) {
    if (delta == 0) return;
    // Coalesce continuous Shift+K3 detents into one undo frame.
    ensure_undo_point();
    auto& c = focus().clip;
    c.clamp_brace();
    const unsigned ls = c.safe_loop_start();
    const unsigned le = c.safe_loop_end();
    const unsigned blen = le >= ls ? (le - ls + 1u) : 1u;
    if (blen <= 1u) {
        set_status("ROTATE — brace too short");
        return;
    }
    c.rotate_brace(delta);
    // Keep hover on the same musical event when possible.
    clamp_seq_cursor();
    const int cur = seq_cursor_clamped();
    if (cur >= int(ls) && cur <= int(le)) {
        int rel = cur - int(ls);
        int d = delta % int(blen);
        if (d < 0) d += int(blen);
        rel = (rel - d) % int(blen);
        if (rel < 0) rel += int(blen);
        set_seq_cursor(int(ls) + rel);
    }
    char line[64];
    std::snprintf(line, sizeof(line), "ROTATE %s ×%d  brace %u–%u",
                  delta > 0 ? "←" : "→", std::abs(delta), ls + 1, le + 1);
    set_status(line);
}

void Engine::rotate_brace_cursor_to_start() {
    auto& c = focus().clip;
    c.clamp_brace();
    const unsigned ls = c.safe_loop_start();
    const unsigned le = c.safe_loop_end();
    clamp_seq_cursor();
    const int cur = seq_cursor_clamped();
    if (cur < int(ls) || cur > int(le)) {
        set_status("ROTATE — hover inside brace");
        return;
    }
    // Left-rotate so hover content lands on brace start.
    rotate_brace(cur - int(ls));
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

void Engine::reveal_seq_brace() {
    // Wheel can scroll the zoom window off the brace. Shift+Loop jumps back (Ash).
    auto& c = focus().clip;
    c.clamp_brace();
    const int len = int(c.safe_length());
    if (len <= 0) return;
    const int ls = int(c.safe_loop_start());
    const int le = int(c.safe_loop_end());
    const int brace = le - ls + 1;

    // Fit both brace ends when possible — expand zoom to discrete stops if needed.
    static constexpr int stops[] = {4, 8, 16, 32, 64};
    int z = seq_zoom_clamped();
    if (brace > z) {
        z = stops[0];
        for (int s : stops) {
            z = s;
            if (s >= brace) break;
        }
    }
    if (z > len) z = std::max(1, len);
    if (z < 1) z = 1;

    // Prefer brace start near the left; center when there is spare room.
    int v = ls;
    if (brace < z) v = ls - (z - brace) / 2;
    const int max_v = std::max(0, len - z);
    if (v < 0) v = 0;
    if (v > max_v) v = max_v;
    // Guarantee both ends stay inside the window when brace ≤ zoom.
    if (brace <= z) {
        if (ls < v) v = ls;
        if (le >= v + z) v = le - z + 1;
        if (v < 0) v = 0;
        if (v > max_v) v = max_v;
    }

    seq_zoom.store(z, std::memory_order_relaxed);
    seq_view.store(v, std::memory_order_relaxed);
    // Park hover inside the new window so follow_seq_view won't scroll away.
    int cur = seq_cursor.load(std::memory_order_relaxed);
    if (cur < v || cur >= v + z) {
        cur = ls;
        if (cur < v) cur = v;
        if (cur >= v + z) cur = v + z - 1;
        if (cur < 0) cur = 0;
        if (cur >= len) cur = len - 1;
        seq_cursor.store(cur, std::memory_order_relaxed);
    }
    set_status("BRACE " + std::to_string(ls + 1) + "-" + std::to_string(le + 1)
               + " · view " + std::to_string(v + 1));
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
    auto& pad = focus();
    auto& v = pad.voice;
    // Start/end nudges pull loop into range via live_push_focus → clamp_trim_markers.
    if (which == 0) v.start = std::clamp(v.start + delta, 0.f, 1.f);
    else if (which == 1) v.end = std::clamp(v.end + delta, 0.f, 1.f);
    else if (which == 2) v.transpose_semitones = std::clamp(v.transpose_semitones + delta, -72.f, 72.f);
    else if (which == 3) {
        v.amp_mode = AmpEnvMode::LoopAd;
        v.amp_loop_ms = std::clamp(v.amp_loop_ms + delta, 5.f, 2000.f);
    } else if (which == 4) {
        // Cutoff only — never latch filter_mode / filter_amount (Ash isolation).
        v.filter_base = std::clamp(v.filter_base + delta, 0.f, 1.f);
    } else if (which == 5) {
        // Loop ms only — never latch cutoff or force amount.
        v.filter_loop_ms = std::clamp(v.filter_loop_ms + delta, 5.f, 2000.f);
    }
    // Live push — never retrigger / choke other pads; keep playhead locks.
    live_push_focus();
}

void Engine::enter_project_page() {
    // Stock: Shift+Pad16 PROJECT only. Never stops clips.
    page.store(uint8_t(PadPage::Project));
    set_status("PROJECT — B1 save · B2 load · B3 new · Shift+Pad16");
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
constexpr int k_save_charset_len = 36;

const char* save_charset(bool upper) {
    return upper ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                 : "abcdefghijklmnopqrstuvwxyz0123456789";
}

std::string sanitize_project_name(const std::string& raw) {
    std::string out;
    for (unsigned char uc : raw) {
        const char c = char(uc);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!ok) continue;
        if (out.size() >= k_project_name_max) break;
        out.push_back(c);
    }
    return out;
}

std::string project_dir_for(const CardDiscovery& card) {
    if (card.card_top.empty()) return {};
    auto dir = std::filesystem::path(card.card_top) / "MPG" / "projects";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.string();
}

// Empty name → legacy single file (load of older projects only).
std::string project_path_for(const CardDiscovery& card, const std::string& name) {
    const std::string dir = project_dir_for(card);
    if (dir.empty()) return {};
    const std::string file = name.empty() ? std::string("glitch2pad.txt") : (name + ".txt");
    return (std::filesystem::path(dir) / file).string();
}
} // namespace

bool Engine::save_project() {
    // Pressing Save must not write. Name a new project, or choose overwrite / save as.
    begin_save();
    return false;
}

void Engine::open_name_prompt(const std::string& prefill) {
    save_edit_ = sanitize_project_name(prefill);
    save_cursor_ = unsigned(save_edit_.size());
    save_glyph_index_ = 0;
    if (!save_edit_.empty()) snap_save_glyph(save_edit_.back());
    save_prompt_ = SavePrompt::Name;
}

void Engine::snap_save_glyph(char c) {
    char want = c;
    if (shift.load()) {
        if (want >= 'a' && want <= 'z') want = char(want - 'a' + 'A');
    } else if (want >= 'A' && want <= 'Z') {
        want = char(want - 'A' + 'a');
    }
    const char* set = save_charset(shift.load());
    for (int i = 0; i < k_save_charset_len; ++i) {
        if (set[i] == want) {
            save_glyph_index_ = i;
            return;
        }
    }
}

char Engine::save_glyph() const {
    int i = save_glyph_index_;
    if (i < 0) i = 0;
    i %= k_save_charset_len;
    return save_charset(shift.load())[i];
}

void Engine::save_glyph_window(char* out, int width, int& highlight) const {
    if (!out || width <= 0) return;
    const char* set = save_charset(shift.load());
    const int half = width / 2;
    highlight = half;
    for (int i = 0; i < width; ++i) {
        int idx = save_glyph_index_ - half + i;
        idx %= k_save_charset_len;
        if (idx < 0) idx += k_save_charset_len;
        out[i] = set[idx];
    }
    out[width] = '\0';
}

void Engine::begin_save() {
    if (save_prompt_ != SavePrompt::None) return;
    if (project_saved_ && !project_name_.empty()) {
        save_prompt_ = SavePrompt::Overwrite;
        save_choice_ = SaveChoice::Overwrite;
        set_status("save — overwrite or save as");
        return;
    }
    open_name_prompt("");
    set_status("save — name the project");
}

void Engine::save_wheel(int delta) {
    if (delta == 0 || save_prompt_ == SavePrompt::None) return;
    if (save_prompt_ == SavePrompt::Overwrite) {
        save_choice_ = delta < 0 ? SaveChoice::Overwrite : SaveChoice::SaveAs;
        set_status(save_choice_ == SaveChoice::Overwrite ? "overwrite" : "save as");
        return;
    }
    int i = save_glyph_index_ + delta;
    i %= k_save_charset_len;
    if (i < 0) i += k_save_charset_len;
    save_glyph_index_ = i;
}

void Engine::save_click() {
    if (save_prompt_ == SavePrompt::Overwrite) {
        if (save_choice_ == SaveChoice::SaveAs) {
            open_name_prompt(project_name_);
            set_status("save as — edit the name");
            return;
        }
        if (write_project_file()) {
            project_saved_ = true;
            save_prompt_ = SavePrompt::None;
            set_status("overwrote " + project_name_);
        }
        return;
    }
    if (save_prompt_ != SavePrompt::Name) return;
    const char g = save_glyph();
    if (save_cursor_ < save_edit_.size()) {
        save_edit_[save_cursor_] = g;
        ++save_cursor_;
    } else if (save_edit_.size() < k_project_name_max) {
        save_edit_.push_back(g);
        save_cursor_ = unsigned(save_edit_.size());
    }
}

void Engine::save_move_char(int delta) {
    if (save_prompt_ != SavePrompt::Name || delta == 0) return;
    int c = int(save_cursor_) + delta;
    if (c < 0) c = 0;
    if (c > int(save_edit_.size())) c = int(save_edit_.size());
    save_cursor_ = unsigned(c);
    if (save_cursor_ < save_edit_.size()) snap_save_glyph(save_edit_[save_cursor_]);
}

void Engine::save_erase_char() {
    if (save_prompt_ != SavePrompt::Name || save_edit_.empty()) return;
    save_edit_.pop_back();
    if (save_cursor_ > save_edit_.size()) save_cursor_ = unsigned(save_edit_.size());
}

void Engine::save_clear_name() {
    if (save_prompt_ != SavePrompt::Name) return;
    save_edit_.clear();
    save_cursor_ = 0;
}

bool Engine::save_commit() {
    if (save_prompt_ == SavePrompt::Overwrite) {
        save_click();
        return save_prompt_ == SavePrompt::None && project_saved_;
    }
    if (save_prompt_ != SavePrompt::Name) return false;
    const std::string clean = sanitize_project_name(save_edit_);
    if (clean.empty()) {
        set_status("name the project");
        return false;
    }
    const std::string previous = project_name_;
    const bool same = project_saved_ && clean == previous;
    project_name_ = clean;
    if (!write_project_file()) {
        project_name_ = previous;
        return false;
    }
    project_saved_ = true;
    save_prompt_ = SavePrompt::None;
    save_edit_.clear();
    set_status(same ? ("overwrote " + project_name_) : ("saved " + project_name_));
    return true;
}

void Engine::save_cancel() {
    if (save_prompt_ == SavePrompt::None) return;
    save_prompt_ = SavePrompt::None;
    save_edit_.clear();
    set_status("save cancelled");
}

bool Engine::write_project_file() {
    refresh_card();
    const std::string name = sanitize_project_name(project_name_);
    if (name.empty()) {
        set_status("name the project");
        return false;
    }
    project_name_ = name;
    const std::string path = project_path_for(card, project_name_);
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
    out << "title " << project_name_ << "\n";
    out << "tempo " << clock.tempo() << "\n";
    out << "quant " << int(clock.global_quant()) << "\n";
    for (unsigned i = 0; i < k_num_pads; ++i) {
        auto& p = pads[i];
        auto sample = p.sample_ptr();
        // RAM edits (normalize / trim): write a project copy — never overwrite Sample Library.
        std::string sample_path = sample ? sample->path : "";
        if (p.ram_edited && sample && sample->ok() && !card.card_top.empty()) {
            auto dir = std::filesystem::path(card.card_top) / "MPG" / "projects";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            std::string base = "pad" + std::to_string(i + 1) + "-edit";
            const std::string wav = (dir / (base + ".wav")).string();
            std::string err;
            if (write_wav_mono(wav, sample->mono,
                               sample->sample_rate ? sample->sample_rate : 44100, err)) {
                sample_path = wav;
                auto written = std::make_shared<LoadedSample>(*sample);
                written->path = wav;
                written->name = base + ".wav";
                p.store_sample(written);
                p.ram_edited = false; // now on disk as project copy
            }
        }
        out << "pad " << i << "\n";
        out << "path " << sample_path << "\n";
        out << "name " << (sample ? sample->name : "") << "\n";
        out << "launch " << int(p.launch_mode) << "\n";
        out << "loop " << int(p.voice.loop_mode) << "\n";
        out << "reverse " << (p.voice.reverse ? 1 : 0) << "\n";
        out << "start " << p.voice.start << " end " << p.voice.end << "\n";
        out << "pitch " << p.voice.transpose_semitones << " " << p.voice.fine_cents << " "
            << p.voice.octave << "\n";
        out << "penv " << int(p.voice.pitch_env_mode) << " " << p.voice.pitch_env_amount << " "
            << p.voice.pitch_env_attack_ms << " " << p.voice.pitch_env_decay_ms << " "
            << p.voice.pitch_env_sustain << " " << p.voice.pitch_env_loop_ms << "\n";
        out << "amp " << int(p.voice.amp_mode) << " " << p.voice.amp_loop_ms << " "
            << p.voice.amp_attack_ms << " " << p.voice.amp_decay_ms << " "
            << p.voice.amp_sustain << " " << p.voice.amp_release_ms << "\n";
        out << "filt " << int(p.voice.filter_mode) << " " << p.voice.filter_base << " "
            << p.voice.filter_amount << " " << p.voice.filter_loop_ms << " "
            << p.voice.filter_reso << " " << int(p.voice.filter_type) << "\n";
        out << "level " << p.level << "\n";
        out << "len " << p.clip.safe_length() << " brace " << p.clip.safe_loop_start() << " "
            << p.clip.safe_loop_end() << "\n";
        out << "steps";
        const unsigned len = p.clip.safe_length();
        for (unsigned s = 0; s < len; ++s) out << " " << (p.clip.steps[s].on ? 1 : 0);
        out << "\n";
    }
    if (!out) {
        set_status("save project: cannot write");
        return false;
    }
    return true;
}

bool Engine::load_project() {
    refresh_card();
    const std::string path = project_path_for(card, project_name_);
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
    bool saw_title = false;
    while (in >> key) {
        if (key == "title") {
            std::string title;
            in >> title;
            const std::string clean = sanitize_project_name(title);
            if (!clean.empty()) {
                project_name_ = clean;
                saw_title = true;
            }
        } else if (key == "tempo") {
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
            pads[size_t(cur)].voice.loop_mode = clamp_loop_mode(v); // drop legacy Wrap/Scrub
        } else if (key == "reverse") {
            int v = 0;
            in >> v;
            pads[size_t(cur)].voice.reverse = (v != 0);
        } else if (key == "start") {
            float s = 0, e = 1;
            std::string end_key;
            in >> s >> end_key >> e;
            pads[size_t(cur)].voice.start = s;
            pads[size_t(cur)].voice.end = e;
        } else if (key == "pitch") {
            auto& v = pads[size_t(cur)].voice;
            std::string rest;
            std::getline(in, rest);
            std::istringstream iss(rest);
            iss >> v.transpose_semitones;
            float fine = 0.f, oct = 0.f;
            if (iss >> fine) {
                v.fine_cents = fine;
                if (iss >> oct) v.octave = oct;
            }
        } else if (key == "penv") {
            // New: mode amt atk dec sus loop. Legacy: mode amt dec loop.
            int mode = 0;
            float a = 0.f, b = 0.f, c = 0.f, d = 0.f, e = 0.f;
            in >> mode >> a >> b >> c;
            pads[size_t(cur)].voice.pitch_env_mode = PitchEnvMode(std::clamp(mode, 0, 2));
            pads[size_t(cur)].voice.pitch_env_amount = a;
            if (in >> d >> e) {
                pads[size_t(cur)].voice.pitch_env_attack_ms = b;
                pads[size_t(cur)].voice.pitch_env_decay_ms = c;
                pads[size_t(cur)].voice.pitch_env_sustain = d;
                pads[size_t(cur)].voice.pitch_env_loop_ms = e;
            } else {
                pads[size_t(cur)].voice.pitch_env_decay_ms = b;
                pads[size_t(cur)].voice.pitch_env_loop_ms = c;
            }
        } else if (key == "amp") {
            int mode = 0;
            float ms = 60.f;
            in >> mode >> ms;
            pads[size_t(cur)].voice.amp_mode = AmpEnvMode(std::clamp(mode, 0, 2));
            pads[size_t(cur)].voice.amp_loop_ms = ms;
            float atk = 0, dec = 0, sus = 0, rel = 0;
            if (in >> atk >> dec >> sus >> rel) {
                pads[size_t(cur)].voice.amp_attack_ms = atk;
                pads[size_t(cur)].voice.amp_decay_ms = dec;
                pads[size_t(cur)].voice.amp_sustain = sus;
                pads[size_t(cur)].voice.amp_release_ms = rel;
            }
        } else if (key == "filt") {
            int mode = 0;
            float base = 1, amt = 0, ms = 90, reso = 0.2f;
            int ftype = 0;
            in >> mode >> base >> amt >> ms;
            // Optional trailing reso + type (older projects omit type).
            if (in >> reso) pads[size_t(cur)].voice.filter_reso = reso;
            if (in >> ftype)
                pads[size_t(cur)].voice.filter_type = clamp_filter_type(ftype);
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
    if (saw_title || !project_name_.empty()) project_saved_ = true;
    set_status(project_name_.empty() ? "project loaded" : ("project loaded " + project_name_));
    return true;
}

void Engine::new_project() {
    // Blank project: identical to cold start — no notes, no samples, fresh
    // one-shot defaults. Previous sequence, sample, FX, tune, filter, and mix
    // must not survive. Loop stays one-shot until the player turns it on.
    cancel_copy();
    {
        std::lock_guard<std::mutex> guard(load_lock);
        pending_load = {};
    }
    for (unsigned i = 0; i < k_num_pads; ++i) {
        auto& p = pads[i];
        p.release_all();
        p.release_sample_holds(); // service thread — free retired preview/pad buffers
        p.store_sample(nullptr);
        std::atomic_store_explicit(&live_samples[i], std::shared_ptr<const LoadedSample> {},
                                   std::memory_order_release);
        p.library_path.clear();
        p.ram_edited = false;
        p.clip = ClipLane {};
        p.clip.ensure_length(32);
        p.clip.loop_start = 0;
        p.clip.loop_end = 15;
        p.clip.clamp_brace();
        p.voice = VoiceParams {};
        p.voice.loop_mode = LoopMode::OneShot;
        p.voice.amp_mode = AmpEnvMode::Adsr;
        p.voice.amp_attack_ms = 2.f;
        p.voice.amp_decay_ms = 80.f;
        p.voice.amp_sustain = 0.75f;
        p.voice.amp_release_ms = 60.f;
        p.voice.filter_mode = FilterEnvMode::Off;
        p.voice.filter_amount = 0.f;
        p.voice.pitch_env_mode = PitchEnvMode::Off;
        p.voice.pitch_env_amount = 0.f;
        p.sample_note_on = false;
        p.launch_mode = LaunchMode::Toggle;
        p.use_global_quant = true;
        p.launch_quant = LaunchQuant::Step16th;
        p.clear_chops();
        p.level = 0.9f;
        p.held = false;
        p.clip_want_on = false;
        p.inserts = {};
        p.fx_chain.reset();
        p.fx_slot = 0;
        p.fx_catalog = 1;
        p.fx_view = PadFxView::Slots;
        p.zoom_start = 0.f;
        p.zoom_end = 0.f;
        p.zoom_loop = 0.f;
        p.audio_muted.store(false);
        p.mute_pending.store(false);
        p.mute_want.store(false);
        p.mute_when.store(0);
        p.preview_gain.store(0.85f);
        p.sync_edit_to_voice();
    }
    clock.set_tempo(120.f);
    clock.set_global_quant(LaunchQuant::Step16th);
    clock.reset();
    undo_stack_.clear();
    redo_stack_.clear();
    undo_coalesce_ = false;
    seq_cursor.store(0);
    seq_zoom.store(16);
    seq_view.store(0);
    lock_step.store(-1);
    project_name_.clear();
    project_saved_ = false;
    save_prompt_ = SavePrompt::None;
    save_edit_.clear();
    save_cursor_ = 0;
    save_glyph_index_ = 0;
    set_status("new project — blank pads");
}

} // namespace sg
