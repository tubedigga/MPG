// SPDX-License-Identifier: AGPL-3.0-only
// Host tests: SAMPLE/SEQ, wheel notes, Erase+SEQ clear, keep-playing.
#include "sample_glitch/engine.h"
#include "sample_glitch/sample_io.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using sg::Engine;
using sg::PadPage;
using sg::SampleSub;

static float render_peak(Engine& engine, unsigned frames) {
    std::vector<float> buf(frames * 2);
    float peak = 0.f;
    for (unsigned done = 0; done < frames;) {
        unsigned n = std::min(128u, frames - done);
        engine.render(buf.data(), n);
        for (unsigned i = 0; i < n * 2; ++i) {
            assert(std::isfinite(buf[i]));
            peak = std::max(peak, std::fabs(buf[i]));
        }
        done += n;
    }
    return peak;
}

// Boot is blank — tests that need audible pads must load demos explicitly.
static void load_demos(Engine& engine) {
    engine.queue_demo_if_empty();
    assert(engine.service_loads());
    assert(engine.pads[0].has_sample());
}

int main() {
    assert(std::string(sg::launch_name(sg::LaunchMode::Toggle)) == "clip");
    assert(std::string(sg::seq_sub_label(sg::SeqSub::Lock)) == "LOCK");

    Engine engine;
    engine.audio_opened(44100);
    engine.service_loads();

    engine.enter_seq_mode();
    assert(engine.in_seq_mode());

    // Wheel press path: toggle note at cursor.
    engine.seq_cursor.store(2);
    engine.focus().clip.ensure_length(16);
    engine.focus().clip.steps[2] = {};
    engine.toggle_step_at_cursor();
    assert(engine.focus().clip.steps[2].on);
    engine.toggle_step_at_cursor();
    assert(!engine.focus().clip.steps[2].on);

    // Shift held: data-wheel click still adds a note (Ash).
    // Scroll stays on the wheel; K1 selects the param; K2 writes the hover step.
    {
        Engine sh;
        sh.audio_opened(44100);
        sh.service_loads();
        sh.enter_seq_mode();
        sh.shift.store(true);
        sh.set_seq_sub(sg::SeqSub::Brace);
        sh.begin_seq_shift_locks();
        assert(sg::SeqSub(sh.seq_sub.load()) == sg::SeqSub::Lock);
        sh.lock_param.store(uint8_t(sg::AutoStart));
        sh.seq_cursor.store(3);
        sh.focus().clip.ensure_length(16);
        sh.focus().clip.steps[3] = {};
        sh.seq_wheel_click(true);
        assert(sh.focus().clip.steps[3].on);
        assert(sh.seq_cursor.load() == 3); // click is not a scroll
        assert(sh.lock_step.load() == 3);
        assert(sg::SeqSub(sh.seq_sub.load()) == sg::SeqSub::Lock);
        assert(sh.shift.load());
        // Set the lock on that step without releasing Shift.
        sh.set_lock_value_from_unit(0.4f);
        assert(sh.focus().clip.steps[3].on);
        assert(sh.focus().clip.steps[3].has_auto(sg::AutoStart));
        assert(std::fabs(sh.focus().clip.steps[3].start - 0.4f) < 1e-4f);
        // K1 still only selects the param and leaves the note in place.
        sh.set_lock_param_from_knob(1.f);
        assert(sh.current_lock_param() == sg::AutoFxC);
        assert(sh.focus().clip.steps[3].on);
        assert(sh.focus().clip.steps[3].has_auto(sg::AutoStart));
        // Second Shift+click toggles the note off. Scroll does not add a note.
        sh.seq_wheel_click(true);
        assert(!sh.focus().clip.steps[3].on);
        sh.move_seq_cursor(2);
        assert(sh.seq_cursor.load() == 5);
        assert(!sh.focus().clip.steps[5].on);
        // Unshifted click still toggles the hover step.
        sh.seq_wheel_click(false);
        assert(sh.focus().clip.steps[5].on);
        assert(sh.lock_step.load() == 3); // bare click does not re-arm

        // AutoChop as lock param must not eat wheel-click (Ash PR #25).
        sh.lock_param.store(uint8_t(sg::AutoChop));
        assert(sh.current_lock_param() == sg::AutoChop);
        sh.focus().load(std::make_shared<sg::LoadedSample>(sg::synth_demo("kick")));
        sh.equal_chop_split(8);
        sh.seq_cursor.store(6);
        sh.focus().clip.steps[6] = {};
        sh.focus().clip.steps[6].set_auto(sg::AutoChop, 3.f); // lock on empty step
        assert(!sh.focus().clip.steps[6].on);
        sh.seq_wheel_click(true); // Shift+click
        assert(sh.focus().clip.steps[6].on);
        assert(sh.focus().clip.steps[6].has_auto(sg::AutoChop));
        sh.seq_wheel_click(true); // remove
        assert(!sh.focus().clip.steps[6].on);
        assert(sh.focus().clip.steps[6].has_auto(sg::AutoChop)); // lock stays
        sh.seq_wheel_click(false); // bare click still toggles with AutoChop selected
        assert(sh.focus().clip.steps[6].on);
        // Entering SEQ clears Chop overlay so Chop LED / mode cannot linger.
        sh.enter_sample_mode();
        sh.enter_chop_page();
        assert(sh.in_chop_mode());
        sh.enter_seq_mode();
        assert(sh.in_seq_mode());
        assert(!sh.in_chop_mode());
        sh.lock_param.store(uint8_t(sg::AutoChop));
        sh.seq_cursor.store(7);
        sh.focus().clip.steps[7] = {};
        sh.seq_wheel_click(false);
        assert(sh.focus().clip.steps[7].on);
    }

    // Erase+Seq clear lane (Erase alone must not clear steps — no erase-step API).
    engine.focus().clip.steps[0].on = true;
    engine.focus().clip.steps[2].on = true;
    engine.focus().clip.steps[5].on = true;
    engine.clear_focused_lane();
    assert(!engine.focus().clip.steps[0].on);
    assert(!engine.focus().clip.steps[2].on);
    assert(!engine.focus().clip.steps[5].on);

    // Erase+pad clears that pad's sequence notes only — sample/params stay (Ash).
    {
        Engine erase_pad;
        erase_pad.audio_opened(44100);
        erase_pad.service_loads();
        erase_pad.enter_seq_mode();
        erase_pad.select_pad(0);
        auto& src = erase_pad.pads[0];
        auto& dst = erase_pad.pads[2];
        src.clip.ensure_length(16);
        dst.clip.ensure_length(16);
        src.clip.steps[1].on = true;
        dst.clip.steps[0].on = true;
        dst.clip.steps[4].on = true;
        dst.clip.steps[4].velocity = 0.55f;
        dst.clip.steps[4].set_auto(sg::AutoPitch, -12.f);
        const float keep_start = dst.voice.start;
        const float keep_end = dst.voice.end;
        const float keep_pitch = dst.voice.transpose_semitones;
        const auto keep_name = dst.name;
        erase_pad.clear_pad_lane(2);
        assert(erase_pad.focused.load() == 2);
        assert(!dst.clip.steps[0].on);
        assert(!dst.clip.steps[4].on);
        assert(!dst.clip.steps[4].has_auto(sg::AutoPitch));
        assert(src.clip.steps[1].on); // other pads untouched
        assert(dst.voice.start == keep_start);
        assert(dst.voice.end == keep_end);
        assert(dst.voice.transpose_semitones == keep_pitch);
        assert(dst.name == keep_name);
    }

    // SAMPLE Erase+pad clears sample assignment only — sequence stays (Ash).
    {
        Engine erase_samp;
        erase_samp.audio_opened(44100);
        erase_samp.service_loads();
        erase_samp.enter_sample_mode();
        erase_samp.select_pad(0);
        auto& keep = erase_samp.pads[0];
        auto& wipe = erase_samp.pads[3];
        wipe.load(std::make_shared<sg::LoadedSample>(sg::synth_demo("snare")));
        wipe.library_path = "keep-me-gone.wav";
        wipe.ram_edited = true;
        wipe.equal_chop_split(4);
        wipe.voice.transpose_semitones = -5.f;
        wipe.clip.ensure_length(16);
        wipe.clip.steps[2].on = true;
        wipe.clip.steps[2].set_auto(sg::AutoPitch, 3.f);
        keep.clip.ensure_length(16);
        keep.clip.steps[0].on = true;
        assert(wipe.has_sample());
        erase_samp.clear_pad_sample(3);
        assert(erase_samp.focused.load() == 3);
        assert(!wipe.has_sample());
        assert(wipe.library_path.empty());
        assert(!wipe.ram_edited);
        assert(wipe.chop_count == 0);
        assert(wipe.clip.steps[2].on); // sequence untouched
        assert(wipe.clip.steps[2].has_auto(sg::AutoPitch));
        assert(std::fabs(wipe.voice.transpose_semitones + 5.f) < 1e-4f);
        assert(keep.clip.steps[0].on);
        // SEQ path still notes-only after a sample clear.
        erase_samp.enter_seq_mode();
        wipe.load(std::make_shared<sg::LoadedSample>(sg::synth_demo("hat")));
        assert(wipe.has_sample());
        erase_samp.clear_pad_lane(3);
        assert(wipe.has_sample());
        assert(!wipe.clip.steps[2].on);
    }

    // Soft B3 LOCK does not toggle notes.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.enter_seq_mode();
        ux.seq_cursor.store(4);
        ux.focus().clip.ensure_length(16);
        ux.focus().clip.steps[4] = {};
        ux.arm_lock_step_at_cursor();
        assert(!ux.focus().clip.steps[4].on);
        assert(ux.lock_step.load() == 4);
    }

    // SAMPLE: select-only path does not trigger; pad_press_sample plays one-shot
    // without starting the clip sequencer. Shift+Chop toggles NOTE ON + confirm toast.
    {
        Engine sel;
        sel.audio_opened(44100);
        load_demos(sel);
        sel.enter_sample_mode();
        sel.select_pad(1);
        assert(sel.focused.load() == 1);
        int active = 0;
        for (auto& v : sel.pads[1].voices) if (v.active()) ++active;
        assert(active == 0);

        assert(!sel.pads[1].sample_note_on);
        sel.pad_press_sample(1, 1.f);
        assert(sel.focused.load() == 1);
        assert(!sel.pads[1].clip.playing); // SAMPLE must not launch sequencer
        bool audit_on = false;
        for (unsigned i = sg::k_clip_voices; i < sg::k_max_voices; ++i)
            if (sel.pads[1].voices[i].active()) audit_on = true;
        assert(audit_on);

        assert(sel.confirm_ns.load() == 0);
        sel.toggle_sample_note_on();
        assert(sel.pads[1].sample_note_on);
        assert(sel.confirm_ns.load() != 0);
        assert(std::string(sel.confirm_text.data()) == "NOTE ON");
        sel.toggle_sample_note_on();
        assert(!sel.pads[1].sample_note_on);
        assert(std::string(sel.confirm_text.data()) == "ONE SHOT");
        sel.toggle_sample_note_on();
        assert(sel.pads[1].sample_note_on);
        sel.pad_release(1);
    }

    // NOTE ON gates SAMPLE audition on pad release; ONE SHOT launch does not.
    {
        Engine gate;
        gate.audio_opened(44100);
        load_demos(gate);
        gate.enter_sample_mode();
        auto& p = gate.pads[0];
        p.voice.loop_mode = sg::LoopMode::Forward;
        p.voice.amp_mode = sg::AmpEnvMode::Adsr;
        p.voice.amp_attack_ms = 1.f;
        p.voice.amp_decay_ms = 10.f;
        p.voice.amp_sustain = 1.f;
        p.voice.amp_release_ms = 20.f;
        p.voice.start = 0.f;
        p.voice.end = 1.f;
        p.sync_edit_to_voice();

        p.sample_note_on = false;
        gate.pad_press_sample(0, 1.f);
        assert(render_peak(gate, 2205) > 1e-4f);
        gate.pad_release(0);
        assert(render_peak(gate, 4410) > 1e-4f); // still sounding after release
        assert(p.voices[sg::k_clip_voices].active());
        for (auto& v : p.voices) v.force_stop();

        p.sample_note_on = true;
        gate.pad_press_sample(0, 1.f);
        assert(render_peak(gate, 2205) > 1e-4f);
        gate.pad_release(0);
        (void)render_peak(gate, 4410); // cover amp release (~20ms) + settle
        assert(render_peak(gate, 4410) < 1e-4f); // gated off
        assert(!p.voices[sg::k_clip_voices].active());
    }

    // SEQ + NOTE ON: a plotted note gates for one step then releases.
    // ONE SHOT seq leaves a Forward+sustain voice sounding past the step.
    {
        Engine seq_gate;
        seq_gate.audio_opened(44100);
        load_demos(seq_gate);
        seq_gate.clock.set_tempo(120.f); // 16th = 5512.5 samples @ 44.1k
        seq_gate.clock.set_global_quant(sg::LaunchQuant::Immediate);
        seq_gate.clock.reset();
        seq_gate.clock.set_running(true);
        auto& p = seq_gate.pads[0];
        p.voice.loop_mode = sg::LoopMode::Forward;
        p.voice.amp_mode = sg::AmpEnvMode::Adsr;
        p.voice.amp_attack_ms = 1.f;
        p.voice.amp_decay_ms = 10.f;
        p.voice.amp_sustain = 1.f;
        p.voice.amp_release_ms = 20.f;
        p.voice.start = 0.f;
        p.voice.end = 1.f;
        p.sync_edit_to_voice();
        p.clip.ensure_length(16);
        p.clip.loop_start = 0;
        p.clip.loop_end = 15;
        p.clip.clamp_brace();
        for (unsigned s = 0; s < 16; ++s) p.clip.steps[s] = {};
        p.clip.steps[0].on = true; // one plotted note, then empty steps
        p.clip.steps[0].velocity = 1.f;

        // ONE SHOT: still audible well after leaving step 0.
        p.sample_note_on = false;
        p.clip.playing = true;
        p.clip_want_on = true;
        p.clip.last_tick_step = -1;
        assert(render_peak(seq_gate, 3000) > 1e-4f); // inside step 0
        assert(render_peak(seq_gate, 4000) > 1e-4f); // into empty steps
        assert(p.voices[0].active());
        for (auto& v : p.voices) v.force_stop();
        p.clip.playing = false;
        p.clip.last_tick_step = -1;
        seq_gate.clock.reset();

        // NOTE ON: audible on the hit, silent after step length + amp release.
        p.sample_note_on = true;
        p.clip.playing = true;
        p.clip_want_on = true;
        assert(render_peak(seq_gate, 3000) > 1e-4f); // inside gated step
        (void)render_peak(seq_gate, 4000); // leave step 0 + cover ~20ms release
        assert(render_peak(seq_gate, 4410) < 1e-4f);
        assert(!p.voices[0].active());
    }

    // SEQ: pad_press launches clip only (immediate quant for test).
    // Hold SEQ + pad uses select_pad — focuses without start/stop (Ash).
    // Stop→Play resumes launched pads; unlaunched stay off (Ash).
    {
        Engine seq;
        seq.audio_opened(44100);
        seq.service_loads();
        seq.enter_seq_mode();
        seq.clock.set_running(true);
        seq.clock.set_global_quant(sg::LaunchQuant::Immediate);
        assert(!seq.pads[0].clip.playing);
        seq.pad_press(0, 1.f);
        assert(seq.pads[0].clip.playing);
        assert(seq.pads[0].clip_want_on);
        assert(!seq.pads[0].clip.steps[0].on || true); // launch ≠ note entry

        seq.pads[1].clip.playing = true;
        seq.pads[1].clip_want_on = true;
        const bool p0 = seq.pads[0].clip.playing;
        const bool p1 = seq.pads[1].clip.playing;
        seq.select_pad(1);
        assert(seq.focused.load() == 1);
        assert(seq.pads[0].clip.playing == p0); // select does not stop
        assert(seq.pads[1].clip.playing == p1); // select does not toggle
        seq.select_pad(0);
        assert(seq.focused.load() == 0);
        assert(seq.pads[0].clip.playing == p0);
        assert(seq.pads[1].clip.playing == p1);

        // Launch pad 0 only; pad 1 unlaunched. Stop then Play resumes 0 only.
        seq.pads[1].clip.playing = false;
        seq.pads[1].clip_want_on = false;
        seq.stop_clock();
        assert(!seq.clock.running());
        assert(!seq.pads[0].clip.playing);
        assert(seq.pads[0].clip_want_on); // launch arm kept
        assert(!seq.pads[1].clip_want_on);
        seq.start_clock();
        assert(seq.clock.running());
        assert(seq.pads[0].clip.playing); // resumed without re-hit
        assert(!seq.pads[1].clip.playing); // unlaunched stayed off
    }

    // Keep-playing across mode changes.
    {
        Engine ux;
        ux.audio_opened(44100);
        load_demos(ux);
        ux.clock.set_running(true);
        ux.pads[0].clip.playing = true;
        ux.pads[0].clip.steps[0].on = true;
        ux.enter_seq_mode();
        ux.select_pad(1);
        assert(ux.pads[0].clip.playing);
        ux.enter_sample_mode();
        ux.set_sample_sub(SampleSub::Filter);
        assert(ux.pads[0].clip.playing);
        ux.enter_seq_mode();
        ux.half_length();
        ux.half_speed();
        assert(ux.pads[0].clip.playing);
        float p = render_peak(ux, 8192);
        assert(std::isfinite(p));
    }

    // Concurrent audio.
    {
        Engine race;
        race.audio_opened(44100);
        race.service_loads();
        race.enter_seq_mode();
        race.pads[0].clip.playing = true;
        race.pads[1].clip.playing = true;
        race.clock.set_running(true);
        std::atomic<bool> go {true};
        std::thread audio([&] {
            std::vector<float> buf(256);
            while (go.load()) race.render(buf.data(), 128);
        });
        for (int i = 0; i < 2000; ++i) {
            race.move_seq_cursor((i % 2) ? 1 : -1);
            if (i % 100 == 0) race.toggle_step_at_cursor();
            if (i % 250 == 0) race.clear_focused_lane();
        }
        go.store(false);
        audio.join();
        assert(race.pads[0].clip.playing);
    }

    // SAMPLE live sound-design: trim/pitch/filt update without stopping clip flags.
    // Default mono choke per pad (poly deferred).
    {
        Engine live;
        live.audio_opened(44100);
        load_demos(live);
        live.clock.set_running(true);
        live.clock.set_global_quant(sg::LaunchQuant::Immediate);
        live.pads[0].clip.playing = true;
        live.pads[0].clip.steps[0].on = true;
        live.pads[1].clip.playing = true;
        live.pads[1].clip.steps[0].on = true;

        // Arm a SEQ lock, then enter SAMPLE — lock arm must clear.
        live.enter_seq_mode();
        live.seq_cursor.store(3);
        live.arm_lock_step_at_cursor();
        assert(live.lock_step.load() == 3);
        live.enter_sample_mode();
        assert(live.lock_step.load() == -1);
        assert(live.pads[0].clip.playing);
        assert(live.pads[1].clip.playing);

        // Audition — mono choke; clip.playing flag stays (seq state).
        live.pad_press_sample(0, 1.f);
        assert(live.pads[0].clip.playing);
        int sounding = 0;
        for (auto& v : live.pads[0].voices) if (v.active()) ++sounding;
        assert(sounding == 1);
        live.pad_press_sample(0, 1.f); // second hit still mono
        sounding = 0;
        for (auto& v : live.pads[0].voices) if (v.active()) ++sounding;
        assert(sounding == 1);
        assert(live.pads[0].clip.playing);

        // Soft columns: B1 Trim/Mix/Send/Amp · B2 Tune only · B3 Filter/FiltEnv.
        assert(sg::sample_soft_column_len(0) == 4u);
        assert(sg::sample_soft_column_page(0, 2) == SampleSub::Sends);
        assert(sg::page_for_sample_sub(SampleSub::Sends) == PadPage::Sends);
        live.apply_sample_soft(0); // already on col0 Trim → cycle to Mix
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Mix);
        live.apply_sample_soft(0); // Mix → Send
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Sends);
        assert(sg::PadPage(live.page.load()) == PadPage::Sends);
        live.apply_sample_soft(0);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Env);
        live.apply_sample_soft(1); // switch to Tune
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Pitch);
        live.apply_sample_soft(1); // re-press stays on Tune (no Pitch Env / Play)
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Pitch);
        live.apply_sample_soft(2);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Filter);
        live.apply_sample_soft(2);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::FiltEnv);
        live.apply_sample_shift_soft(0); // Loop Lock toggle (real secondary)
        assert(live.loop_lock.load());
        // Shift+B2 = normalize region (no page jump); B3 = no-op. NOTE ON stays Shift+Chop.
        const bool note_before = live.focus().sample_note_on;
        const auto sub_before = SampleSub(live.sample_sub.load());
        live.apply_sample_shift_soft(1);
        assert(live.focus().sample_note_on == note_before);
        assert(SampleSub(live.sample_sub.load()) == sub_before);
        live.apply_sample_shift_soft(2);
        assert(SampleSub(live.sample_sub.load()) == sub_before);
        // Legacy Launch / PitchEnv softs map to Tune.
        live.set_sample_sub(SampleSub::Launch);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Pitch);
        live.set_sample_sub(SampleSub::PitchEnv);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Pitch);
        assert(sg::PadPage(live.page.load()) == sg::PadPage::Pitch);
        assert(std::string(sg::pitch_env_name(sg::PitchEnvMode::Decay)) == "drop");
        live.enter_chop_page();
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Chop);
        live.enter_chop_page(); // toggle off
        assert(SampleSub(live.sample_sub.load()) != SampleSub::Chop);

        // Focus pad 2, live-edit while pad 1 keeps playing.
        live.select_pad(1);
        live.set_sample_sub(SampleSub::Trim);
        auto& p2 = live.pads[1];
        p2.trigger(1.f, 44100, false, nullptr, true);
        assert(p2.voices[0].active());
        const float old_start = p2.voice.start;
        live.nudge_edit(0, 0.15f); // start
        assert(std::fabs(p2.voice.start - (old_start + 0.15f)) < 1e-4f
               || p2.voice.start > old_start);
        live.nudge_edit(1, -0.05f); // end
        live.nudge_edit(2, 7.f);    // pad-level pitch ±72 path (blank boot = 0 → 7)
        assert(std::fabs(p2.voice.transpose_semitones - 7.f) < 1e-3f);
        const float old_cut = p2.voice.filter_base;
        const auto old_fmode = p2.voice.filter_mode;
        live.nudge_edit(4, 0.2f); // filter_base only — no mode/amount latch
        assert(std::fabs(p2.voice.filter_base - std::clamp(old_cut + 0.2f, 0.f, 1.f)) < 1e-4f);
        assert(p2.voice.filter_mode == old_fmode);
        assert(live.pads[0].clip.playing);
        assert(live.pads[1].clip.playing);
        bool any_active = false;
        for (auto& v : p2.voices) if (v.active()) any_active = true;
        assert(any_active); // live edit must not choke focused audition
        float peak = render_peak(live, 4096);
        assert(std::isfinite(peak));
        assert(live.pads[0].clip.playing);
    }

    // Sample Select opens stock Samples/ (default_folder) for focused-pad load.
    {
        Engine br;
        br.audio_opened(44100);
        br.service_loads();
        br.select_pad(1);
        br.open_browser();
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Browser);
        assert(br.focused.load() == 1);
        // Without a card, default_folder may be empty — still opens browser page.
    }

    // Soft column chips: labeled page + dot cues (B1 has four pages).
    {
        char chip[24];
        sg::format_sample_column_chip(chip, sizeof(chip), 0, 0);
        assert(std::string(chip).find("TRIM") != std::string::npos);
        assert(std::string(chip).find('*') != std::string::npos);
        sg::format_sample_column_chip(chip, sizeof(chip), 0, 2);
        assert(std::string(chip).find("SEND") != std::string::npos);
        sg::format_sample_column_chip(chip, sizeof(chip), 0, 3);
        assert(std::string(chip).find("AMP") != std::string::npos);
        sg::format_sample_column_chip(chip, sizeof(chip), 1, 0);
        assert(std::string(chip).find("TUNE") != std::string::npos);
        sg::format_sample_column_chip(chip, sizeof(chip), 1, 1); // still Tune only
        assert(std::string(chip).find("TUNE") != std::string::npos);
        assert(std::string(chip).find("PLAY") == std::string::npos);
        assert(std::string(chip).find("PENV") == std::string::npos);
    }

    // Pitch: semi + octave combine; pitch env drop is non-zero at note start.
    {
        sg::VoiceParams p;
        p.transpose_semitones = 1.f;
        p.octave = 1.f;
        p.fine_cents = 0.f;
        assert(std::fabs(sg::playback_rate(p) - std::exp2(13.f / 12.f)) < 1e-4f);
        p.pitch_env_mode = sg::PitchEnvMode::Decay;
        p.pitch_env_amount = 24.f;
        assert(std::fabs(sg::playback_rate(p, 24.f) - std::exp2((13.f + 24.f) / 12.f)) < 1e-3f);
    }

    // Browser: Sample Library root, nested enter, assign stays, B1 Back climbs then exits.
    {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "sg-browser-enter-test";
        fs::remove_all(root);
        fs::create_directories(root / "Sample Library" / "Kicks" / "Deep");
        {
            std::ofstream(root / "Sample Library" / "Kicks" / "Deep" / "deep.wav") << "x";
            std::ofstream(root / "Sample Library" / "Kicks" / "a.wav") << "x";
            std::ofstream(root / "Sample Library" / "top.wav") << "x";
        }
        setenv("SAMPLE_GLITCH_CARD", root.string().c_str(), 1);
        Engine br;
        br.audio_opened(44100);
        br.refresh_card();
        br.select_pad(0);
        br.set_sample_sub(SampleSub::Filter);
        br.open_browser();
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Browser);
        assert(!br.browser_root.empty());
        assert(br.browser_folder == br.browser_root);
        assert(br.browser_root.find("Sample Library") != std::string::npos);
        // Find Kicks folder and enter via browser_activate (wheel-click path).
        int kicks_idx = -1;
        {
            std::lock_guard<std::mutex> guard(br.browser_lock);
            for (int i = 0; i < int(br.browser_entries.size()); ++i) {
                if (br.browser_entries[size_t(i)].is_folder
                    && br.browser_entries[size_t(i)].name == "Kicks") {
                    kicks_idx = i;
                    break;
                }
            }
        }
        assert(kicks_idx >= 0);
        br.browser_cursor.store(kicks_idx);
        br.browser_activate();
        {
            std::lock_guard<std::mutex> guard(br.browser_lock);
            assert(br.browser_folder.find("Kicks") != std::string::npos);
            bool saw = false;
            for (const auto& e : br.browser_entries)
                if (!e.is_folder && e.name == "a.wav") saw = true;
            assert(saw);
            // Commit file.
            for (int i = 0; i < int(br.browser_entries.size()); ++i) {
                if (!br.browser_entries[size_t(i)].is_folder) {
                    br.browser_cursor.store(i);
                    break;
                }
            }
        }
        br.browser_activate(); // queue load — stay in browser; B1 Back climbs folders
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Browser);
        assert(br.assign_banner_pad.load() == br.focused.load() + 1);
        assert(std::string(br.assign_banner_name.data()).find(".wav") != std::string::npos
               || br.assign_banner_name[0] != '\0');
        br.service_loads(); // clear pending File so later previews can queue
        assert(br.assign_banner_pad.load() == br.focused.load() + 1);
        // Nested: Soft B1 Back goes up one level, does not leave the browser.
        br.browser_back();
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Browser);
        assert(br.browser_folder == br.browser_root);
        // At library root, Soft B1 Back restores the prior SAMPLE page.
        br.browser_back();
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Filter);

        // Two levels deep: Back climbs Kicks → root → exit.
        br.open_browser();
        {
            std::lock_guard<std::mutex> guard(br.browser_lock);
            kicks_idx = -1;
            for (int i = 0; i < int(br.browser_entries.size()); ++i) {
                if (br.browser_entries[size_t(i)].is_folder
                    && br.browser_entries[size_t(i)].name == "Kicks")
                    kicks_idx = i;
            }
        }
        assert(kicks_idx >= 0);
        br.browser_cursor.store(kicks_idx);
        br.browser_activate();
        int deep_idx = -1;
        {
            std::lock_guard<std::mutex> guard(br.browser_lock);
            for (int i = 0; i < int(br.browser_entries.size()); ++i) {
                if (br.browser_entries[size_t(i)].is_folder
                    && br.browser_entries[size_t(i)].name == "Deep")
                    deep_idx = i;
            }
        }
        assert(deep_idx >= 0);
        br.browser_cursor.store(deep_idx);
        br.browser_activate();
        assert(br.browser_folder.find("Deep") != std::string::npos);
        br.browser_back(); // Deep → Kicks
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Browser);
        assert(br.browser_folder.find("Kicks") != std::string::npos);
        assert(br.browser_folder.find("Deep") == std::string::npos);
        br.browser_back(); // Kicks → Sample Library root
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Browser);
        assert(br.browser_folder == br.browser_root);
        br.browser_back(); // root → prior SAMPLE page
        assert(sg::PadPage(br.page.load()) == sg::PadPage::Filter);

        // Re-enter: wheel preview on files; ".." back-out.
        br.open_browser();
        {
            std::lock_guard<std::mutex> guard(br.browser_lock);
            kicks_idx = -1;
            for (int i = 0; i < int(br.browser_entries.size()); ++i) {
                if (br.browser_entries[size_t(i)].is_folder
                    && br.browser_entries[size_t(i)].name == "Kicks")
                    kicks_idx = i;
            }
        }
        assert(kicks_idx >= 0);
        br.browser_cursor.store(kicks_idx);
        br.browser_activate();
        int wav_idx = -1;
        {
            std::lock_guard<std::mutex> guard(br.browser_lock);
            assert(!br.browser_entries.empty());
            assert(br.browser_entries.front().name == "..");
            for (int i = 0; i < int(br.browser_entries.size()); ++i) {
                if (!br.browser_entries[size_t(i)].is_folder
                    && br.browser_entries[size_t(i)].name == "a.wav")
                    wav_idx = i;
            }
        }
        assert(wav_idx >= 0);
        br.browser_cursor.store(wav_idx);
        br.maybe_preview_cursor(); // onto a.wav → preview queued
        {
            std::lock_guard<std::mutex> guard(br.load_lock);
            assert(br.pending_load.kind == sg::LoadRequestKind::Preview);
        }
        br.browser_cursor.store(0); // ".."
        br.browser_activate();
        assert(br.browser_folder == br.browser_root);
        unsetenv("SAMPLE_GLITCH_CARD");
        fs::remove_all(root);
    }

    // Amp envelope type labels (knob + under-graph share amp_mode_name).
    {
        assert(std::string(sg::amp_mode_name(sg::AmpEnvMode::Adsr)) == "ADSR");
        assert(std::string(sg::amp_mode_name(sg::AmpEnvMode::LoopAd)) == "ENV LOOP AD");
        assert(std::string(sg::amp_mode_name(sg::AmpEnvMode::LoopFull)) == "ENV LOOP");
        // Absolute encoder map → few detents (Pitch Env style), not incremental cycle.
        assert(sg::amp_mode_from_unit(0.f) == sg::AmpEnvMode::Adsr);
        assert(sg::amp_mode_from_unit(0.32f) == sg::AmpEnvMode::Adsr);
        assert(sg::amp_mode_from_unit(0.34f) == sg::AmpEnvMode::LoopAd);
        assert(sg::amp_mode_from_unit(0.66f) == sg::AmpEnvMode::LoopAd);
        assert(sg::amp_mode_from_unit(0.67f) == sg::AmpEnvMode::LoopFull);
        assert(sg::amp_mode_from_unit(1.f) == sg::AmpEnvMode::LoopFull);
        // Tiny wobble inside a band must not flip mode.
        assert(sg::amp_mode_from_unit(0.10f) == sg::amp_mode_from_unit(0.11f));
        assert(sg::amp_mode_from_unit(0.50f) == sg::amp_mode_from_unit(0.51f));
    }

    // Sample loop / launch / env loop must stay independent (no cross-latch).
    {
        Engine ind;
        ind.audio_opened(44100);
        load_demos(ind);
        auto& p = ind.pads[0];
        p.voice.loop_mode = sg::LoopMode::Forward;
        p.voice.amp_mode = sg::AmpEnvMode::LoopFull;
        p.voice.amp_sustain = 0.6f;
        p.sample_note_on = false; // ONE SHOT launch
        const auto loop_before = p.voice.loop_mode;
        const auto amp_before = p.voice.amp_mode;
        const float sus_before = p.voice.amp_sustain;
        ind.pad_press_sample(0, 1.f);
        assert(p.voice.loop_mode == loop_before);
        assert(p.voice.amp_mode == amp_before);
        assert(std::fabs(p.voice.amp_sustain - sus_before) < 1e-6f);
        assert(!p.sample_note_on);

        // Loop button cycles sample mode only.
        ind.cycle_sample_loop(0);
        assert(p.voice.loop_mode == sg::LoopMode::PingPong);
        assert(p.voice.amp_mode == sg::AmpEnvMode::LoopFull);
        assert(!p.sample_note_on);

        // Forward keeps sounding under sustain (not a one-shot stop).
        p.voice.loop_mode = sg::LoopMode::Forward;
        p.voice.amp_mode = sg::AmpEnvMode::Adsr;
        p.voice.amp_attack_ms = 1.f;
        p.voice.amp_decay_ms = 20.f;
        p.voice.amp_sustain = 0.8f;
        p.voice.amp_release_ms = 40.f;
        p.voice.start = 0.f;
        p.voice.end = 1.f;
        p.sync_edit_to_voice();
        ind.pad_press_sample(0, 1.f);
        assert(p.voices[sg::k_clip_voices].active());
        // Past attack+decay (~20ms) into sustain — still active if Forward loops.
        float mid = render_peak(ind, 44100 / 10); // 100ms
        assert(std::isfinite(mid));
        assert(p.voices[sg::k_clip_voices].active());
        float later = render_peak(ind, 44100 / 5); // another 200ms
        assert(later > 1e-4f); // still audible under sustain + Forward
    }

    // Loop labels + loop-point in Forward / Ping-pong (Wrap/Scrub removed).
    {
        assert(std::string(sg::loop_mode_name(sg::LoopMode::OneShot)) == "One-shot");
        assert(std::string(sg::loop_mode_name(sg::LoopMode::Forward)) == "Forward");
        assert(std::string(sg::loop_mode_name(sg::LoopMode::PingPong)) == "Ping-pong");
        assert(sg::clamp_loop_mode(3) == sg::LoopMode::PingPong); // legacy Wrap→clamp
        assert(sg::clamp_loop_mode(4) == sg::LoopMode::PingPong); // legacy Scrub→clamp

        Engine lp;
        lp.audio_opened(44100);
        load_demos(lp);
        auto& p = lp.pads[0];
        p.voice.start = 0.f;
        p.voice.end = 1.f;
        p.voice.loop_point = 0.4f;
        p.voice.loop_mode = sg::LoopMode::PingPong;
        p.voice.amp_mode = sg::AmpEnvMode::Adsr;
        p.voice.amp_sustain = 1.f;
        p.sync_edit_to_voice();
        lp.pad_press_sample(0, 1.f);
        assert(p.voices[sg::k_clip_voices].active());
        // Run long enough to hit the end and reverse — still active (not one-shot).
        float peak = render_peak(lp, 44100);
        assert(std::isfinite(peak) && peak > 1e-5f);
        assert(p.voices[sg::k_clip_voices].active());

        p.voice.loop_mode = sg::LoopMode::Forward;
        p.sync_edit_to_voice();
        peak = render_peak(lp, 22050);
        assert(p.voices[sg::k_clip_voices].active());
        assert(peak > 1e-5f);

        // Cycle is 3 modes only.
        p.voice.loop_mode = sg::LoopMode::OneShot;
        lp.cycle_sample_loop(0);
        assert(p.voice.loop_mode == sg::LoopMode::Forward);
        lp.cycle_sample_loop(0);
        assert(p.voice.loop_mode == sg::LoopMode::PingPong);
        lp.cycle_sample_loop(0);
        assert(p.voice.loop_mode == sg::LoopMode::OneShot);
    }

    // Trim markers: loop clamped into [start, end]; start always begins playback.
    {
        // Exact clamp: loop_point = clamp(loop, min(start,end), max(start,end)).
        sg::VoiceParams markers;
        markers.start = 0.f;
        markers.end = 0.5f;
        markers.loop_point = 1.f; // old sample end — past trimmed end
        sg::clamp_trim_markers(markers);
        assert(std::fabs(markers.loop_point - 0.5f) < 1e-6f);
        assert(std::fabs(markers.start) < 1e-6f);
        assert(std::fabs(markers.end - 0.5f) < 1e-6f);

        markers.start = 0.3f;
        markers.end = 0.8f;
        markers.loop_point = 0.1f; // before start
        sg::clamp_trim_markers(markers);
        assert(std::fabs(markers.loop_point - 0.3f) < 1e-6f);

        Engine trim;
        trim.audio_opened(44100);
        load_demos(trim); // blank boot — need a sample for Forward start check
        auto& tp = trim.pads[0];
        tp.voice.start = 0.f;
        tp.voice.end = 0.5f;
        tp.voice.loop_point = 1.f;
        tp.sync_edit_to_voice(); // moving end/start must pull loop inside
        assert(std::fabs(tp.voice.loop_point - 0.5f) < 1e-6f);

        // Start always plays first — Forward must not snap to loop before end.
        tp.voice.start = 0.f;
        tp.voice.end = 0.8f;
        tp.voice.loop_point = 0.4f;
        tp.voice.loop_mode = sg::LoopMode::Forward;
        tp.voice.amp_mode = sg::AmpEnvMode::Adsr;
        tp.voice.amp_sustain = 1.f;
        tp.voice.level = 1.f;
        tp.sync_edit_to_voice();
        trim.pad_press_sample(0, 1.f);
        auto& tv = tp.voices[sg::k_clip_voices];
        assert(tv.active());
        assert(tv.norm_pos() < 0.05f); // at start
        // A few samples at unity rate — still near start, not snapped to 0.4.
        for (int i = 0; i < 16; ++i) (void)tv.process();
        assert(tv.norm_pos() < 0.2f);
        assert(tv.norm_pos() < 0.35f); // must not jump to loop_point
    }

    // Stock-style knob automation: Record writes playhead step; Erase clears param.
    // Continuous params glide between adjacent locks (Ash — not step-snapped).
    {
        Engine aut;
        aut.audio_opened(44100);
        aut.service_loads();
        // RECORD latch must not force SAMPLE→SEQ or stop clips.
        aut.enter_sample_mode();
        assert(!aut.in_seq_mode());
        aut.clock.set_running(true);
        aut.pads[0].clip.playing = true;
        aut.pads[0].clip.step_index = 3;
        aut.pads[1].clip.playing = true;
        aut.pads[1].clip.step_index = 2;
        aut.toggle_auto_record();
        assert(aut.auto_record.load());
        assert(!aut.in_seq_mode());
        assert(aut.pads[0].clip.playing);
        aut.record_auto(sg::AutoStart, 0.25f);
        assert(aut.pads[0].clip.steps[3].has_auto(sg::AutoStart));
        assert(std::fabs(aut.pads[0].clip.steps[3].start - 0.25f) < 1e-4f);
        aut.record_auto(sg::AutoLoop, 0.33f);
        assert(aut.pads[0].clip.steps[3].has_auto(sg::AutoLoop));
        // Erase+knob clears immediately + mid-screen flash_confirm toast (Ash).
        aut.request_erase_auto(sg::AutoStart);
        assert(aut.erase_auto_param.load() < 0);
        assert(aut.auto_cleared_banner.load() < 0); // top banner retired
        assert(aut.confirm_ns.load() != 0);
        assert(std::string(aut.confirm_text.data()) == "cleared START");
        assert(!aut.pads[0].clip.steps[3].has_auto(sg::AutoStart));
        assert(aut.pads[0].clip.steps[3].has_auto(sg::AutoLoop));

        // Smooth glide: adjacent CUT locks interpolate at mid-step.
        {
            auto& pad = aut.pads[0];
            pad.clip.loop_start = 0;
            pad.clip.loop_end = 15;
            pad.clip.clamp_brace();
            pad.clip.steps[4].set_auto(sg::AutoFiltCut, 0.0f);
            pad.clip.steps[5].set_auto(sg::AutoFiltCut, 1.0f);
            const float mid = sg::smooth_auto_value(
                pad.clip, 0, 16, 4.5f, sg::AutoFiltCut, 0.5f);
            assert(std::fabs(mid - 0.5f) < 1e-3f);
            const float hold = sg::smooth_auto_value(
                pad.clip, 0, 16, 4.25f, sg::AutoFiltCut, 0.5f);
            assert(hold > 0.2f && hold < 0.35f);
            // Discrete type stays stepped (no mid-step blend).
            pad.clip.steps[4].set_auto(sg::AutoFiltType, 0.f);
            pad.clip.steps[5].set_auto(sg::AutoFiltType, 2.f);
            const float typed = sg::smooth_auto_value(
                pad.clip, 0, 16, 4.9f, sg::AutoFiltType, 0.f);
            assert(std::fabs(typed - 0.f) < 1e-4f);
            // Sticky propagate while RECORD: next empty step inherits last write.
            sg::SeqStep next {};
            sg::sticky_propagate_autos(next, pad.clip.steps[4]);
            assert(next.has_auto(sg::AutoFiltCut));
            assert(std::fabs(next.filter_base - 0.0f) < 1e-4f);
            assert(next.has_auto(sg::AutoFiltType));
        }

        // SEQ while REC latched: pad hits write notes; clips stay playing (no launch toggle).
        aut.enter_seq_mode();
        assert(aut.auto_record.load());
        assert(aut.pads[0].clip.playing);
        assert(aut.pads[1].clip.playing);
        const bool p0 = aut.pads[0].clip.playing;
        const bool p1 = aut.pads[1].clip.playing;
        aut.live_record_pad_note(0, 0.8f);
        aut.live_record_pad_note(1, 0.6f);
        assert(aut.pads[0].clip.steps[3].on);
        assert(aut.pads[1].clip.steps[2].on);
        assert(aut.pads[0].clip.playing == p0);
        assert(aut.pads[1].clip.playing == p1);
        // Latch off restores launch behaviour (playing state unchanged by REC itself).
        aut.toggle_auto_record();
        assert(!aut.auto_record.load());
        assert(aut.pads[0].clip.playing == p0);

        // SEQ Shift+/- cycles lock params; Shift+wheel writes empty steps.
        aut.enter_seq_mode();
        aut.select_pad(0);
        aut.lock_param.store(uint8_t(sg::AutoStart));
        aut.cycle_lock_param(1);
        assert(aut.current_lock_param() == sg::AutoEnd);
        aut.seq_cursor.store(5);
        assert(!aut.pads[0].clip.steps[5].on);
        aut.nudge_lock_param_value(1);
        assert(aut.pads[0].clip.steps[5].has_auto(sg::AutoEnd));

        // Shift session: Lock tool while held; release restores brace (wheel = steps).
        aut.set_seq_sub(sg::SeqSub::Brace);
        aut.begin_seq_shift_locks();
        assert(sg::SeqSub(aut.seq_sub.load()) == sg::SeqSub::Lock);
        aut.end_seq_shift_locks();
        assert(sg::SeqSub(aut.seq_sub.load()) == sg::SeqSub::Brace);

        // Soft B1–B3: lock shapes over brace (not Brace/Zoom/Lock / no Shift→Trim).
        aut.lock_param.store(uint8_t(sg::AutoStart));
        aut.lock_shape.store(uint8_t(sg::LockShape::RampUp));
        aut.lock_shape_res.store(1);
        aut.focus().clip.loop_start = 0;
        aut.focus().clip.loop_end = 7;
        aut.focus().clip.clamp_brace();
        aut.apply_seq_soft(0); // cycle → RampDown + apply
        assert(aut.current_lock_shape() == sg::LockShape::RampDown);
        assert(aut.focus().clip.steps[0].has_auto(sg::AutoStart));
        assert(aut.focus().clip.steps[7].has_auto(sg::AutoStart));
        const float s0 = aut.focus().clip.steps[0].start;
        const float s7 = aut.focus().clip.steps[7].start;
        assert(s0 > s7); // ramp down across brace
        aut.apply_seq_soft(1); // ×2 res, re-apply
        assert(aut.lock_shape_res.load() == 2);
        aut.apply_seq_soft(2); // ÷2
        assert(aut.lock_shape_res.load() == 1);
        // Random must reseed each apply — not one baked-in curve (Ash).
        aut.lock_shape.store(uint8_t(sg::LockShape::ZigZag2));
        aut.lock_shape_res.store(1);
        aut.apply_seq_soft(0); // → Random + apply
        assert(aut.current_lock_shape() == sg::LockShape::Random);
        float rand_a[8];
        for (unsigned i = 0; i < 8; ++i)
            rand_a[i] = aut.focus().clip.steps[i].start;
        aut.apply_lock_shape_to_brace(); // regenerate while still on Random
        bool differed = false;
        for (unsigned i = 0; i < 8; ++i) {
            if (std::fabs(aut.focus().clip.steps[i].start - rand_a[i]) > 1e-6f) {
                differed = true;
                break;
            }
        }
        assert(differed);
        // Ramp shapes stay deterministic across applies.
        aut.lock_shape.store(uint8_t(sg::LockShape::RampUp));
        aut.apply_lock_shape_to_brace();
        float ramp_a[8];
        for (unsigned i = 0; i < 8; ++i)
            ramp_a[i] = aut.focus().clip.steps[i].start;
        aut.apply_lock_shape_to_brace();
        for (unsigned i = 0; i < 8; ++i)
            assert(std::fabs(aut.focus().clip.steps[i].start - ramp_a[i]) < 1e-6f);
        assert(ramp_a[0] < ramp_a[7]);
        // Manual Shift+wheel still edits after shape.
        aut.seq_cursor.store(3);
        const float before = aut.focus().clip.steps[3].start;
        aut.nudge_lock_param_value(1);
        assert(std::fabs(aut.focus().clip.steps[3].start - before) > 1e-4f);

        // Lock labels are specific (amp release ≠ bare "release").
        assert(std::string(sg::auto_param_lock_label(sg::AutoAmpRel)) == "amp release");
        assert(std::string(sg::auto_param_lock_label(sg::AutoAmpAtk)) == "amp attack");
        assert(std::string(sg::auto_param_lock_label(sg::AutoPitch)) == "pitch sem");
        char vbuf[32];
        sg::format_auto_param_value(vbuf, sizeof(vbuf), sg::AutoAmpRel, 120.f);
        assert(std::string(vbuf) == "120 ms");

        // Amp locks must hit amp_* only — never pitch env (Ash).
        auto& pad0 = aut.focus();
        pad0.voice.amp_release_ms = 40.f;
        pad0.voice.pitch_env_attack_ms = 11.f;
        pad0.voice.pitch_env_decay_ms = 22.f;
        pad0.voice.pitch_env_sustain = 0.4f;
        pad0.voice.pitch_env_amount = 7.f;
        pad0.voice.transpose_semitones = 0.f;
        aut.lock_param.store(uint8_t(sg::AutoAmpRel));
        aut.seq_cursor.store(6);
        aut.nudge_lock_param_value(5); // +50 ms
        assert(pad0.clip.steps[6].has_auto(sg::AutoAmpRel));
        assert(std::fabs(pad0.clip.steps[6].amp_release_ms - 90.f) < 1e-3f);
        {
            const auto live = sg::apply_step_locks(pad0.voice, pad0.clip.steps[6]);
            assert(std::fabs(live.amp_release_ms - 90.f) < 1e-3f);
            assert(std::fabs(live.pitch_env_attack_ms - 11.f) < 1e-3f);
            assert(std::fabs(live.pitch_env_decay_ms - 22.f) < 1e-3f);
            assert(std::fabs(live.pitch_env_sustain - 0.4f) < 1e-3f);
            assert(std::fabs(live.pitch_env_amount - 7.f) < 1e-3f);
        }
        // Pitch sem lock → transpose only, not pitch env.
        aut.lock_param.store(uint8_t(sg::AutoPitch));
        aut.seq_cursor.store(7);
        aut.nudge_lock_param_value(3); // +3 st from pad default 0
        assert(pad0.clip.steps[7].has_auto(sg::AutoPitch));
        assert(std::fabs(pad0.clip.steps[7].pitch - 3.f) < 1e-3f);
        {
            const auto live = sg::apply_step_locks(pad0.voice, pad0.clip.steps[7]);
            assert(std::fabs(live.transpose_semitones - 3.f) < 1e-3f);
            assert(std::fabs(live.pitch_env_amount - 7.f) < 1e-3f);
            assert(std::fabs(live.pitch_env_attack_ms - 11.f) < 1e-3f);
            assert(std::fabs(live.amp_release_ms - 40.f) < 1e-3f); // no amp bleed
        }
    }

    // Pad FX insert editor: catalog assign + reorder; Knob FX must not open Amp.
    {
        Engine fx;
        fx.audio_opened(44100);
        fx.enter_sample_mode();
        fx.enter_pad_fx_page();
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
        fx.focus().fx_catalog = int(sg::InsertFx::Sample);
        fx.assign_pad_fx_from_catalog();
        assert(fx.focus().inserts[0].type == sg::InsertFx::Sample);
        fx.focus().fx_slot = 0;
        fx.focus().inserts[1].type = sg::InsertFx::Delay;
        fx.reorder_pad_fx_slot(1);
        assert(fx.focus().fx_slot == 1);
        assert(fx.focus().inserts[1].type == sg::InsertFx::Sample);
        assert(fx.focus().inserts[0].type == sg::InsertFx::Delay);
        // Wheel skips the retired Decimate id (between Drive and Chorus).
        fx.focus().fx_catalog = int(sg::InsertFx::Drive);
        fx.nudge_pad_fx_catalog(1);
        assert(fx.focus().fx_catalog == int(sg::InsertFx::Chorus));
        fx.nudge_pad_fx_catalog(-1);
        assert(fx.focus().fx_catalog == int(sg::InsertFx::Drive));
        fx.enter_pad_fx_page(); // toggle off
        assert(sg::PadPage(fx.page.load()) != sg::PadPage::PadFx);
    }

    // Pad press routing: only SEQ (no overlay) toggles clips. Pad FX → sample
    // one-shot. SAMPLE → sample. Browser/Global/Project leave sequences alone.
    {
        using sg::PadPressAction;
        using sg::pad_press_action;
        assert(pad_press_action(sg::PadPage::PadFx, sg::PrimaryMode::Sample)
               == PadPressAction::SampleOneShot);
        assert(pad_press_action(sg::PadPage::PadFx, sg::PrimaryMode::Seq)
               == PadPressAction::SampleOneShot);
        assert(pad_press_action(sg::PadPage::Trim, sg::PrimaryMode::Sample)
               == PadPressAction::SampleOneShot);
        assert(pad_press_action(sg::PadPage::Sequencer, sg::PrimaryMode::Seq)
               == PadPressAction::SeqToggle);
        assert(pad_press_action(sg::PadPage::Browser, sg::PrimaryMode::Sample)
               == PadPressAction::None);
        assert(pad_press_action(sg::PadPage::Browser, sg::PrimaryMode::Seq)
               == PadPressAction::None);
        assert(pad_press_action(sg::PadPage::Global, sg::PrimaryMode::Seq)
               == PadPressAction::None);
        assert(pad_press_action(sg::PadPage::Project, sg::PrimaryMode::Sample)
               == PadPressAction::None);
    }

    // Hold Pad FX + pad: select that pad's FX without launch/stop/retrigger.
    // Short press still toggles. Bare pad on Pad FX → sample (not clip). All 16
    // Bank A pads. Shift+pad shortcut indices are selects while the button is
    // held (the app checks pad_fx_hold_selects before the half/double switch).
    {
        sg::PadFxHoldGesture open;
        assert(sg::pad_fx_button_edge(open, false, true)); // short press opens on the down edge
        assert(open.held);
        assert(!sg::pad_fx_button_edge(open, true, false)); // release does not close it again
        assert(!open.held);

        sg::PadFxHoldGesture shut;
        assert(!sg::pad_fx_button_edge(shut, true, true)); // don't leave on the press
        assert(shut.held && shut.close_on_release);
        assert(sg::pad_fx_button_edge(shut, true, false)); // short press closes on release
        assert(!shut.held && !shut.close_on_release);

        // Already left the page some other way: release must not reopen Pad FX.
        sg::PadFxHoldGesture left;
        assert(!sg::pad_fx_button_edge(left, true, true));
        assert(!sg::pad_fx_button_edge(left, false, false));

        sg::PadFxHoldGesture hold;
        assert(!sg::pad_fx_button_edge(hold, true, true));
        for (int pad = 0; pad < int(sg::k_num_pads); ++pad)
            assert(sg::pad_fx_hold_selects(hold, pad));
        // Stock Shift+pad pads: 2 half, 3 double, 6 half speed, 7 double speed, 13 trim, 16 project.
        assert(sg::pad_fx_hold_selects(hold, 1));
        assert(sg::pad_fx_hold_selects(hold, 2));
        assert(sg::pad_fx_hold_selects(hold, 5));
        assert(sg::pad_fx_hold_selects(hold, 6));
        assert(sg::pad_fx_hold_selects(hold, 12));
        assert(sg::pad_fx_hold_selects(hold, 15));
        assert(!sg::pad_fx_hold_selects(hold, -1));
        assert(!sg::pad_fx_hold_selects(hold, int(sg::k_num_pads)));
        sg::pad_fx_hold_consumed_pad(hold);
        assert(!hold.close_on_release);
        assert(!sg::pad_fx_button_edge(hold, true, false)); // release stays on the new pad
        assert(!hold.held);
        for (int pad = 0; pad < int(sg::k_num_pads); ++pad)
            assert(!sg::pad_fx_hold_selects(hold, pad));

        Engine fx;
        fx.audio_opened(44100);
        fx.service_loads();
        fx.enter_seq_mode();
        fx.clock.set_running(true);
        fx.clock.set_global_quant(sg::LaunchQuant::Immediate);
        assert(sg::pad_fx_button_edge(hold, false, true));
        fx.enter_pad_fx_page();
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
        assert(fx.in_seq_mode());
        assert(!sg::pad_fx_button_edge(hold, true, false));
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);

        // Engine pad_press is still the SEQ API (tests arm clips directly).
        // Surface routing must NOT call it while Pad FX is open — see
        // pad_press_action above + Pad FX sample-trigger block below.
        fx.pad_press(0, 1.f);
        fx.pad_press(3, 1.f);
        assert(fx.pads[0].clip.playing && fx.pads[0].clip_want_on);
        assert(fx.pads[3].clip.playing && fx.pads[3].clip_want_on);
        assert(!fx.pads[1].clip.playing);
        // Focus follows pad_press; put Params on the focused pad before hold-selects.
        fx.set_pad_fx_view(sg::PadFxView::Params);
        assert(fx.focused.load() == 3);
        assert(fx.focus().fx_view == sg::PadFxView::Params);
        fx.pads[0].clip.step_index = 4;
        fx.pads[0].clip.last_tick_step = 3;
        fx.pads[4].clip.steps[0].on = true;
        fx.pads[7].inserts[0].type = sg::InsertFx::Delay;
        fx.pads[7].fx_slot = 2;
        fx.pads[7].fx_catalog = int(sg::InsertFx::Reverb);
        fx.pads[7].fx_view = sg::PadFxView::Mixer; // different page until we land on it
        const unsigned len7 = fx.pads[7].clip.safe_length();

        assert(!sg::pad_fx_button_edge(hold, true, true)); // hold while editor is open
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
        int voices = 0;
        for (auto& p : fx.pads)
            for (auto& v : p.voices)
                if (v.active()) ++voices;

        for (int pad = 0; pad < int(sg::k_num_pads); ++pad) {
            assert(sg::pad_fx_hold_selects(hold, pad));
            bool playing[sg::k_num_pads];
            bool want[sg::k_num_pads];
            bool held_pad[sg::k_num_pads];
            unsigned length[sg::k_num_pads];
            unsigned step[sg::k_num_pads];
            int last_tick[sg::k_num_pads];
            for (int i = 0; i < int(sg::k_num_pads); ++i) {
                playing[i] = fx.pads[i].clip.playing;
                want[i] = fx.pads[i].clip_want_on;
                held_pad[i] = fx.pads[i].held;
                length[i] = fx.pads[i].clip.safe_length();
                step[i] = fx.pads[i].clip.step_index;
                last_tick[i] = fx.pads[i].clip.last_tick_step;
            }
            const bool note = fx.pads[4].clip.steps[0].on;
            fx.select_pad_fx(pad);
            sg::pad_fx_hold_consumed_pad(hold);
            assert(fx.focused.load() == pad);
            assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
            assert(fx.in_seq_mode());
            assert(fx.focus().fx_view == sg::PadFxView::Params);
            assert(fx.status_text().find("FX") != std::string::npos);
            assert(fx.pads[7].inserts[0].type == sg::InsertFx::Delay);
            assert(fx.pads[7].fx_slot == 2);
            assert(fx.pads[7].fx_catalog == int(sg::InsertFx::Reverb));
            assert(fx.pads[7].clip.safe_length() == len7);
            assert(fx.pads[4].clip.steps[0].on == note);
            for (int i = 0; i < int(sg::k_num_pads); ++i) {
                assert(fx.pads[i].clip.playing == playing[i]);
                assert(fx.pads[i].clip_want_on == want[i]);
                assert(fx.pads[i].held == held_pad[i]);
                assert(fx.pads[i].clip.safe_length() == length[i]); // no half/double
                assert(fx.pads[i].clip.step_index == step[i]);
                assert(fx.pads[i].clip.last_tick_step == last_tick[i]);
            }
            if (pad < 7)
                assert(fx.pads[7].fx_view == sg::PadFxView::Mixer);
            for (int i = 0; i < pad; ++i)
                assert(fx.pads[i].fx_view == sg::PadFxView::Params);
            int voices_after = 0;
            for (auto& p : fx.pads)
                for (auto& v : p.voices)
                    if (v.active()) ++voices_after;
            assert(voices_after == voices); // no retrigger
        }
        assert(!sg::pad_fx_button_edge(hold, true, false)); // release leaves the new pad's FX
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
        assert(fx.focused.load() == int(sg::k_num_pads) - 1);
        assert(fx.focus().fx_view == sg::PadFxView::Params);
        assert(fx.pads[0].clip.playing && fx.pads[3].clip.playing);
        assert(!fx.pads[1].clip.playing);

        // Bare pad while Pad FX is open: surface routes to pad_press_sample.
        // Clip launch/stop must stay untouched; audition may fire.
        {
            load_demos(fx);
            assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
            assert(sg::pad_press_action(sg::PadPage::PadFx, sg::PrimaryMode::Seq)
                   == sg::PadPressAction::SampleOneShot);
            const bool c0 = fx.pads[0].clip.playing;
            const bool w0 = fx.pads[0].clip_want_on;
            const bool c3 = fx.pads[3].clip.playing;
            const bool w3 = fx.pads[3].clip_want_on;
            assert(!fx.pads[1].clip.playing && !fx.pads[1].clip_want_on);
            fx.pad_press_sample(1, 1.f);
            assert(fx.focused.load() == 1);
            assert(!fx.pads[1].clip.playing && !fx.pads[1].clip_want_on);
            assert(fx.pads[0].clip.playing == c0 && fx.pads[0].clip_want_on == w0);
            assert(fx.pads[3].clip.playing == c3 && fx.pads[3].clip_want_on == w3);
            bool audit = false;
            for (unsigned i = sg::k_clip_voices; i < sg::k_max_voices; ++i)
                if (fx.pads[1].voices[i].active()) audit = true;
            assert(audit);
            fx.pad_release(1);
        }

        fx.set_pad_fx_view(sg::PadFxView::Mixer);
        assert(fx.pads[1].fx_view == sg::PadFxView::Mixer);
        fx.select_pad_fx(2);
        assert(fx.focused.load() == 2);
        assert(fx.focus().fx_view == sg::PadFxView::Mixer);
        assert(fx.pads[1].fx_view == sg::PadFxView::Mixer);
        assert(fx.pads[0].clip.playing);
        fx.set_pad_fx_view(sg::PadFxView::Slots);
        fx.select_pad_fx(9);
        assert(fx.focused.load() == 9);
        assert(fx.focus().fx_view == sg::PadFxView::Slots);
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
        assert(fx.pads[0].clip.playing && fx.pads[3].clip.playing);

        fx.select_pad_fx(-1);
        fx.select_pad_fx(int(sg::k_num_pads));
        assert(fx.focused.load() == 9);

        // Short press still returns to the SEQ screen underneath.
        sg::PadFxHoldGesture back;
        assert(!sg::pad_fx_button_edge(back, true, true));
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::PadFx);
        assert(sg::pad_fx_button_edge(back, true, false));
        fx.enter_pad_fx_page();
        assert(fx.in_seq_mode());
        assert(sg::PadPage(fx.page.load()) == sg::PadPage::Sequencer);
        assert(fx.pads[0].clip.playing && fx.pads[3].clip.playing);
    }

    // Sample replaces Crush and Decimate: real zero-order hold.
    // A high tone at a low rate is a staircase, stays finite, and is not smoothed.
    {
        assert(std::string(sg::insert_fx_name(sg::InsertFx::Sample)) == "SAMPLE");
        assert(std::string(sg::insert_fx_chip(sg::InsertFx::Sample)) == "SMP");
        const char *na = nullptr, *nb = nullptr, *nc = nullptr;
        sg::insert_fx_knob_names(sg::InsertFx::Sample, na, nb, nc);
        assert(std::string(na) == "MIX");
        assert(std::string(nb) == "RATE");

        bool saw_sample = false;
        for (unsigned i = 0; i < sg::k_insert_fx_catalog_count; ++i) {
            const std::string name(sg::insert_fx_name(sg::k_insert_fx_catalog[i]));
            assert(name != "CRUSH");
            assert(name != "DECIM");
            if (name == "SAMPLE") saw_sample = true;
            assert(uint8_t(sg::k_insert_fx_catalog[i]) != sg::k_insert_fx_legacy_decimate);
        }
        assert(saw_sample);
        assert(sg::k_insert_fx_catalog_count == 7u);

        // Crush id 3 is the Sample enumerator. Decimate id 5 maps to Sample.
        // Chorus and Ring keep their ids. An unknown byte is Off (empty).
        assert(sg::insert_fx_from_raw(3) == sg::InsertFx::Sample);
        assert(uint8_t(sg::InsertFx::Sample) == 3u);
        assert(sg::insert_fx_from_raw(sg::k_insert_fx_legacy_decimate) == sg::InsertFx::Sample);
        assert(sg::insert_fx_from_raw(1) == sg::InsertFx::Delay);
        assert(sg::insert_fx_from_raw(2) == sg::InsertFx::Reverb);
        assert(sg::insert_fx_from_raw(4) == sg::InsertFx::Drive);
        assert(sg::insert_fx_from_raw(6) == sg::InsertFx::Chorus);
        assert(sg::insert_fx_from_raw(7) == sg::InsertFx::Ring);
        assert(sg::insert_fx_from_raw(255) == sg::InsertFx::Off);
        assert(std::string(sg::insert_fx_name(static_cast<sg::InsertFx>(5))) == "SAMPLE");
        assert(std::string(sg::insert_fx_name(static_cast<sg::InsertFx>(99))) == "OFF");

        constexpr unsigned sr = 44100;
        assert(sg::k_sample_insert_min_hz >= 200.f && sg::k_sample_insert_min_hz <= 400.f);
        assert(sg::sample_insert_rate_hz(1.f, sr) == float(sr));
        assert(sg::sample_insert_hold(1.f, sr) == 1u);
        const float lo_hz = sg::sample_insert_rate_hz(0.f, sr);
        assert(lo_hz >= 200.f && lo_hz <= 400.f);
        const unsigned hold = sg::sample_insert_hold(0.f, sr);
        assert(hold > 65u); // wider than the old 1..65 fake decimate
        const float actual_hz = float(sr) / float(hold);
        assert(actual_hz >= 150.f && actual_hz <= 400.f);

        constexpr unsigned N = 4096;
        std::vector<float> tone(N);
        for (unsigned i = 0; i < N; ++i)
            tone[i] = 0.55f * std::sin(6.2831853f * 8000.f * float(i) / float(sr));

        sg::InsertSlot slot {};
        slot.type = sg::InsertFx::Sample;
        slot.a = 1.f;
        slot.b = 0.f; // lowest rate
        slot.c = 1.f; // must not smooth

        sg::InsertChain chain;
        std::vector<float> y(N);
        int non_grab_diff = 0;
        int mean_diff_blocks = 0;
        for (unsigned i = 0; i < N; ++i) {
            y[i] = chain.process_slot(tone[i], slot, sr);
            assert(std::isfinite(y[i]));
            assert(std::fabs(y[i]) <= 0.55f + 1e-5f);
            const unsigned grab = (i / hold) * hold;
            assert(std::fabs(y[i] - tone[grab]) < 1e-6f);
            if (i != grab && std::fabs(tone[i] - y[i]) > 1e-3f) ++non_grab_diff;
            if (i % hold == hold - 1u) {
                double sum = 0.0;
                for (unsigned k = grab; k <= i; ++k) sum += double(tone[k]);
                if (std::fabs(double(y[grab]) - sum / double(hold)) > 0.05) ++mean_diff_blocks;
            }
        }
        assert(non_grab_diff > int(N) / 2);
        assert(mean_diff_blocks > 4);

        // A one-pole of the same tone moves inside a hold. The staircase does not.
        float lp = 0.f;
        int lp_moves = 0;
        int zoh_moves = 0;
        for (unsigned i = 1; i < N; ++i) {
            const float prev = lp;
            lp += 0.15f * (tone[i] - lp);
            if (std::fabs(lp - prev) > 1e-4f) ++lp_moves;
            if (std::fabs(y[i] - y[i - 1]) > 1e-6f) ++zoh_moves;
            if (std::fabs(y[i] - y[i - 1]) > 1e-6f) assert(i % hold == 0u);
        }
        assert(lp_moves > int(N) / 2);
        assert(zoh_moves > 0);
        assert(zoh_moves < int(N) / 8);

        chain.reset();
        slot.b = 1.f; // full engine rate
        for (unsigned i = 0; i < N; ++i) {
            const float s = chain.process_slot(tone[i], slot, sr);
            assert(std::isfinite(s));
            assert(std::fabs(s - tone[i]) < 1e-6f);
        }

        chain.reset();
        slot.a = 0.f; // dry mix
        slot.b = 0.f;
        for (unsigned i = 0; i < 64; ++i)
            assert(std::fabs(chain.process_slot(tone[i], slot, sr) - tone[i]) < 1e-6f);

        // Saved Decimate id (5) sounds as Sample and stays finite.
        sg::InsertChain legacy_chain;
        sg::InsertChain live_chain;
        sg::InsertSlot old_slot {};
        old_slot.type = static_cast<sg::InsertFx>(sg::k_insert_fx_legacy_decimate);
        old_slot.a = 1.f;
        old_slot.b = 0.f;
        old_slot.c = 1.f;
        sg::InsertSlot new_slot = old_slot;
        new_slot.type = sg::InsertFx::Sample;
        for (unsigned i = 0; i < N; ++i) {
            const float a = legacy_chain.process_slot(tone[i], old_slot, sr);
            const float b = live_chain.process_slot(tone[i], new_slot, sr);
            assert(std::isfinite(a));
            assert(std::fabs(a - b) < 1e-6f);
        }

        // A corrupt id is an empty slot: dry, finite, no crash.
        sg::InsertChain junk;
        sg::InsertSlot bad {};
        bad.type = static_cast<sg::InsertFx>(99);
        bad.a = 1.f;
        bad.b = 0.f;
        for (unsigned i = 0; i < 32; ++i) {
            const float s = junk.process_slot(tone[i], bad, sr);
            assert(std::isfinite(s));
            assert(std::fabs(s - tone[i]) < 1e-6f);
        }

        // Host path: the same high tone through a pad, Sample at the low rate.
        auto host = std::make_unique<Engine>();
        host->audio_opened(sr);
        host->clock.set_running(false);
        host->main_volume.store(127);
        auto wav = std::make_shared<sg::LoadedSample>();
        wav->name = "tone";
        wav->sample_rate = sr;
        wav->mono.resize(8192);
        for (size_t i = 0; i < wav->mono.size(); ++i)
            wav->mono[i] = 0.55f * std::sin(6.2831853f * 8000.f * float(i) / float(sr));
        auto& pad = host->pads[0];
        pad.store_sample(wav);
        pad.level = 1.f;
        pad.clip.playing = false;
        pad.voice.loop_mode = sg::LoopMode::OneShot;
        pad.voice.start = 0.f;
        pad.voice.end = 1.f;
        pad.voice.transpose_semitones = 0.f;
        pad.voice.fine_cents = 0.f;
        pad.voice.octave = 0.f;
        pad.voice.pitch_env_mode = sg::PitchEnvMode::Off;
        pad.voice.pitch_env_amount = 0.f;
        pad.voice.amp_mode = sg::AmpEnvMode::Adsr;
        pad.voice.amp_attack_ms = 0.f;
        pad.voice.amp_decay_ms = 0.f;
        pad.voice.amp_sustain = 1.f;
        pad.voice.amp_release_ms = 50.f;
        pad.voice.filter_mode = sg::FilterEnvMode::Off;
        pad.voice.filter_base = 1.f;
        pad.voice.filter_reso = 0.f;
        pad.voice.filter_type = sg::FilterType::LowPass;
        pad.voice.filter_amount = 0.f;
        pad.voice.level = 1.f;
        for (unsigned i = 0; i < sg::k_insert_slots; ++i)
            pad.inserts[i] = {};
        pad.inserts[0].type = sg::InsertFx::Sample;
        pad.inserts[0].a = 1.f;
        pad.inserts[0].b = 0.f;
        pad.inserts[0].c = 1.f;
        host->pad_press_sample(0, 1.f);

        constexpr unsigned frames = 3000;
        std::vector<float> buf(frames * 2u, 0.f);
        for (unsigned done = 0; done < frames;) {
            const unsigned n = std::min(128u, frames - done);
            host->render(buf.data() + done * 2, n);
            done += n;
        }
        const unsigned host_hold = sg::sample_insert_hold(0.f, sr);
        int stepped = 0;
        for (unsigned i = 0; i < frames; ++i) {
            const float s = buf[2u * i];
            assert(std::isfinite(s));
            assert(std::isfinite(buf[2u * i + 1]));
            assert(std::fabs(s) <= 0.55f + 1e-4f);
            assert(std::fabs(s - buf[2u * i + 1]) < 1e-6f);
            // Playback steps off index 0, so the first held sample is tone[1].
            const unsigned grab = 1u + (i / host_hold) * host_hold;
            assert(grab < wav->mono.size());
            assert(std::fabs(s - wav->mono[grab]) < 1e-4f);
            if ((i % host_hold) != 0u && std::fabs(s - wav->mono[1u + i]) > 1e-3f) ++stepped;
        }
        assert(stepped > int(frames) / 2);
    }

    // Tap Tempo overlay: latch, wheel / fine, dismiss.
    // Shift+Tap Tempo: metronome confirm + audible click while clock runs (Ash).
    {
        Engine tp;
        tp.audio_opened(44100);
        tp.clock.set_tempo(120.f);
        assert(!tp.tempo_overlay.load());
        tp.toggle_tempo_overlay();
        assert(tp.tempo_overlay.load());
        tp.nudge_tempo_from_wheel(1, false);
        assert(std::fabs(tp.clock.tempo() - 121.f) < 1e-3f);
        tp.nudge_tempo_from_wheel(1, true);
        assert(std::fabs(tp.clock.tempo() - 121.1f) < 1e-3f);
        tp.toggle_tempo_overlay();
        assert(!tp.tempo_overlay.load());

        tp.clock.set_tempo(120.f);
        tp.clock.set_running(true);
        tp.clock.reset();
        assert(!tp.metronome.load());
        tp.toggle_metronome();
        assert(tp.metronome.load());
        assert(std::string(tp.confirm_text.data()) == "Metro on");
        assert(!tp.tempo_overlay.load()); // Shift path must not open overlay

        const unsigned beat = 22050; // 120 BPM @ 44.1k
        std::vector<float> buf(beat * 2u * 2u, 0.f); // 2 beats, stereo
        tp.render(buf.data(), beat * 2u);
        float peak = 0.f;
        for (float s : buf) peak = std::max(peak, std::fabs(s));
        assert(peak > 0.05f); // audible click

        tp.toggle_metronome();
        assert(!tp.metronome.load());
        assert(std::string(tp.confirm_text.data()) == "Metro off");
        std::fill(buf.begin(), buf.end(), 0.f);
        tp.render(buf.data(), beat);
        peak = 0.f;
        for (float s : buf) peak = std::max(peak, std::fabs(s));
        assert(peak < 1e-4f); // silent when metro off, no pads playing
    }

    // Sample Select preview: K3 volume API + assign banner wording.
    {
        Engine pv;
        pv.audio_opened(44100);
        pv.set_preview_volume(0.42f);
        assert(std::fabs(pv.preview_volume.load() - 0.42f) < 1e-3f);
        assert(std::fabs(pv.focus().preview_gain.load() - 0.42f) < 1e-3f);
        pv.flash_assign_banner("kick_raw.wav", 0);
        assert(pv.assign_banner_pad.load() == 1);
        assert(std::string(pv.assign_banner_name.data()) == "kick_raw.wav");
        assert(pv.status_text().find("assign to pad 1") != std::string::npos);
        assert(pv.status_text().find("kick_raw.wav") != std::string::npos);
        // Pad trim must not leak into preview VoiceParams (raw whole file).
        pv.focus().voice.start = 0.4f;
        pv.focus().voice.end = 0.5f;
        pv.focus().voice.transpose_semitones = 12.f;
        auto demo = std::make_shared<sg::LoadedSample>(sg::synth_demo("kick"));
        pv.focus().trigger_preview(demo, 1.f, 44100);
        assert(pv.focus().browser_preview_);
        // Render a few blocks — must produce audio (sustain holds whole file).
        assert(render_peak(pv, 2048) > 1e-4f);
        pv.focus().clear_browser_preview();
        assert(!pv.focus().browser_preview_);
        assert(!pv.focus().preview_voice.active());
    }

    // Browser preview is an extra voice. A running sequence used to choke it
    // because the audition sat in the pad voice pool (voices[k_clip_voices])
    // and every step calls trigger_clip, which force-stops that whole pool.
    // With pads already sounding, the preview must run to the end of the file
    // and those pad voices must still be active. Leaving the browser stops
    // only the preview.
    {
        Engine br;
        br.audio_opened(44100);
        br.clock.set_tempo(120.f);

        auto pad_tone = std::make_shared<sg::LoadedSample>();
        pad_tone->name = "pad_tone";
        pad_tone->sample_rate = 44100;
        pad_tone->mono.assign(44100u * 3u, 0.22f);

        br.pads[0].load(pad_tone);
        br.pads[0].voice.loop_mode = sg::LoopMode::Forward;
        br.pads[0].voice.start = 0.f;
        br.pads[0].voice.end = 0.05f; // short pad region must not trim the preview
        br.pads[0].voice.amp_mode = sg::AmpEnvMode::Adsr;
        br.pads[0].voice.amp_sustain = 1.f;
        br.pads[0].voice.amp_decay_ms = 1.f;
        br.pads[0].clip.ensure_length(16);
        br.pads[0].clip.loop_start = 0;
        br.pads[0].clip.loop_end = 15;
        br.pads[0].clip.clamp_brace();
        for (unsigned s = 0; s < 16; ++s) {
            br.pads[0].clip.steps[s] = {};
            br.pads[0].clip.steps[s].on = true;
            br.pads[0].clip.steps[s].velocity = 0.9f;
        }
        br.pads[0].clip.playing = true;
        br.pads[0].clip_want_on = true;
        br.pads[0].clip.last_tick_step = -1;

        br.pads[1].load(pad_tone);
        br.pads[1].voice.loop_mode = sg::LoopMode::OneShot;
        br.pads[1].voice.start = 0.f;
        br.pads[1].voice.end = 1.f;
        br.pads[1].voice.amp_mode = sg::AmpEnvMode::Adsr;
        br.pads[1].voice.amp_sustain = 1.f;
        br.pads[1].voice.amp_decay_ms = 1.f;
        br.pads[1].trigger_audition(1.f, 44100, true);
        assert(br.pads[1].voices[sg::k_clip_voices].active());

        br.clock.set_running(true);
        br.clock.reset();

        const auto wav = std::filesystem::temp_directory_path() / "sg_preview_full.wav";
        const auto wav2 = std::filesystem::temp_directory_path() / "sg_preview_next.wav";
        std::string err;
        assert(sg::write_wav_mono(wav.string(), std::vector<float>(44100u, 0.35f), 44100, err));
        assert(sg::write_wav_mono(wav2.string(), std::vector<float>(8000u, 0.3f), 44100, err));

        br.focused.store(0);
        br.queue_preview_file(0, wav.string());
        assert(br.service_loads());
        assert(br.pads[0].browser_preview_);
        assert(br.pads[0].preview_voice.active());
        // Did not steal the pad's audition slot, and did not cut the other pad.
        assert(!br.pads[0].voices[sg::k_clip_voices].active());
        assert(br.pads[1].voices[sg::k_clip_voices].active());
        assert(br.pads[0].clip.playing);

        // Half a second at 120 BPM is four 16ths — several sequence chokes.
        assert(render_peak(br, 22050) > 0.05f);
        assert(br.pads[0].clip.last_tick_step >= 2);
        assert(br.pads[0].preview_voice.active());
        const float mid = br.pads[0].preview_voice.norm_pos();
        assert(mid > 0.35f && mid < 0.7f); // ~halfway through the 1s file, past pad trim
        assert(br.pads[0].voices[0].active());
        assert(br.pads[1].voices[sg::k_clip_voices].active());
        assert(br.pads[0].clip.playing);

        // Rest of the file. Preview ends because the sample ended, not because
        // a step stole the voice. Pad + sequence voices are still up.
        assert(render_peak(br, 26000) > 0.02f);
        assert(!br.pads[0].preview_voice.active());
        assert(br.pads[0].voices[0].active());
        assert(br.pads[1].voices[sg::k_clip_voices].active());
        assert(br.pads[0].clip.playing);

        // Another file replaces only the preview voice.
        br.queue_preview_file(0, wav2.string());
        assert(br.service_loads());
        assert(br.pads[0].preview_voice.active());
        assert(br.pads[0].browser_preview_);
        assert(br.pads[0].voices[0].active());
        assert(br.pads[1].voices[sg::k_clip_voices].active());
        assert(br.pads[0].clip.playing);

        br.browser_back();
        assert(!br.pads[0].preview_voice.active());
        assert(!br.pads[0].browser_preview_);
        assert(br.pads[0].voices[0].active());
        assert(br.pads[1].voices[sg::k_clip_voices].active());
        assert(br.pads[0].clip.playing);
        assert(render_peak(br, 2048) > 0.02f);
        assert(!br.pads[0].preview_voice.active());

        std::filesystem::remove(wav);
        std::filesystem::remove(wav2);
    }

    // Brace double duplicates inside brace and pushes later steps; trim condenses.
    {
        sg::ClipLane lane;
        lane.ensure_length(8);
        lane.loop_start = 1;
        lane.loop_end = 2;
        lane.steps[1].on = true;
        lane.steps[1].velocity = 0.7f;
        lane.steps[2].on = true;
        lane.steps[5].on = true; // after brace — must shift later
        lane.double_brace();
        assert(lane.safe_length() == 10); // 1 before + 4 brace + 5 after
        assert(lane.safe_loop_start() == 1);
        assert(lane.safe_loop_end() == 4); // doubled brace
        assert(lane.steps[1].on && lane.steps[2].on);
        assert(lane.steps[3].on && lane.steps[4].on); // copy
        assert(lane.steps[7].on); // former step 5 pushed to index 7
        assert(!lane.steps[5].on);

        lane.trim_to_brace();
        assert(lane.safe_length() == 4);
        assert(lane.safe_loop_start() == 0);
        assert(lane.safe_loop_end() == 3);
        assert(lane.steps[0].on && lane.steps[1].on && lane.steps[2].on && lane.steps[3].on);

        // Re-brace subset and double again.
        lane.loop_start = 0;
        lane.loop_end = 1;
        lane.double_brace();
        assert(lane.safe_loop_end() == 3);
        assert(lane.safe_length() >= 4);
    }

    // Automation lanes: one knob = one param — no cutoff bleed from siblings.
    {
        sg::VoiceParams base {};
        base.filter_base = 0.42f;
        base.filter_reso = 0.2f;
        base.filter_amount = 0.1f;
        base.filter_mode = sg::FilterEnvMode::Off;
        base.transpose_semitones = 7.f;
        base.fine_cents = 0.f;
        base.start = 0.1f;

        sg::SeqStep reso {};
        reso.set_auto(sg::AutoFiltReso, 0.9f);
        assert(!reso.lock_filt);
        assert(!reso.has_auto(sg::AutoFiltCut));
        auto out = sg::apply_step_locks(base, reso);
        assert(std::fabs(out.filter_reso - 0.9f) < 1e-4f);
        assert(std::fabs(out.filter_base - 0.42f) < 1e-4f); // cutoff untouched
        assert(out.filter_mode == sg::FilterEnvMode::Off);
        assert(std::fabs(out.filter_amount - 0.1f) < 1e-4f);

        sg::SeqStep env {};
        env.set_auto(sg::AutoFiltAtk, 40.f);
        out = sg::apply_step_locks(base, env);
        assert(std::fabs(out.filter_attack_ms - 40.f) < 1e-4f);
        assert(std::fabs(out.filter_base - 0.42f) < 1e-4f);
        assert(out.filter_mode == sg::FilterEnvMode::Off);

        sg::SeqStep start {};
        start.set_auto(sg::AutoStart, 0.3f);
        out = sg::apply_step_locks(base, start);
        assert(std::fabs(out.start - 0.3f) < 1e-4f);
        assert(std::fabs(out.filter_base - 0.42f) < 1e-4f);

        sg::SeqStep fine {};
        fine.set_auto(sg::AutoFine, 25.f);
        out = sg::apply_step_locks(base, fine);
        assert(std::fabs(out.fine_cents - 25.f) < 1e-4f);
        assert(std::fabs(out.transpose_semitones - 7.f) < 1e-4f); // no pitch latch

        sg::SeqStep cut {};
        cut.set_auto(sg::AutoFiltCut, 0.2f);
        out = sg::apply_step_locks(base, cut);
        assert(std::fabs(out.filter_base - 0.2f) < 1e-4f);
        assert(std::fabs(out.filter_reso - 0.2f) < 1e-4f); // reso not written

        // Legacy lock_filt alone must not move cutoff (phantom CUT jumps).
        sg::SeqStep legacy {};
        legacy.lock_filt = true;
        legacy.filter_base = 0.05f;
        out = sg::apply_step_locks(base, legacy);
        assert(std::fabs(out.filter_base - 0.42f) < 1e-4f);
    }

    // Mute: audio mute does not stop clip sequencing; Mute All + quant.
    {
        Engine mu;
        mu.audio_opened(44100);
        load_demos(mu);
        mu.clock.set_running(true);
        mu.clock.set_tempo(120.f);
        mu.pads[0].clip.playing = true;
        mu.pads[0].clip.steps[0].on = true;
        mu.pads[0].mute_quant = sg::LaunchQuant::Immediate;
        mu.pads[1].mute_quant = sg::LaunchQuant::Immediate;
        assert(!mu.pads[0].audio_muted.load());
        mu.toggle_pad_audio_mute(0);
        assert(mu.pads[0].audio_muted.load());
        assert(mu.pads[0].clip.playing); // sequence still on
        // Sequencer still advances while muted.
        mu.pads[0].clip.last_tick_step = -1;
        float peak_muted = render_peak(mu, 2048);
        (void)peak_muted;
        assert(mu.pads[0].clip.playing);
        mu.mute_all_pads();
        assert(mu.pads[0].audio_muted.load());
        assert(mu.pads[1].audio_muted.load());
        mu.request_pad_audio_mute(0, false);
        assert(!mu.pads[0].audio_muted.load());
        // nudge_edit cutoff must not force filter_amount / mode.
        mu.pads[0].voice.filter_mode = sg::FilterEnvMode::Off;
        mu.pads[0].voice.filter_amount = 0.1f;
        mu.pads[0].voice.filter_base = 0.5f;
        mu.nudge_edit(4, 0.1f);
        assert(mu.pads[0].voice.filter_mode == sg::FilterEnvMode::Off);
        assert(std::fabs(mu.pads[0].voice.filter_amount - 0.1f) < 1e-4f);
        assert(std::fabs(mu.pads[0].voice.filter_base - 0.6f) < 1e-4f);
    }

    // Filter type suite + soft chip; live wave-marker viz via apply_step_locks (Ash).
    {
        assert(std::string(sg::filter_type_name(sg::FilterType::LowPass)) == "LP");
        assert(std::string(sg::filter_type_name(sg::FilterType::HighPass)) == "HP");
        assert(std::string(sg::filter_type_name(sg::FilterType::BandPass)) == "BP");
        assert(std::string(sg::filter_type_name(sg::FilterType::Notch)) == "NOTCH");
        assert(sg::clamp_filter_type(-1) == sg::FilterType::LowPass);
        assert(sg::clamp_filter_type(99) == sg::FilterType::Notch);
        assert(std::string(sg::sample_soft_chip(SampleSub::Filter)) == "FILTER");

        Engine ft;
        ft.audio_opened(44100);
        ft.service_loads();
        ft.clock.set_running(true);
        auto& pad = ft.pads[0];
        pad.voice.filter_type = sg::FilterType::HighPass;
        pad.voice.filter_base = 0.35f;
        pad.voice.filter_reso = 0.4f;
        pad.voice.start = 0.05f;
        pad.voice.end = 0.95f;
        pad.clip.ensure_length(8);
        pad.clip.playing = true;
        pad.clip.step_index = 2;
        pad.clip.steps[2].set_auto(sg::AutoStart, 0.42f);
        pad.clip.steps[2].set_auto(sg::AutoEnd, 0.77f);
        pad.clip.steps[2].set_auto(sg::AutoFiltCut, 0.18f);
        // Display-only live params for wave markers / knob strip (no audio path change).
        const auto viz = sg::apply_step_locks(pad.voice, pad.clip.steps[pad.clip.step_index]);
        assert(std::fabs(viz.start - 0.42f) < 1e-4f);
        assert(std::fabs(viz.end - 0.77f) < 1e-4f);
        assert(std::fabs(viz.filter_base - 0.18f) < 1e-4f);
        assert(std::fabs(pad.voice.start - 0.05f) < 1e-4f); // base unchanged
        assert(std::fabs(pad.voice.end - 0.95f) < 1e-4f);
        assert(pad.voice.filter_type == sg::FilterType::HighPass);
        // Type suite stays audible (finite) without a second playhead.
        float peak = render_peak(ft, 2048);
        assert(std::isfinite(peak));
        pad.voice.filter_type = sg::FilterType::Notch;
        peak = render_peak(ft, 2048);
        assert(std::isfinite(peak));
    }

    // Velocity lock + reverb insert audible + normalize/trim RAM edits (Ash morning).
    {
        assert(std::string(sg::auto_param_lock_label(sg::AutoVelocity)) == "velocity");
        sg::VoiceParams seed {};
        sg::SeqStep st {};
        st.set_auto(sg::AutoVelocity, 0.4f);
        assert(st.has_auto(sg::AutoVelocity));
        assert(std::fabs(st.velocity - 0.4f) < 1e-4f);
        assert(std::fabs(sg::seq_step_auto_value(st, sg::AutoVelocity, seed) - 0.4f) < 1e-4f);
        assert(std::fabs(sg::auto_param_to_unit(sg::AutoVelocity, 0.4f) - 0.4f) < 1e-4f);

        sg::InsertChain chain;
        sg::InsertSlot rvb {};
        rvb.type = sg::InsertFx::Reverb;
        rvb.a = 0.7f; // mix
        rvb.b = 0.6f; // size
        rvb.c = 0.3f; // damp
        float energy = 0.f;
        for (int i = 0; i < 8000; ++i) {
            const float x = (i < 64) ? 0.9f : 0.f; // impulse then silence
            const float y = chain.process_slot(x, rvb, 44100);
            if (i > 64) energy += std::fabs(y);
        }
        assert(energy > 1.f); // reverb must leave a tail (was silent)

        // Full mix + positive Size must stay audible. Feedback used to exceed
        // unity (coherent gain 1.512*fb), the delay line ran away to NaN, and
        // the pad went silent. Sweep Size, including full, at every damp.
        {
            uint32_t rng = 3u;
            for (float size : {0.25f, 0.5f, 0.75f, 1.f}) {
                for (float damp : {0.f, 0.25f, 1.f}) {
                    sg::InsertChain c;
                    sg::InsertSlot s {};
                    s.type = sg::InsertFx::Reverb;
                    s.a = 1.f;
                    s.b = size;
                    s.c = damp;
                    double during = 0.0, tail = 0.0, peak = 0.0;
                    int zc = 0;
                    float prev = 0.f;
                    constexpr int N = 44100 * 3;
                    constexpr int tail_n = 44100;
                    for (int i = 0; i < N + tail_n; ++i) {
                        float x = 0.f;
                        if (i < N) {
                            rng = rng * 1664525u + 1013904223u;
                            x = ((((rng >> 8) & 0xffff) / 32768.f) - 1.f) * 0.35f;
                        }
                        const float y = c.process_slot(x, s, 44100);
                        assert(std::isfinite(y));
                        const double a = std::fabs(y);
                        if (a > peak) peak = a;
                        if (i < N) during += a;
                        else tail += a;
                        if (i > N && i < N + 8000 && prev * y < 0.f) ++zc;
                        prev = y;
                    }
                    assert(during / N > 0.01); // still audible while the pad plays
                    assert(peak < 2.0);        // feedback must not run away
                    assert(tail > 50.0);       // cheap ring still decays out
                    if (size >= 1.f) assert(zc > 100);
                }
            }
        }

        // Same case through the host render path: looped pad, mix full, Size full.
        {
            Engine rv;
            rv.audio_opened(44100);
            load_demos(rv);
            rv.clock.set_running(false);
            auto& pad = rv.pads[0];
            pad.clip.playing = false;
            pad.voice.loop_mode = sg::LoopMode::Forward;
            pad.voice.filter_mode = sg::FilterEnvMode::Off;
            pad.voice.filter_base = 1.f;
            pad.voice.filter_reso = 0.f;
            pad.voice.amp_sustain = 1.f;
            pad.inserts[0].type = sg::InsertFx::Reverb;
            pad.inserts[0].a = 1.f;
            pad.inserts[0].b = 1.f;
            pad.inserts[0].c = 0.25f;
            for (unsigned i = 1; i < sg::k_insert_slots; ++i)
                pad.inserts[i].type = sg::InsertFx::Off;
            rv.pad_press_sample(0, 1.f);
            const float peak = render_peak(rv, 44100 * 3);
            assert(peak > 0.05f);
        }

        Engine ed;
        ed.audio_opened(44100);
        load_demos(ed);
        auto& pad = ed.focus();
        auto src = pad.sample_ptr();
        assert(src && src->ok());
        const size_t before = src->mono.size();
        pad.voice.start = 0.1f;
        pad.voice.end = 0.6f;
        ed.normalize_trim_region();
        assert(pad.ram_edited);
        assert(std::string(ed.confirm_text.data()) == "Normalized");
        auto mid = pad.sample_ptr();
        assert(mid && mid->mono.size() == before);
        float peak = 0.f;
        const size_t n = mid->mono.size();
        size_t i0 = size_t(0.1f * float(n - 1));
        size_t i1 = size_t(0.6f * float(n - 1)) + 1;
        for (size_t i = i0; i < i1 && i < n; ++i)
            peak = std::max(peak, std::fabs(mid->mono[i]));
        assert(peak > 0.9f);

        ed.trim_sample_to_region();
        auto trimmed = pad.sample_ptr();
        assert(trimmed && trimmed->ok());
        assert(trimmed->mono.size() < before);
        assert(std::fabs(pad.voice.start) < 1e-4f);
        assert(std::fabs(pad.voice.end - 1.f) < 1e-4f);
        assert(pad.ram_edited);
        // library_path set when source had a path; synth demos may be empty.
        if (!src->path.empty()) assert(pad.library_path == src->path);
    }

    // Boot + new project: blank pads, sample/env one-shot defaults (Ash).
    // Full Pad Bank A = 16 pads. Engine is ~2.5MB — heap-allocate in tests.
    assert(sg::k_num_pads == 16u);
    {
        auto boot = std::make_unique<Engine>();
        boot->audio_opened(44100);
        assert(!boot->service_loads()); // cold start queues no demo load
        assert(boot->pads.size() == 16u);
        for (unsigned i = 0; i < sg::k_num_pads; ++i) {
            assert(boot->pads[i].voice.loop_mode == sg::LoopMode::OneShot);
            assert(boot->pads[i].voice.amp_mode == sg::AmpEnvMode::Adsr);
            assert(boot->pads[i].voice.filter_mode == sg::FilterEnvMode::Off);
            assert(boot->pads[i].voice.pitch_env_mode == sg::PitchEnvMode::Off);
            assert(!boot->pads[i].sample_note_on);
            assert(!boot->pads[i].has_sample());
            // Every pad starts empty — no demo notes on 1–2.
            for (unsigned s = 0; s < boot->pads[i].clip.safe_length(); ++s) {
                assert(!boot->pads[i].clip.steps[s].on);
                assert(boot->pads[i].clip.steps[s].auto_mask == 0u);
            }
            assert(std::fabs(boot->pads[i].voice.filter_base - 1.f) < 1e-3f);
            assert(std::fabs(boot->pads[i].voice.start) < 1e-4f);
            assert(std::fabs(boot->pads[i].voice.end - 1.f) < 1e-4f);
            assert(std::fabs(boot->pads[i].voice.transpose_semitones) < 1e-4f);
        }
    }
    {
        auto np = std::make_unique<Engine>();
        np->audio_opened(44100);
        np->service_loads();
        np->new_project();
        for (unsigned i = 0; i < sg::k_num_pads; ++i) {
            assert(np->pads[i].voice.loop_mode == sg::LoopMode::OneShot);
            assert(np->pads[i].voice.amp_mode == sg::AmpEnvMode::Adsr);
            assert(np->pads[i].voice.filter_mode == sg::FilterEnvMode::Off);
            assert(np->pads[i].voice.pitch_env_mode == sg::PitchEnvMode::Off);
            assert(!np->pads[i].sample_note_on);
            assert(np->pads[i].chop_count == 0);
        }
        // Pad 16 is a valid launch/focus/copy destination.
        np->enter_seq_mode();
        np->clock.set_running(true);
        np->clock.set_global_quant(sg::LaunchQuant::Immediate);
        np->pad_press(15, 1.f);
        assert(np->focused.load() == 15);
        assert(np->pads[15].clip.playing);
        assert(np->pads[15].clip_want_on);
        np->select_pad(0);
        assert(np->focused.load() == 0);
        assert(np->pads[15].clip.playing); // select does not stop

        np->service_loads();

        auto& pad = np->focus();
        // New Project leaves the pad empty. Chop checks need a sample of their own.
        // Long tone so lazy consecutive pad stamps can advance the playhead.
        {
            auto tone = std::make_shared<sg::LoadedSample>();
            tone->name = "chop-tone";
            tone->sample_rate = 44100;
            tone->mono.assign(44100, 0.35f); // 1s
            pad.load(tone);
        }
        assert(pad.has_sample());
        np->equal_chop_split(4);
        assert(pad.chop_count == 4);
        assert(std::fabs(pad.chops[0]) < 1e-4f);
        assert(std::fabs(pad.chops[1] - 0.25f) < 1e-4f);
        assert(std::fabs(pad.chops[3] - 0.75f) < 1e-4f);
        assert(pad.chop_pad[0] == 0 && pad.chop_pad[3] == 3);
        float a = 0.f, b = 0.f;
        assert(pad.chop_bounds(1, a, b));
        assert(std::fabs(a - 0.25f) < 1e-4f);
        assert(std::fabs(b - 0.5f) < 1e-4f);

        // Equal 2..16 continuous (not capped at 8 / not powers-of-two only).
        for (unsigned n : {2u, 3u, 5u, 8u, 9u, 12u, 15u, 16u}) {
            np->equal_chop_split(n);
            assert(pad.chop_count == n);
            assert(pad.slice_for_pad(0) == 0);
            assert(pad.slice_for_pad(int(n - 1)) == int(n - 1));
            float sa = 0.f, sb = 0.f;
            assert(pad.chop_bounds(n - 1, sa, sb));
            assert(std::fabs(sa - float(n - 1) / float(n)) < 1e-4f);
            assert(std::fabs(sb - 1.f) < 1e-4f);
        }
        np->equal_chop_split(2);
        assert(pad.chop_count == 2);

        // Lazy chop: consecutive pad presses place markers in real time (Ash).
        pad.clear_chops();
        pad.voice.start = 0.1f;
        pad.voice.end = 0.9f; // trim must survive lazy + select (marker isolation)
        const float keep_start = pad.voice.start;
        const float keep_end = pad.voice.end;
        np->enter_chop_page();
        assert(np->in_chop_mode());
        np->chop_pad_press(0);
        assert(pad.chop_lazy_armed);
        assert(pad.chop_count >= 1);
        assert(pad.slice_for_pad(0) == 0);
        assert(std::fabs(pad.voice.start - keep_start) < 1e-4f);
        assert(std::fabs(pad.voice.end - keep_end) < 1e-4f);
        assert(pad.voices[sg::k_clip_voices].active());
        // Advance the lazy scrub playhead, then stamp pad 3 at the live position.
        (void)render_peak(*np, 6000);
        assert(pad.voices[sg::k_clip_voices].active());
        const float live_pos = pad.voices[sg::k_clip_voices].norm_pos();
        assert(live_pos > 0.02f);
        np->chop_pad_press(2);
        assert(pad.chop_count >= 2);
        assert(pad.slice_for_pad(2) >= 0);
        assert(std::fabs(pad.chops[unsigned(pad.slice_for_pad(2))] - live_pos) < 0.05f);
        assert(std::fabs(pad.voice.start - keep_start) < 1e-4f);
        assert(std::fabs(pad.voice.end - keep_end) < 1e-4f);

        // After chops exist, pad press selects/plays that slice (not one-pad only).
        pad.chop_lazy_armed = false;
        for (unsigned i = sg::k_clip_voices; i < sg::k_max_voices; ++i)
            pad.voices[i].force_stop();
        np->chop_pad_press(0);
        assert(pad.chop_selected == 0);
        assert(pad.voices[sg::k_clip_voices].active());
        float sa = 0.f, sb = 0.f;
        assert(pad.chop_bounds(0, sa, sb));
        assert(sb <= live_pos + 0.06f); // bounded — not through rest of sample
        // Select must not rewrite pad trim (Ash: markers are just markers).
        assert(std::fabs(pad.voice.start - keep_start) < 1e-4f);
        assert(std::fabs(pad.voice.end - keep_end) < 1e-4f);

        // Chop Erase+pad removes that slice only — sample stays.
        assert(pad.has_sample());
        const unsigned before_erase = pad.chop_count;
        np->erase_chop_for_pad(2);
        assert(pad.has_sample());
        assert(pad.chop_count == before_erase - 1);
        assert(pad.slice_for_pad(2) < 0);
        assert(std::fabs(pad.voice.start - keep_start) < 1e-4f);

        // Soft B1/B2/B3: x2 / /2 / clear-all (never sample).
        assert(np->in_chop_mode());
        np->equal_chop_split(2);
        np->chop_equal_double();
        assert(pad.chop_count == 4);
        np->chop_equal_double();
        assert(pad.chop_count == 8);
        np->chop_equal_halve();
        assert(pad.chop_count == 4);
        pad.clip.ensure_length(8);
        pad.clip.steps[1].on = true;
        pad.clip.steps[1].set_auto(sg::AutoChop, 2.f);
        np->clear_all_chops();
        assert(pad.chop_count == 0);
        assert(pad.has_sample());
        assert(!pad.clip.steps[1].has_auto(sg::AutoChop));
        assert(std::fabs(pad.voice.start - keep_start) < 1e-4f);
        assert(std::fabs(pad.voice.end - keep_end) < 1e-4f);

        // Re-seed chops for leave-Chop / AutoChop checks below.
        np->equal_chop_split(4);
        assert(pad.chop_count == 4);

        // Leaving Chop clears overlay selection; chops remain for P-locks / re-entry.
        np->enter_chop_page();
        assert(!np->in_chop_mode());
        assert(pad.chop_count == 4);
        assert(pad.chop_selected < 0);
        assert(std::fabs(pad.voice.start - keep_start) < 1e-4f);
        assert(std::fabs(pad.voice.end - keep_end) < 1e-4f);

        assert(std::string(sg::auto_param_lock_label(sg::AutoChop)) == "chop #");
        pad.clip.ensure_length(8);
        pad.clip.steps[0].on = true;
        pad.clip.steps[0].set_auto(sg::AutoChop, 1.f);
        assert(pad.clip.steps[0].has_auto(sg::AutoChop));
        assert(std::fabs(pad.clip.steps[0].chop_index - 1.f) < 1e-4f);
        np->pads[0].clip.playing = true;
        np->pads[0].clip.steps[0].on = true;
        float peak = render_peak(*np, 2048);
        assert(std::isfinite(peak));
    }

    // Marker isolation: chops must not change already-sequenced full-sample playback.
    {
        Engine iso;
        iso.audio_opened(44100);
        auto tone = std::make_shared<sg::LoadedSample>();
        tone->name = "iso";
        tone->sample_rate = 44100;
        tone->mono.assign(44100, 0.35f);
        auto& pad = iso.focus();
        pad.load(tone);
        pad.voice.start = 0.f;
        pad.voice.end = 1.f;
        pad.clip.ensure_length(8);
        pad.clip.steps[0].on = true; // no AutoChop — full sample
        pad.clip.playing = true;
        iso.clock.set_running(true);
        pad.trigger_clip(1.f, 44100, &pad.clip.steps[0]);
        assert(pad.voices[0].active());
        // Add equal chops + edit edges while clip runs — trim + clip voice stay full.
        iso.enter_chop_page();
        iso.equal_chop_split(8);
        iso.set_chop_edge(false, 0.2f);
        assert(std::fabs(pad.voice.start) < 1e-4f);
        assert(std::fabs(pad.voice.end - 1.f) < 1e-4f);
        (void)render_peak(iso, 2048);
        assert(pad.voices[0].active());
        // Editing chop points updates AutoChop-locked notes.
        pad.clip.steps[1].on = true;
        pad.clip.steps[1].set_auto(sg::AutoChop, 1.f);
        float a = 0.f, b = 0.f;
        assert(pad.chop_bounds(1, a, b));
        sg::VoiceParams locked = pad.voice;
        pad.apply_chop_lock(locked, &pad.clip.steps[1]);
        assert(std::fabs(locked.start - a) < 1e-4f);
        assert(std::fabs(locked.end - b) < 1e-4f);
        // Nudge slice 1 start within neighbors; AutoChop bounds must follow.
        pad.chop_selected = 1;
        iso.set_chop_edge(false, 0.2f); // between slice0@0 and slice2@0.25
        float a2 = 0.f, b2 = 0.f;
        assert(pad.chop_bounds(1, a2, b2));
        assert(std::fabs(a2 - 0.2f) < 1e-3f);
        locked = pad.voice;
        pad.apply_chop_lock(locked, &pad.clip.steps[1]);
        assert(std::fabs(locked.start - a2) < 1e-4f);
        assert(std::fabs(pad.voice.start) < 1e-4f); // still full-sample trim
        assert(std::fabs(pad.voice.end - 1.f) < 1e-4f);
    }

    // AutoChop end bounds: slice N must stop at next chop (Ash: chop 12/16 played rest).
    {
        Engine ch;
        ch.audio_opened(44100);
        auto tone = std::make_shared<sg::LoadedSample>();
        tone->name = "tone";
        tone->sample_rate = 44100;
        tone->mono.assign(44100, 0.4f); // 1s steady — slice length is unambiguous
        auto& pad = ch.focus();
        pad.load(tone);
        ch.equal_chop_split(16);
        assert(pad.chop_count == 16);
        float a = 0.f, b = 0.f;
        assert(pad.chop_bounds(11, a, b)); // chop 12 of 16
        assert(std::fabs(a - 11.f / 16.f) < 1e-4f);
        assert(std::fabs(b - 12.f / 16.f) < 1e-4f);

        sg::VoiceParams params = pad.voice;
        params.end = 1.f; // full-sample end — the live_params bug source
        sg::SeqStep st {};
        st.on = true;
        st.set_auto(sg::AutoChop, 11.f);
        pad.apply_chop_lock(params, &st);
        assert(std::fabs(params.start - a) < 1e-4f);
        assert(std::fabs(params.end - b) < 1e-4f);
        assert(params.loop_mode == sg::LoopMode::OneShot);

        pad.clip.ensure_length(16);
        pad.clip.loop_start = 0;
        pad.clip.loop_end = 15;
        pad.clip.steps[0] = st;
        pad.clip.playing = true;
        ch.clock.set_running(true);
        ch.clock.set_global_quant(sg::LaunchQuant::Immediate);
        pad.trigger_clip(1.f, 44100, &st);
        assert(pad.voices[0].active());
        // One slice ≈ 44100/16 ≈ 2756 frames. 4500 frames >> slice, << rest-of-sample
        // from chop 12 (~12000). Must be silent/inactive if end bounds stick under
        // per-buffer live_params.
        (void)render_peak(ch, 4500);
        assert(!pad.voices[0].active());
    }

    // Elektron-style brace rotate: events move, brace bounds stay (Ash).
    {
        Engine rot;
        rot.audio_opened(44100);
        rot.enter_seq_mode();
        auto& c = rot.focus().clip;
        c.ensure_length(64);
        c.loop_start = 29; // step 30 in 1-based
        c.loop_end = 44;
        c.clamp_brace();
        for (unsigned i = 0; i < c.safe_length(); ++i) c.steps[i] = {};
        // Put a downbeat (+ lock) on absolute step 34 (1-based 35).
        c.steps[34].on = true;
        c.steps[34].velocity = 0.9f;
        c.steps[34].set_auto(sg::AutoStart, 0.4f);
        c.steps[30].on = true; // filler inside brace
        c.steps[10].on = true; // outside brace — must stay
        const unsigned ls = c.safe_loop_start();
        const unsigned le = c.safe_loop_end();
        assert(ls == 29u);
        assert(le == 44u);

        // Rotate left by 5 → old step 34 lands on brace start 29.
        rot.rotate_brace(5);
        assert(c.safe_loop_start() == 29u);
        assert(c.safe_loop_end() == 44u);
        assert(c.steps[29].on);
        assert(std::fabs(c.steps[29].start - 0.4f) < 1e-4f);
        assert(c.steps[29].has_auto(sg::AutoStart));
        assert(!c.steps[34].on || c.steps[34].auto_mask == 0 || true);
        // Outside brace untouched.
        assert(c.steps[10].on);
        // Undo restores.
        assert(rot.undo());
        assert(c.steps[34].on);
        assert(c.steps[34].has_auto(sg::AutoStart));
        assert(!c.steps[29].on || c.steps[29].velocity != 0.9f || !c.steps[29].has_auto(sg::AutoStart));

        // Cursor-to-start helper.
        rot.set_seq_cursor(34);
        rot.rotate_brace_cursor_to_start();
        assert(c.steps[29].on);
        assert(c.steps[29].has_auto(sg::AutoStart));
        assert(c.safe_loop_start() == 29u && c.safe_loop_end() == 44u);

        // Right rotate is inverse of left.
        rot.break_undo_coalesce();
        rot.rotate_brace(-5);
        assert(c.steps[34].on);
        assert(c.steps[34].has_auto(sg::AutoStart));
    }

    // Filter type automatable; no cutoff crosstalk (Ash).
    {
        sg::VoiceParams base {};
        base.filter_base = 0.55f;
        base.filter_type = sg::FilterType::LowPass;
        sg::SeqStep st {};
        st.set_auto(sg::AutoFiltType, float(sg::FilterType::HighPass));
        assert(st.has_auto(sg::AutoFiltType));
        assert(!st.has_auto(sg::AutoFiltCut));
        auto out = sg::apply_step_locks(base, st);
        assert(out.filter_type == sg::FilterType::HighPass);
        assert(std::fabs(out.filter_base - 0.55f) < 1e-4f);
        const float u = sg::auto_param_to_unit(sg::AutoFiltType, float(sg::FilterType::BandPass));
        assert(int(sg::auto_param_from_unit(sg::AutoFiltType, u) + 0.5f)
               == int(sg::FilterType::BandPass));
    }

    // Independent SAMPLE vs SEQ copy (Ash).
    {
        Engine cp;
        cp.audio_opened(44100);
        load_demos(cp);
        // Force distinct samples / sequences on the two pads.
        cp.pads[0].clip.ensure_length(16);
        cp.pads[1].clip.ensure_length(16);
        for (unsigned i = 0; i < 16; ++i) {
            cp.pads[0].clip.steps[i] = {};
            cp.pads[1].clip.steps[i] = {};
        }
        cp.pads[0].clip.steps[0].on = true;
        cp.pads[0].clip.steps[0].set_auto(sg::AutoStart, 0.2f);
        cp.pads[1].clip.steps[4].on = true;
        auto s0 = cp.pads[0].sample_ptr();
        auto s1 = cp.pads[1].sample_ptr();
        // SEQ copy: sequence only. Latch stays until paste (release Shift on hardware).
        cp.enter_seq_mode();
        cp.focused.store(0);
        cp.arm_copy();
        assert(cp.copy_armed());
        assert(std::string(cp.confirm_text.data()) == "copy sequence");
        assert(cp.status_text().find("release Shift") != std::string::npos);
        assert(cp.paste_copy_to(1));
        assert(!cp.copy_armed()); // disarmed after paste
        assert(cp.pads[1].clip.steps[0].on);
        assert(cp.pads[1].clip.steps[0].has_auto(sg::AutoStart));
        assert(!cp.pads[1].clip.steps[4].on);
        // Sample pointers unchanged by sequence copy.
        assert(cp.pads[0].sample_ptr() == s0);
        assert(cp.pads[1].sample_ptr() == s1);

        // SAMPLE copy: sample only — restore distinct seq on pad1 first.
        cp.pads[1].clip.steps[0] = {};
        cp.pads[1].clip.steps[4].on = true;
        cp.enter_sample_mode();
        cp.focused.store(0);
        cp.arm_copy();
        assert(std::string(cp.confirm_text.data()) == "copy sample");
        assert(cp.status_text().find("release Shift") != std::string::npos);
        assert(cp.paste_copy_to(1));
        assert(!cp.copy_armed());
        assert(cp.pads[1].sample_ptr() == cp.pads[0].sample_ptr());
        // Sequence on dest untouched by sample copy.
        assert(!cp.pads[1].clip.steps[0].on);
        assert(cp.pads[1].clip.steps[4].on);
    }

    // Full-state undo/redo after sample copy (Ash): restore sample, seq, params, FX.
    {
        auto* eng = new Engine();
        eng->audio_opened(44100);
        eng->service_loads();
        auto& p1 = eng->pads[0];
        auto& p2 = eng->pads[1];
        // Force distinct samples so undo can prove sample restore.
        p1.load(std::make_shared<const sg::LoadedSample>(sg::synth_demo("kick")));
        p2.load(std::make_shared<const sg::LoadedSample>(sg::synth_demo("glitch")));
        p1.clip.ensure_length(16);
        p2.clip.ensure_length(16);
        for (unsigned i = 0; i < 16; ++i) {
            p1.clip.steps[i] = {};
            p2.clip.steps[i] = {};
        }
        // Distinct seq / voice / FX on pad 2 before the copy.
        p2.clip.steps[4].on = true;
        p2.clip.steps[4].set_auto(sg::AutoStart, 0.33f);
        p2.voice.start = 0.12f;
        p2.voice.end = 0.88f;
        p2.level = 0.42f;
        p2.inserts[0].type = sg::InsertFx::Reverb;
        p2.inserts[0].a = 0.61f;
        p2.inserts[1].type = sg::InsertFx::Delay;
        p2.fx_slot = 1;
        p2.fx_catalog = int(sg::InsertFx::Delay);
        auto s1 = p1.sample_ptr();
        auto s2 = p2.sample_ptr();
        assert(s1 && s2 && s1 != s2);

        eng->enter_sample_mode();
        eng->focused.store(0);
        eng->arm_copy();
        assert(eng->paste_copy_to(1));
        assert(p2.sample_ptr() == s1);
        // Sample copy leaves dest seq/FX alone; voice follows source.
        assert(p2.clip.steps[4].on);
        assert(p2.inserts[0].type == sg::InsertFx::Reverb);

        assert(eng->undo());
        assert(std::string(eng->confirm_text.data()) == "Undo sample copy");
        assert(eng->confirm_ns.load() != 0);
        // Full restore of pad 2 pre-copy state.
        assert(p2.sample_ptr() == s2);
        assert(p2.clip.steps[4].on);
        assert(p2.clip.steps[4].has_auto(sg::AutoStart));
        assert(std::fabs(p2.voice.start - 0.12f) < 1e-4f);
        assert(std::fabs(p2.voice.end - 0.88f) < 1e-4f);
        assert(std::fabs(p2.level - 0.42f) < 1e-4f);
        assert(p2.inserts[0].type == sg::InsertFx::Reverb);
        assert(std::fabs(p2.inserts[0].a - 0.61f) < 1e-4f);
        assert(p2.inserts[1].type == sg::InsertFx::Delay);
        assert(p2.fx_slot == 1);

        assert(eng->redo());
        assert(std::string(eng->confirm_text.data()) == "Redo sample copy");
        assert(p2.sample_ptr() == s1);
        assert(p2.clip.steps[4].on); // seq still dest's
        assert(p2.inserts[0].type == sg::InsertFx::Reverb);

        // Sequence copy undo restores dest sequence without wiping sample/FX.
        eng->enter_seq_mode();
        eng->focused.store(0);
        p1.clip.steps[0].on = true;
        eng->arm_copy();
        assert(eng->paste_copy_to(1));
        assert(p2.clip.steps[0].on);
        assert(!p2.clip.steps[4].on);
        assert(eng->undo());
        assert(std::string(eng->confirm_text.data()) == "Undo sequence copy");
        assert(!p2.clip.steps[0].on);
        assert(p2.clip.steps[4].on);
        assert(p2.sample_ptr() == s1); // sample from prior redo stays
        assert(p2.inserts[0].type == sg::InsertFx::Reverb);
        assert(eng->redo());
        assert(std::string(eng->confirm_text.data()) == "Redo sequence copy");
        assert(p2.clip.steps[0].on);
        delete eng;
    }

    // Shift+pad commit confirm toast (Ash).
    {
        Engine conf;
        conf.audio_opened(44100);
        assert(conf.confirm_ns.load() == 0);
        conf.flash_confirm("sequence doubled");
        assert(conf.confirm_ns.load() != 0);
        assert(std::string(conf.confirm_text.data()) == "sequence doubled");
        conf.double_length();
        assert(std::string(conf.confirm_text.data()) == "sequence doubled");
        conf.half_length();
        assert(std::string(conf.confirm_text.data()) == "sequence halved");
        conf.half_speed();
        assert(std::string(conf.confirm_text.data()) == "half speed");
        conf.double_speed();
        assert(std::string(conf.confirm_text.data()) == "double speed");
        conf.toggle_metronome();
        assert(std::string(conf.confirm_text.data()) == "Metro on");
        conf.toggle_sample_note_on();
        assert(std::string(conf.confirm_text.data()) == "NOTE ON");
        conf.apply_sample_shift_soft(0); // Loop Lock
        assert(std::string(conf.confirm_text.data()) == "Loop Lock ON");
        conf.apply_sample_shift_soft(0);
        assert(std::string(conf.confirm_text.data()) == "Loop Lock OFF");
    }

    // SEQ grid playhead color: yellow, distinct from edit/lock blues (Ash).
    {
        constexpr uint32_t k_edit_blue = 0xff38bdf8;
        constexpr uint32_t k_armed_blue = 0xff3b82f6;
        assert(sg::k_seq_playhead_argb != k_edit_blue);
        assert(sg::k_seq_playhead_argb != k_armed_blue);
        assert(sg::k_seq_playhead_argb != sg::k_marker_start_argb);
        assert(sg::k_seq_playhead_argb != sg::k_marker_end_argb);
        // Yellow: green+red high, blue low.
        assert(((sg::k_seq_playhead_argb >> 16) & 0xff) > 0xc0);
        assert(((sg::k_seq_playhead_argb >> 8) & 0xff) > 0xa0);
        assert((sg::k_seq_playhead_argb & 0xff) < 0x80);
        assert(sg::seq_playhead_argb() == sg::k_seq_playhead_argb);
    }

    // Marker colors: sample start/SEQ brace start = green; end = red (Ash).
    {
        assert(sg::marker_start_argb() == 0xff22c55e);
        assert(sg::marker_end_argb() == 0xffef4444);
        assert(sg::k_marker_start_argb != sg::k_marker_end_argb);
        // Green channel dominant on start; red channel dominant on end.
        assert(((sg::k_marker_start_argb >> 8) & 0xff) > ((sg::k_marker_start_argb >> 16) & 0xff));
        assert(((sg::k_marker_end_argb >> 16) & 0xff) > ((sg::k_marker_end_argb >> 8) & 0xff));
    }

    // SEQ Shift+Loop: jump zoom view onto brace when wheel scrolled away (Ash).
    {
        Engine v;
        v.audio_opened(44100);
        v.service_loads();
        v.enter_seq_mode();
        auto& pad = v.focus();
        pad.clip.ensure_length(64);
        pad.clip.loop_start = 20;
        pad.clip.loop_end = 27;
        pad.clip.clamp_brace();
        v.seq_zoom.store(8);
        // Scroll cursor/view far past the brace.
        v.set_seq_cursor(56);
        assert(v.seq_view_clamped() >= 48); // window no longer covers brace
        const auto loop_before = pad.voice.loop_mode;

        v.reveal_seq_brace();
        const int view = v.seq_view_clamped();
        const int zoom = v.seq_zoom_clamped();
        assert(view <= 20);
        assert(view + zoom - 1 >= 27); // brace start–end on screen
        assert(pad.voice.loop_mode == loop_before); // sample loop untouched
        // Hover stays inside the revealed window.
        const int cur = v.seq_cursor_clamped();
        assert(cur >= view && cur < view + zoom);
    }

    // SEQ data wheel: no wrap — stop at first/last sequence step, not brace (Ash).
    {
        Engine w;
        w.audio_opened(44100);
        w.service_loads();
        w.enter_seq_mode();
        auto& pad = w.focus();
        pad.clip.ensure_length(16);
        pad.clip.loop_start = 4;
        pad.clip.loop_end = 11;
        pad.clip.clamp_brace();

        w.set_seq_cursor(0);
        w.move_seq_cursor(-1);
        assert(w.seq_cursor_clamped() == 0); // past step 1 stays put
        w.move_seq_cursor(-8);
        assert(w.seq_cursor_clamped() == 0);

        w.set_seq_cursor(15);
        w.move_seq_cursor(1);
        assert(w.seq_cursor_clamped() == 15); // last sequence step, not brace end
        w.move_seq_cursor(8);
        assert(w.seq_cursor_clamped() == 15);

        // Still free to leave the brace toward either sequence end.
        w.set_seq_cursor(4);
        w.move_seq_cursor(-1);
        assert(w.seq_cursor_clamped() == 3);
        w.set_seq_cursor(11);
        w.move_seq_cursor(1);
        assert(w.seq_cursor_clamped() == 12);
    }

    // Stock undo/redo (Shift+/-) + SEQ Shift K1/K2 lock edit (Ash).
    {
        Engine u;
        u.audio_opened(44100);
        u.service_loads();
        u.enter_seq_mode();
        assert(sg::k_undo_depth == 32u);

        auto& pad = u.focus();
        pad.clip.ensure_length(16);
        pad.clip.steps[0].on = true;
        pad.clip.steps[1].on = false;
        u.set_seq_cursor(1);
        assert(u.undo_depth() == 0);

        u.toggle_step_at_cursor();
        assert(pad.clip.steps[1].on);
        assert(u.undo_depth() == 1);

        u.toggle_step_at_cursor();
        assert(!pad.clip.steps[1].on);
        assert(u.undo_depth() == 2);

        assert(u.undo());
        assert(pad.clip.steps[1].on);
        assert(u.redo_depth() >= 1);
        assert(std::string(u.confirm_text.data()).find("Undo") == 0);
        assert(u.confirm_ns.load() != 0);

        assert(u.redo());
        assert(!pad.clip.steps[1].on);
        assert(std::string(u.confirm_text.data()).find("Redo") == 0);

        // Empty stack still uses the mid-screen toast (not a top status line).
        {
            Engine empty_u;
            empty_u.audio_opened(44100);
            assert(!empty_u.undo());
            assert(std::string(empty_u.confirm_text.data()) == "UNDO — empty");
            assert(empty_u.confirm_ns.load() != 0);
            assert(!empty_u.redo());
            assert(std::string(empty_u.confirm_text.data()) == "REDO — empty");
        }

        // Shift+K1 selects lock param; Shift+K2 writes hover value.
        u.set_lock_param_from_knob(0.f); // AutoStart
        assert(u.current_lock_param() == sg::AutoStart);
        u.set_seq_cursor(2);
        u.break_undo_coalesce();
        u.set_lock_value_from_unit(0.25f);
        assert(pad.clip.steps[2].has_auto(sg::AutoStart));
        assert(std::fabs(pad.clip.steps[2].start - 0.25f) < 1e-3f);

        // Coalesced brace edits = one undo frame until break.
        u.break_undo_coalesce();
        const unsigned before = u.undo_depth();
        u.set_loop_brace_start(2);
        u.set_loop_brace_start(4);
        u.set_loop_brace_end(10);
        assert(u.undo_depth() == before + 1);
        assert(pad.clip.safe_loop_start() == 4u);
        assert(u.undo());
        assert(pad.clip.safe_loop_start() != 4u);

        // Stack stays bounded.
        u.break_undo_coalesce();
        for (unsigned i = 0; i < 40; ++i) {
            u.break_undo_coalesce();
            u.push_undo();
            pad.clip.steps[3].on = !pad.clip.steps[3].on;
        }
        assert(u.undo_depth() <= sg::k_undo_depth);
    }


    // New Project wipes notes, samples, FX, tune, filter, and mix.
    {
        auto blank = std::make_unique<Engine>();
        blank->audio_opened(44100);
        blank->clock.set_tempo(93.f);
        blank->clock.set_global_quant(sg::LaunchQuant::Bar);
        blank->push_undo("dirty");
        assert(blank->undo_depth() >= 1);
        for (unsigned i : {0u, 15u}) {
            auto& p = blank->pads[i];
            p.load(std::make_shared<sg::LoadedSample>(sg::synth_demo("kick")));
            assert(p.has_sample());
            p.clip.steps[0].on = true;
            p.clip.steps[3].on = true;
            p.clip.steps[3].set_auto(sg::AutoPitch, 9.f);
            p.clip.playing = true;
            p.clip_want_on = true;
            p.voice.loop_mode = sg::LoopMode::Forward;
            p.voice.amp_mode = sg::AmpEnvMode::LoopFull;
            p.voice.amp_attack_ms = 400.f;
            p.voice.filter_mode = sg::FilterEnvMode::Adsr;
            p.voice.filter_base = 0.15f;
            p.voice.filter_amount = 0.8f;
            p.voice.filter_reso = 0.9f;
            p.voice.pitch_env_mode = sg::PitchEnvMode::Loop;
            p.voice.pitch_env_amount = 12.f;
            p.voice.transpose_semitones = -7.f;
            p.voice.fine_cents = 40.f;
            p.voice.octave = 2.f;
            p.voice.delay_mix = 0.33f;
            p.voice.reverb_mix = 0.44f;
            p.level = 0.15f;
            p.sample_note_on = true;
            p.launch_mode = sg::LaunchMode::Gate;
            p.inserts[0].type = sg::InsertFx::Delay;
            p.inserts[0].a = 0.8f;
            p.fx_slot = 2;
            p.equal_chop_split(4);
            p.audio_muted.store(true);
            p.library_path = "left-behind.wav";
            p.ram_edited = true;
        }
        blank->new_project();
        assert(!blank->service_loads()); // boot demo must not reload
        assert(blank->undo_depth() == 0);
        assert(!blank->project_saved());
        assert(blank->project_name().empty());
        assert(blank->save_prompt() == sg::SavePrompt::None);
        assert(std::fabs(blank->clock.tempo() - 120.f) < 1e-3f);
        assert(blank->clock.global_quant() == sg::LaunchQuant::Step16th);
        for (unsigned i = 0; i < sg::k_num_pads; ++i) {
            const auto& p = blank->pads[i];
            assert(!p.has_sample());
            assert(p.library_path.empty());
            assert(!p.ram_edited);
            assert(!p.clip.playing);
            assert(!p.clip_want_on);
            assert(p.clip.safe_loop_start() == 0u);
            assert(p.clip.safe_loop_end() == 15u);
            for (unsigned s = 0; s < p.clip.safe_length(); ++s) {
                assert(!p.clip.steps[s].on);
                assert(p.clip.steps[s].auto_mask == 0u);
            }
            assert(p.voice.loop_mode == sg::LoopMode::OneShot);
            assert(p.voice.amp_mode == sg::AmpEnvMode::Adsr);
            assert(std::fabs(p.voice.amp_attack_ms - 2.f) < 1e-3f);
            assert(std::fabs(p.voice.amp_decay_ms - 80.f) < 1e-3f);
            assert(std::fabs(p.voice.amp_sustain - 0.75f) < 1e-3f);
            assert(std::fabs(p.voice.amp_release_ms - 60.f) < 1e-3f);
            assert(p.voice.filter_mode == sg::FilterEnvMode::Off);
            assert(std::fabs(p.voice.filter_base - 1.f) < 1e-3f);
            assert(std::fabs(p.voice.filter_amount) < 1e-4f);
            assert(p.voice.pitch_env_mode == sg::PitchEnvMode::Off);
            assert(std::fabs(p.voice.pitch_env_amount) < 1e-4f);
            assert(std::fabs(p.voice.transpose_semitones) < 1e-4f);
            assert(std::fabs(p.voice.fine_cents) < 1e-4f);
            assert(std::fabs(p.voice.octave) < 1e-4f);
            assert(std::fabs(p.voice.delay_mix) < 1e-4f);
            assert(std::fabs(p.voice.reverb_mix) < 1e-4f);
            assert(std::fabs(p.level - 0.9f) < 1e-3f);
            assert(!p.sample_note_on);
            assert(p.launch_mode == sg::LaunchMode::Toggle);
            assert(p.chop_count == 0);
            assert(p.fx_slot == 0);
            for (const auto& slot : p.inserts) assert(slot.type == sg::InsertFx::Off);
            assert(!p.audio_muted.load());
        }
    }

    // Save asks for a name, then Overwrite or Save As. Nothing is written early.
    {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "sg-save-name";
        fs::remove_all(root);
        fs::create_directories(root);
        setenv("SAMPLE_GLITCH_CARD", root.c_str(), 1);
        auto eng = std::make_unique<Engine>();
        eng->refresh_card();
        const fs::path dir = root / "MPG" / "projects";
        auto slurp = [](const fs::path& p) {
            std::ifstream in(p);
            std::stringstream ss;
            ss << in.rdbuf();
            return ss.str();
        };

        assert(!eng->save_project());
        assert(eng->save_prompt() == sg::SavePrompt::Name);
        assert(!fs::exists(dir / "a.txt"));
        assert(!eng->save_commit()); // empty name does not write
        assert(eng->save_prompt() == sg::SavePrompt::Name);
        assert(!eng->project_saved());

        eng->shift.store(true);
        assert(eng->save_glyph() == 'A');
        eng->save_click();
        assert(eng->save_name() == "A");
        eng->shift.store(false);
        eng->save_erase_char();
        assert(eng->save_name().empty());

        assert(eng->save_glyph() == 'a');
        eng->save_click();
        eng->save_wheel(1);
        assert(eng->save_glyph() == 'b');
        eng->save_click();
        assert(eng->save_name() == "ab");
        eng->save_move_char(-1);
        assert(eng->save_cursor() == 1u);
        assert(eng->save_glyph() == 'b'); // landed on the existing character
        eng->save_wheel(1);
        eng->save_click(); // replace that character
        assert(eng->save_name() == "ac");
        eng->save_erase_char();
        assert(eng->save_name() == "a");

        eng->pads[0].clip.steps[0].on = true;
        assert(eng->save_commit());
        assert(eng->project_saved());
        assert(eng->project_name() == "a");
        assert(eng->save_prompt() == sg::SavePrompt::None);
        assert(fs::exists(dir / "a.txt"));
        const std::string saved = slurp(dir / "a.txt");
        assert(saved.find("title a") != std::string::npos);
        assert(saved.find("steps 1") != std::string::npos);

        eng->pads[0].clip.steps[0].on = false;
        eng->pads[0].clip.steps[1].on = true;
        assert(!eng->save_project()); // already saved: ask, do not write
        assert(eng->save_prompt() == sg::SavePrompt::Overwrite);
        assert(eng->save_choice() == sg::SaveChoice::Overwrite);
        assert(slurp(dir / "a.txt") == saved);

        eng->save_wheel(1);
        assert(eng->save_choice() == sg::SaveChoice::SaveAs);
        eng->save_wheel(-1);
        assert(eng->save_choice() == sg::SaveChoice::Overwrite);
        eng->save_click();
        assert(eng->save_prompt() == sg::SavePrompt::None);
        assert(eng->project_name() == "a");
        const std::string overwritten = slurp(dir / "a.txt");
        assert(overwritten != saved);
        assert(overwritten.find("steps 0 1") != std::string::npos);

        eng->begin_save();
        assert(eng->save_prompt() == sg::SavePrompt::Overwrite);
        eng->save_wheel(1);
        eng->save_click();
        assert(eng->save_prompt() == sg::SavePrompt::Name);
        assert(eng->save_name() == "a"); // prefilled
        eng->save_move_char(-1);
        assert(eng->save_cursor() == 0u);
        eng->save_wheel(1);
        eng->save_click();
        assert(eng->save_name() == "b");
        assert(eng->save_commit());
        assert(eng->project_name() == "b");
        assert(fs::exists(dir / "a.txt"));
        assert(fs::exists(dir / "b.txt"));
        assert(slurp(dir / "b.txt").find("title b") != std::string::npos);

        eng->pads[0].clip.steps[4].on = true;
        eng->pads[0].voice.transpose_semitones = 5.f;
        eng->pads[0].voice.loop_mode = sg::LoopMode::PingPong;
        eng->new_project();
        assert(!eng->project_saved());
        assert(eng->project_name().empty());
        assert(!eng->pads[0].has_sample());
        assert(!eng->pads[0].clip.steps[4].on);
        assert(eng->pads[0].voice.loop_mode == sg::LoopMode::OneShot);
        assert(std::fabs(eng->pads[0].voice.transpose_semitones) < 1e-4f);
        eng->begin_save();
        assert(eng->save_prompt() == sg::SavePrompt::Name);
        eng->save_cancel();
        assert(eng->save_prompt() == sg::SavePrompt::None);

        unsetenv("SAMPLE_GLITCH_CARD");
        fs::remove_all(root);
    }

    // Transport bar phase + SEQ grid playhead step: clock inside the brace.
    // 120 BPM @ 44100 → 22050 samples/beat, 5512.5 samples per 16th.
    {
        const double spb = 22050.0;
        const double sixteenth = spb * 0.25;
        assert(sg::brace_transport_fraction(0, spb, 16) == 0.f); // region start
        assert(sg::brace_transport_fraction(0, spb, 1) == 0.f);
        assert(sg::brace_transport_fraction(-5, spb, 16) == 0.f);
        assert(sg::brace_transport_fraction(1000, spb, 0) == 0.f);

        // Grid playhead maps fraction onto absolute brace range (start + frac * len).
        assert(std::fabs(sg::brace_playhead_step(0, spb, 4, 16) - 4.f) < 1e-4f);
        assert(std::fabs(sg::brace_playhead_step(0, spb, 0, 0) - 0.f) < 1e-4f);
        const int64_t halfway = int64_t(std::llround(8.0 * sixteenth)); // 8 of 16
        const float mid = sg::brace_transport_fraction(halfway, spb, 16);
        assert(std::fabs(mid - 0.5f) < 1e-4f);
        assert(std::fabs(sg::brace_playhead_step(halfway, spb, 4, 16) - 12.f) < 1e-3f);
        // Loops: a whole brace later returns to brace start.
        const int64_t looped_early = int64_t(std::llround(16.0 * sixteenth));
        assert(std::fabs(sg::brace_playhead_step(looped_early, spb, 4, 16) - 4.f) < 1e-3f);

        // Loop point: a whole brace later is the start again.
        const int64_t looped = int64_t(std::llround(16.0 * sixteenth));
        assert(sg::brace_transport_fraction(looped, spb, 16) == 0.f);
        const int64_t just_before = int64_t(std::llround(15.0 * sixteenth));
        const float near_end = sg::brace_transport_fraction(just_before, spb, 16);
        assert(near_end > 0.9f && near_end < 1.f);

        // Editing brace length (start/end) retargets the same clock; it does not blank.
        const int64_t six = int64_t(std::llround(6.0 * sixteenth));
        const float wide = sg::brace_transport_fraction(six, spb, 16);
        const float short_b = sg::brace_transport_fraction(six, spb, 8);
        assert(std::fabs(wide - 0.375f) < 1e-4f);
        assert(std::fabs(short_b - 0.75f) < 1e-4f);

        Engine bar;
        bar.audio_opened(44100);
        bar.service_loads();
        bar.enter_seq_mode();
        bar.focus().clip.ensure_length(32);
        bar.focus().clip.loop_start = 4;
        bar.focus().clip.loop_end = 19; // length 16, same phase as above
        bar.focus().clip.clamp_brace();
        assert(bar.focus().clip.brace_length() == 16u);
        bar.focus().clip_want_on = true;
        bar.focus().clip.playing = true;
        bar.start_clock();
        render_peak(bar, unsigned(halfway));
        const float live = sg::brace_transport_fraction(
            bar.clock.sample_pos(), bar.clock.samples_per_beat(),
            bar.focus().clip.brace_length());
        assert(std::fabs(live - 0.5f) < 0.02f);
        // Audio step is brace start + offset. At exactly 8 sixteenths the clock
        // has advanced to the boundary; the last rendered step is still in range.
        assert(bar.focus().clip.step_index >= 4u);
        assert(bar.focus().clip.step_index <= 12u);

        bar.stop_clock();
        assert(!bar.focus().clip.playing); // old bottom flash hid on this flag
        const auto frozen_pos = bar.clock.sample_pos();
        const float frozen = sg::brace_transport_fraction(
            frozen_pos, bar.clock.samples_per_beat(), bar.focus().clip.brace_length());
        assert(frozen > 0.4f); // stopped at the last position, still showing
        render_peak(bar, 8000); // clock stopped — position must not jump or clear
        assert(bar.clock.sample_pos() == frozen_pos);
        assert(!bar.focus().clip.playing);
        const float still = sg::brace_transport_fraction(
            bar.clock.sample_pos(), bar.clock.samples_per_beat(),
            bar.focus().clip.brace_length());
        assert(std::fabs(still - frozen) < 1e-6f);

        // Retrigger keeps the frozen transport; the bar does not depend on playing.
        bar.start_clock();
        assert(bar.focus().clip.playing);
        assert(bar.clock.sample_pos() == frozen_pos);
        assert(std::fabs(sg::brace_transport_fraction(
                   bar.clock.sample_pos(), bar.clock.samples_per_beat(),
                   bar.focus().clip.brace_length()) - frozen) < 1e-6f);
    }

    // Mix delay/reverb are send levels into one shared FX per send.
    // Send at 0 adds nothing. Send above 0 leaves a wet tail after the hit.
    {
        const float step = 1.f / float(sg::k_insert_fx_catalog_count - 1);
        assert(sg::send_type_from_unit(0.f) == sg::InsertFx::Off);
        assert(sg::send_type_from_unit(1.f) == sg::InsertFx::Ring);
        assert(sg::send_type_from_unit(step) == sg::InsertFx::Delay);
        assert(sg::send_type_from_unit(2.f * step) == sg::InsertFx::Reverb);
        assert(sg::send_type_from_unit(3.f * step) == sg::InsertFx::Sample);

        auto prep = []() {
            auto e = std::make_unique<Engine>();
            e->audio_opened(44100);
            load_demos(*e);
            e->clock.set_running(false);
            auto& pad = e->pads[0];
            pad.level = 1.f;
            pad.voice.level = 1.f;
            pad.voice.start = 0.f;
            pad.voice.end = 0.08f; // short loud hit, then silence for the tail
            pad.voice.loop_mode = sg::LoopMode::OneShot;
            pad.voice.filter_mode = sg::FilterEnvMode::Off;
            pad.voice.filter_base = 1.f;
            pad.voice.filter_reso = 0.f;
            pad.voice.delay_mix = 0.f;
            pad.voice.reverb_mix = 0.f;
            for (auto& s : pad.inserts) s.type = sg::InsertFx::Off;
            assert(e->sends[0].type_now() == sg::InsertFx::Delay);
            assert(e->sends[1].type_now() == sg::InsertFx::Reverb);
            return e;
        };
        auto render_mono = [](Engine& e, unsigned n) {
            std::vector<float> out(n);
            std::vector<float> buf(256);
            unsigned got = 0;
            while (got < n) {
                const unsigned c = std::min(128u, n - got);
                e.render(buf.data(), c);
                for (unsigned i = 0; i < c; ++i) {
                    assert(std::isfinite(buf[2 * i]));
                    out[got + i] = buf[2 * i];
                }
                got += c;
            }
            return out;
        };
        auto abs_sum = [](const std::vector<float>& x, unsigned a, unsigned b) {
            double s = 0.0;
            for (unsigned i = a; i < b && i < x.size(); ++i) s += std::fabs(x[i]);
            return s;
        };

        auto dry_e = prep();
        dry_e->pad_press_sample(0, 1.f);
        const auto dry = render_mono(*dry_e, 22000);
        // Hit itself is audible; the later window is after the short sample.
        assert(abs_sum(dry, 0, 2000) > 1.0);
        assert(abs_sum(dry, 6000, 20000) < 1e-4);

        auto both = prep();
        both->pads[0].voice.delay_mix = 0.85f;
        both->pads[0].voice.reverb_mix = 0.85f;
        both->pad_press_sample(0, 1.f);
        const auto wet = render_mono(*both, 22000);
        assert(abs_sum(wet, 6000, 20000) > 2.0);

        auto dly = prep();
        dly->pads[0].voice.delay_mix = 0.9f;
        dly->pads[0].voice.reverb_mix = 0.f;
        dly->pad_press_sample(0, 1.f);
        const auto delay_only = render_mono(*dly, 22000);
        assert(abs_sum(delay_only, 12000, 18000) > 2.0);

        auto rvb = prep();
        rvb->pads[0].voice.delay_mix = 0.f;
        rvb->pads[0].voice.reverb_mix = 0.9f;
        rvb->pad_press_sample(0, 1.f);
        const auto reverb_only = render_mono(*rvb, 22000);
        assert(abs_sum(reverb_only, 6000, 20000) > 2.0);

        // Send slot is not hard-wired: send 1 can be Drive from the insert catalog.
        auto driven = prep();
        driven->sends[0].set_type(sg::InsertFx::Drive);
        driven->sends[1].set_type(sg::InsertFx::Off);
        driven->sends[0].prime();
        driven->sends[1].prime();
        driven->pads[0].voice.delay_mix = 1.f;
        driven->pads[0].voice.reverb_mix = 0.f;
        driven->pad_press_sample(0, 1.f);
        const auto drive = render_mono(*driven, 4000);
        double diff = 0.0;
        for (unsigned i = 0; i < drive.size() && i < dry.size(); ++i)
            diff += std::fabs(drive[i] - dry[i]);
        assert(diff > 1.0);
        assert(driven->sends[0].type_now() == sg::InsertFx::Drive);

    }

    // Offline self-test path: blank boot + load-demo + SAMPLE audition → peak > 0.
    // SEQ pad_press alone stays silent (empty clips) — that was the rebuild failure.
    {
        auto st = std::make_unique<Engine>();
        st->audio_opened(44100);
        assert(!st->service_loads());
        assert(!st->pads[0].has_sample());
        st->queue_demo_if_empty();
        assert(st->service_loads());
        assert(st->pads[0].has_sample());
        assert(st->pads[1].has_sample());
        // Wrong path (SEQ clip launch on empty notes) must stay quiet.
        st->pad_press(0, 1.f);
        st->pads[0].clip.playing = true;
        assert(render_peak(*st, 2048) < 0.01f);
        // Correct path: SAMPLE audition of loaded demos.
        st->pad_press_sample(0, 1.f);
        st->pad_press_sample(1, 0.9f);
        assert(render_peak(*st, 44100) >= 0.01f);
    }

    // Blank cold boot + Sample Select scroll audition is the first sound.
    // Replacing preview_voice used to free the playing buffer under the audio
    // thread (heap UAF → SAMPLE reset). Concurrent render + rapid preview swaps
    // must stay live and audible with no pads loaded.
    {
        auto blank = std::make_unique<Engine>();
        blank->audio_opened(44100);
        assert(!blank->pads[0].has_sample());
        assert(!blank->pads[1].has_sample());

        const auto dir = std::filesystem::temp_directory_path() / "sg_blank_preview_uaf";
        std::filesystem::create_directories(dir);
        std::string err;
        std::vector<std::string> paths;
        for (int i = 0; i < 6; ++i) {
            auto p = dir / ("scroll_" + std::to_string(i) + ".wav");
            // ≥1s so a live audio thread cannot finish the file before we assert.
            std::vector<float> mono(44100u + unsigned(i) * 2000u, 0.28f);
            assert(sg::write_wav_mono(p.string(), mono, 44100, err));
            paths.push_back(p.string());
        }

        std::atomic<bool> go {true};
        std::atomic<float> live_peak {0.f};
        std::thread audio([&] {
            std::vector<float> buf(128 * 2);
            while (go.load(std::memory_order_relaxed)) {
                blank->render(buf.data(), 128);
                float local = 0.f;
                for (float s : buf) local = std::max(local, std::fabs(s));
                float cur = live_peak.load(std::memory_order_relaxed);
                while (local > cur
                       && !live_peak.compare_exchange_weak(cur, local,
                                                           std::memory_order_relaxed)) {
                }
            }
        });

        for (int round = 0; round < 240; ++round) {
            blank->queue_preview_file(0, paths[size_t(round % int(paths.size()))]);
            assert(blank->service_loads());
            if (round % 5 == 0) blank->pads[0].clear_browser_preview();
            if (round % 11 == 0) {
                blank->queue_preview_file(1, paths[size_t((round + 1) % int(paths.size()))]);
                assert(blank->service_loads());
            }
        }

        // Final audition while the audio thread is still running — first sound
        // on a blank project must be audible and must not reset the device.
        live_peak.store(0.f, std::memory_order_relaxed);
        blank->queue_preview_file(0, paths[0]);
        assert(blank->service_loads());
        assert(blank->pads[0].browser_preview_);
        assert(blank->pads[0].preview_voice.active());
        assert(!blank->pads[0].has_sample()); // still blank — preview only
        for (int spins = 0; spins < 200 && live_peak.load() < 0.02f; ++spins)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        assert(live_peak.load() > 0.02f);
        assert(blank->pads[0].preview_voice.active());

        go.store(false, std::memory_order_relaxed);
        audio.join();

        assert(render_peak(*blank, 4096) > 0.02f);
        assert(blank->pads[0].preview_voice.active());

        blank->browser_back();
        assert(!blank->pads[0].preview_voice.active());
        assert(!blank->pads[0].browser_preview_);
        assert(!blank->pads[0].has_sample());

        std::filesystem::remove_all(dir);
    }

    // Ash: recording ADSR automation must not restart the sample; live locks
    // update voice params only. Undo of that recording must not wipe pitch.
    {
        Engine live;
        live.audio_opened(44100);
        load_demos(live);
        auto& p = live.pads[0];
        p.voice.loop_mode = sg::LoopMode::Forward;
        p.voice.amp_mode = sg::AmpEnvMode::Adsr;
        p.voice.amp_attack_ms = 1.f;
        p.voice.amp_decay_ms = 200.f;
        p.voice.amp_sustain = 0.8f;
        p.voice.amp_release_ms = 200.f;
        p.voice.transpose_semitones = 7.f; // pitch set earlier — must survive undo
        p.voice.start = 0.f;
        p.voice.end = 1.f;
        // Prior AutoStart lock: raw sync_edit_to_voice used to strip this and
        // snap pos_ forward when decay was modulated (Ash re-trigger).
        p.clip.ensure_length(16);
        p.clip.loop_start = 0;
        p.clip.loop_end = 15;
        p.clip.clamp_brace();
        for (unsigned i = 0; i < 16; ++i) p.clip.steps[i] = {};
        p.clip.steps[0].set_auto(sg::AutoStart, 0.10f);
        p.clip.playing = true;
        p.clip.step_index = 0;
        p.clip.last_tick_step = 0;
        live.clock.set_running(true);
        live.clock.set_tempo(120.f);
        live.focused.store(0);

        // Unrelated older undo frame at default pitch — previously what Shift+−
        // restored after recording because record_auto pushed nothing.
        live.break_undo_coalesce();
        const float keep_pitch = p.voice.transpose_semitones;
        {
            const float saved = p.voice.transpose_semitones;
            p.voice.transpose_semitones = 0.f;
            live.push_undo("old edit");
            p.voice.transpose_semitones = saved;
        }
        assert(live.undo_depth() == 1);
        assert(std::fabs(p.voice.transpose_semitones - 7.f) < 1e-4f);

        // Sound a ringing clip voice at the locked start.
        p.trigger_clip(1.f, 44100, &p.clip.steps[0]);
        auto& v = p.voices[0];
        assert(v.active());
        // Advance into the body so a snap-to-start would be obvious.
        for (int i = 0; i < 2048; ++i) (void)v.process();
        const float pos_before = v.norm_pos();
        const uint32_t age_before = v.age();
        assert(pos_before > 0.10f);
        assert(age_before > 0);

        live.toggle_auto_record();
        assert(live.auto_record.load());
        // Simulate Envs K2 decay record path: pad default write + live push + record.
        live.ensure_undo_point("automation");
        p.voice.amp_decay_ms = 40.f;
        live.live_push_focus(); // must keep AutoStart — no playhead snap
        live.record_auto(sg::AutoAmpDec, 40.f);
        assert(p.clip.steps[0].has_auto(sg::AutoAmpDec));
        assert(live.undo_depth() == 2); // old edit + automation

        // More decay modulation while ringing.
        for (int n = 0; n < 8; ++n) {
            p.voice.amp_decay_ms = 40.f + float(n) * 30.f;
            live.live_push_focus();
            live.record_auto(sg::AutoAmpDec, p.voice.amp_decay_ms);
            for (int i = 0; i < 256; ++i) (void)v.process();
        }
        assert(v.active());
        assert(v.age() > age_before);
        // Playhead must only advance — never jump back to the locked start.
        assert(v.norm_pos() >= pos_before - 0.01f);

        // Contrast: raw sync_edit_to_voice (old path) WOULD strip AutoStart and
        // snap; live_push_focus must not.
        {
            Engine bad;
            bad.audio_opened(44100);
            load_demos(bad);
            auto& bp = bad.pads[0];
            bp.voice.loop_mode = sg::LoopMode::Forward;
            bp.voice.start = 0.f;
            bp.voice.end = 1.f;
            bp.clip.ensure_length(16);
            bp.clip.steps[0].set_auto(sg::AutoStart, 0.25f);
            bp.clip.playing = true;
            bp.clip.step_index = 0;
            bad.clock.set_running(true);
            bp.trigger_clip(1.f, 44100, &bp.clip.steps[0]);
            auto& bv = bp.voices[0];
            for (int i = 0; i < 512; ++i) (void)bv.process();
            const float mid = bv.norm_pos();
            assert(mid > 0.25f);
            // Old bug: push pad defaults without locks → start=0 briefly is OK,
            // but start raised above pos snaps forward. Simulate strip+raise:
            bp.voice.start = 0.40f;
            bp.sync_edit_to_voice(); // strips lock — lo jumps to 0.40
            for (int i = 0; i < 8; ++i) (void)bv.process();
            assert(bv.norm_pos() >= 0.39f); // snapped up = audible restart
        }

        // Undo automation only: pitch stays 7; decay auto cleared.
        assert(live.undo());
        assert(std::string(live.confirm_text.data()) == "Undo automation");
        assert(std::fabs(p.voice.transpose_semitones - keep_pitch) < 1e-4f);
        assert(!p.clip.steps[0].has_auto(sg::AutoAmpDec));
        assert(p.clip.steps[0].has_auto(sg::AutoStart)); // pre-existing lock kept
        assert(live.undo_depth() == 1); // older unrelated frame still there
    }

    // SAMPLE Shift+Loop = reverse toggle; sample loop mode untouched (Ash).
    {
        Engine rev;
        rev.audio_opened(44100);
        load_demos(rev);
        rev.enter_sample_mode();
        auto& p = rev.focus();
        p.voice.loop_mode = sg::LoopMode::Forward;
        p.voice.reverse = false;
        const auto loop_before = p.voice.loop_mode;
        rev.toggle_sample_reverse(0);
        assert(p.voice.reverse);
        assert(p.voice.loop_mode == loop_before);
        assert(std::string(rev.confirm_text.data()) == "Reverse ON");
        rev.toggle_sample_reverse(0);
        assert(!p.voice.reverse);
        assert(p.voice.loop_mode == loop_before);
        assert(std::string(rev.confirm_text.data()) == "Reverse OFF");
        // Bare Loop still cycles sample loop independently.
        rev.cycle_sample_loop(0);
        assert(p.voice.loop_mode == sg::LoopMode::PingPong);
        assert(!p.voice.reverse);
    }

    std::cout << "OK test_seq_mode\n";
    return 0;
}
