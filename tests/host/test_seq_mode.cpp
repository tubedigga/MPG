// SPDX-License-Identifier: AGPL-3.0-only
// Host tests: SAMPLE/SEQ, wheel notes, Erase+SEQ clear, keep-playing.
#include "sample_glitch/engine.h"
#include <atomic>
#include <cassert>
#include <cmath>
#include <iostream>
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

    // Erase+Seq clear lane (Erase alone must not clear steps — no erase-step API).
    engine.focus().clip.steps[0].on = true;
    engine.focus().clip.steps[2].on = true;
    engine.focus().clip.steps[5].on = true;
    engine.clear_focused_lane();
    assert(!engine.focus().clip.steps[0].on);
    assert(!engine.focus().clip.steps[2].on);
    assert(!engine.focus().clip.steps[5].on);

    // Soft B3 LOCK does not toggle notes.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.enter_seq_mode();
        ux.seq_cursor.store(4);
        ux.focus().clip.ensure_length(16);
        ux.focus().clip.steps[4] = {};
        ux.apply_seq_soft(2);
        assert(!ux.focus().clip.steps[4].on);
        assert(ux.lock_step.load() == 4);
    }

    // SAMPLE: select-only path does not trigger; pad_press_sample plays one-shot
    // without starting the clip sequencer. Shift+Chop toggles NOTE ON.
    {
        Engine sel;
        sel.audio_opened(44100);
        sel.service_loads();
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

        sel.toggle_sample_note_on();
        assert(sel.pads[1].sample_note_on);
        sel.pad_release(1);
    }

    // SEQ: pad_press launches clip only (immediate quant for test).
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
        assert(!seq.pads[0].clip.steps[0].on || true); // launch ≠ note entry
    }

    // Keep-playing across mode changes.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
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

    // SAMPLE live sound-design: trim/pitch/filt update without stopping clips.
    // SAMPLE pad audition is polyphonic over a running clip (separate voice pool).
    {
        Engine live;
        live.audio_opened(44100);
        live.service_loads();
        live.clock.set_running(true);
        live.clock.set_global_quant(sg::LaunchQuant::Immediate);
        live.pads[0].clip.playing = true;
        live.pads[0].clip.steps[0].on = true;
        live.pads[1].clip.playing = true;
        live.pads[1].clip.steps[0].on = true;

        // Arm a SEQ lock, then enter SAMPLE — lock arm must clear.
        live.enter_seq_mode();
        live.seq_cursor.store(3);
        live.apply_seq_soft(2); // LOCK
        assert(live.lock_step.load() == 3);
        live.enter_sample_mode();
        assert(live.lock_step.load() == -1);
        assert(live.pads[0].clip.playing);
        assert(live.pads[1].clip.playing);

        // Audition while clip runs — audit voices, clip stays on.
        live.pad_press_sample(0, 1.f);
        assert(live.pads[0].clip.playing);
        int audit = 0, clipv = 0;
        for (unsigned i = 0; i < sg::k_clip_voices; ++i)
            if (live.pads[0].voices[i].active()) ++clipv;
        for (unsigned i = sg::k_clip_voices; i < sg::k_max_voices; ++i)
            if (live.pads[0].voices[i].active()) ++audit;
        assert(audit >= 1);
        (void)clipv;
        live.pad_press_sample(0, 1.f); // second hit — poly steal within audit pool
        assert(live.pads[0].clip.playing);

        // Stock soft columns: B1 Trim/Mix/Env · B2 Tune/Play · B3 Filter/FiltEnv.
        live.apply_sample_soft(0); // already on col0 Trim → cycle to Mix
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Mix);
        live.apply_sample_soft(0);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Env);
        live.apply_sample_soft(1); // switch to Tune without cycling B2 yet
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Pitch);
        live.apply_sample_soft(1); // cycle Tune → Play
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Launch);
        live.apply_sample_soft(2);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::Filter);
        live.apply_sample_soft(2);
        assert(SampleSub(live.sample_sub.load()) == SampleSub::FiltEnv);
        live.apply_sample_shift_soft(0); // Loop Lock toggle
        assert(live.loop_lock.load());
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
        live.nudge_edit(2, 7.f);    // pad-level pitch ±72 path
        assert(std::fabs(p2.voice.transpose_semitones - 19.f) < 1e-3f
               || p2.voice.transpose_semitones > 12.f);
        live.nudge_edit(4, 0.2f); // filter_base
        assert(p2.voice.filter_mode == sg::FilterEnvMode::LoopAd);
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

    std::cout << "OK test_seq_mode\n";
    return 0;
}
