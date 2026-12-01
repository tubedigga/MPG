// SPDX-License-Identifier: AGPL-3.0-only
// Host tests: SAMPLE/SEQ modes, wheel note entry, Erase, keep-playing, locks.
#include "sample_glitch/engine.h"
#include <atomic>
#include <cassert>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

using sg::Engine;
using sg::PadPage;
using sg::PrimaryMode;
using sg::SampleSub;
using sg::SeqSub;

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
    assert(std::string(sg::sample_sub_label(SampleSub::Filter)) == "FILT");
    assert(sg::page_for_sample_sub(SampleSub::Env) == PadPage::Envs);
    assert(sg::sample_soft_choice(0, 0) == SampleSub::Trim);
    assert(sg::sample_soft_choice(1, 0) == SampleSub::Filter);

    // Deprecated cycle helper still compiles.
    assert(sg::cycle_focus_page(PadPage::Trim) == PadPage::Pitch);

    {
        sg::ClipLane lane;
        lane.length = 0;
        lane.toggle_step(0, 0.8f);
        assert(lane.safe_length() >= 1);
        lane.half_speed();
        assert(lane.safe_length() >= 2);
        lane.double_speed();
    }

    Engine engine;
    engine.audio_opened(44100);
    engine.service_loads();

    // Primary SAMPLE / SEQ remodel.
    engine.enter_sample_mode();
    assert(engine.in_sample_mode());
    assert(sg::PadPage(engine.page.load()) == PadPage::Trim);
    engine.apply_sample_soft(1); // ENV
    assert(sg::SampleSub(engine.sample_sub.load()) == SampleSub::Env);
    engine.flip_sample_soft_bank();
    engine.apply_sample_soft(0); // FILT
    assert(sg::SampleSub(engine.sample_sub.load()) == SampleSub::Filter);

    engine.enter_seq_mode();
    assert(engine.in_seq_mode());
    assert(sg::PadPage(engine.page.load()) == PadPage::Sequencer);

    // Wheel press path: toggle note at cursor.
    engine.seq_cursor.store(2);
    engine.focus().clip.ensure_length(16);
    engine.focus().clip.steps[2] = {};
    engine.toggle_step_at_cursor();
    assert(engine.focus().clip.steps[2].on);
    engine.toggle_step_at_cursor();
    assert(!engine.focus().clip.steps[2].on);

    // Erase hovered step.
    engine.toggle_step_at_cursor();
    assert(engine.focus().clip.steps[2].on);
    engine.erase_step_at_cursor();
    assert(!engine.focus().clip.steps[2].on);

    // Erase+Seq clear lane.
    engine.focus().clip.steps[0].on = true;
    engine.focus().clip.steps[5].on = true;
    engine.clear_focused_lane();
    assert(!engine.focus().clip.steps[0].on);
    assert(!engine.focus().clip.steps[5].on);

    // Sample select without trigger — voices stay inactive.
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
    }

    // Each pad own sequencer + keep-playing across mode/sub changes.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.clock.set_running(true);
        ux.pads[0].clip.playing = true;
        ux.pads[0].clip_want_on = true;
        ux.pads[0].clip.steps[0].on = true;
        ux.pads[1].clip.ensure_length(16);
        ux.pads[1].clip.steps[3].on = true;
        ux.enter_seq_mode();
        assert(ux.pads[0].clip.playing);
        ux.select_pad(1);
        assert(ux.focused.load() == 1);
        assert(ux.pads[0].clip.playing);
        assert(ux.pads[1].clip.steps[3].on);
        ux.enter_sample_mode();
        assert(ux.pads[0].clip.playing);
        ux.set_sample_sub(SampleSub::Pitch);
        assert(ux.pads[0].clip.playing);
        ux.enter_filter_page();
        assert(ux.pads[0].clip.playing);
        ux.enter_seq_mode();
        assert(ux.pads[0].clip.playing);
        ux.half_length();
        assert(ux.pads[0].clip.playing);
        assert(sg::PadPage(ux.page.load()) == PadPage::Sequencer);
        ux.half_speed();
        ux.double_speed();
        assert(ux.pads[0].clip.playing);
        float p = render_peak(ux, 8192);
        assert(std::isfinite(p));
    }

    // Zoom/scroll kept.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.enter_seq_mode();
        ux.set_seq_zoom_from_knob(0.f);
        assert(ux.seq_zoom_clamped() <= 8);
        ux.nudge_seq_zoom(1);
        ux.move_seq_cursor(3);
        ux.follow_seq_view();
        assert(ux.seq_cursor_clamped() >= 0);
    }

    // Step locks + extreme pitch + brace.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.clock.set_running(true);
        ux.pads[0].clip.playing = true;
        ux.pads[0].clip.loop_start = 0;
        ux.pads[0].clip.loop_end = 3;
        ux.pads[0].clip.clamp_brace();
        assert(ux.pads[0].clip.brace_length() == 4);
        ux.arm_lock_step_at_cursor();
        assert(ux.lock_step.load() >= 0);
        ux.pads[0].voice.transpose_semitones = 0.f;
        for (int i = 0; i < 80; ++i) ux.nudge_edit(2, 1.f);
        assert(ux.pads[0].voice.transpose_semitones >= 71.f);
        auto& st = ux.pads[0].clip.steps[0];
        st.on = true;
        st.lock_pitch = true;
        st.pitch = -36.f;
        auto locked = sg::apply_step_locks(ux.pads[0].voice, st);
        assert(locked.transpose_semitones == -36.f);
        float p = render_peak(ux, 8192);
        assert(std::isfinite(p));
        assert(p > 0.0001f);
    }

    // Concurrent audio + cursor (keep-playing).
    {
        Engine race;
        race.audio_opened(44100);
        race.service_loads();
        race.enter_seq_mode();
        race.focused.store(1);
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
            race.nudge_edit(2, (i % 2) ? 1.f : -1.f);
            if (i % 100 == 0) race.toggle_step_at_cursor();
            if (i % 150 == 0) race.erase_step_at_cursor();
        }
        go.store(false);
        audio.join();
        assert(race.pads[0].clip.playing);
    }

    std::cout << "OK test_seq_mode\n";
    return 0;
}
