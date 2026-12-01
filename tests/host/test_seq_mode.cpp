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

    // Sample select without trigger.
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

    std::cout << "OK test_seq_mode\n";
    return 0;
}
