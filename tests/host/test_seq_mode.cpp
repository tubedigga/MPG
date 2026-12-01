// SPDX-License-Identifier: AGPL-3.0-only
// Host tests: Shift+pad page cycle, Seq note entry (pad 2), empty/partial lanes.
#include "sample_glitch/engine.h"
#include <atomic>
#include <cassert>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

using sg::Engine;
using sg::PadPage;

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
    // Page cycle: Perform → Seq → Edit → Perform (Seq first for note entry).
    assert(sg::cycle_focus_page(PadPage::Perform) == PadPage::Sequencer);
    assert(sg::cycle_focus_page(PadPage::Sequencer) == PadPage::SampleEdit);
    assert(sg::cycle_focus_page(PadPage::SampleEdit) == PadPage::Perform);
    assert(sg::cycle_focus_page(PadPage::Browser) == PadPage::Sequencer);
    assert(sg::cycle_focus_page(PadPage::Global) == PadPage::Sequencer);

    // Empty / zero-length lane: toggle and wrap must not SIGFPE.
    {
        sg::ClipLane lane;
        lane.length = 0;
        lane.toggle_step(0, 0.8f);
        assert(lane.safe_length() >= 1);
        assert(lane.steps[0].on);
        lane.length = 0;
        assert(lane.wrap_index(99) == 0);
        lane.half();
        lane.double_length();
        assert(lane.safe_length() >= 1);
    }

    Engine engine;
    engine.audio_opened(44100);
    engine.service_loads();
    engine.page.store(uint8_t(PadPage::Sequencer));

    // Ash path: Seq mode + pad 2 note entry (index 1), with and without sample.
    {
        engine.pads[1].sample.reset();
        engine.seq_cursor.store(0);
        engine.seq_pad_note_entry(1, 0.9f);
        assert(engine.focused.load() == 1);
        assert(engine.pads[1].clip.steps[0].on);
        // Second tap clears — still no crash without sample.
        engine.seq_pad_note_entry(1, 0.9f);
        assert(!engine.pads[1].clip.steps[0].on);
    }

    // Reload demos; pad 2 note entry auditions when turning on.
    engine.queue_demo_if_empty();
    engine.service_loads();
    assert(engine.pads[1].sample && engine.pads[1].sample->ok());
    engine.seq_cursor.store(3);
    engine.page.store(uint8_t(PadPage::Sequencer));
    const bool before = engine.pads[1].clip.steps[3].on;
    engine.seq_pad_note_entry(1, 1.f);
    assert(engine.pads[1].clip.steps[3].on == !before);
    float peak = render_peak(engine, 2048);
    if (engine.pads[1].clip.steps[3].on) assert(peak > 0.001f);

    // Stale cursor after half-length: clamp + toggle safe.
    engine.seq_cursor.store(15);
    engine.pads[1].clip.ensure_length(16);
    engine.half_length();
    assert(engine.seq_cursor_clamped() < int(engine.focus().clip.safe_length()));
    engine.toggle_step_at_cursor();
    engine.move_seq_cursor(1000);
    engine.move_seq_cursor(-1000);
    assert(engine.seq_cursor.load() >= 0);
    assert(engine.seq_cursor.load() < int(engine.focus().clip.safe_length()));

    // Wheel/step helpers with forced empty length.
    engine.focus().clip.length = 0;
    engine.move_seq_cursor(3);
    engine.set_seq_cursor(99);
    engine.toggle_step_at_cursor();
    assert(engine.focus().clip.safe_length() >= 1);

    // Out-of-range pad note entry is a no-op.
    engine.seq_pad_note_entry(-1, 1.f);
    engine.seq_pad_note_entry(99, 1.f);

    // Mode cycle simulation then pad-2 entry while clock runs / clip playing.
    engine.page.store(uint8_t(PadPage::Perform));
    auto page = sg::cycle_focus_page(PadPage(engine.page.load()));
    engine.page.store(uint8_t(page)); // Seq first
    assert(PadPage(engine.page.load()) == PadPage::Sequencer);
    engine.pads[1].clip.playing = true;
    engine.clock.set_running(true);
    engine.seq_cursor.store(2);
    engine.seq_pad_note_entry(1, 0.7f);
    peak = render_peak(engine, 4096);
    assert(std::isfinite(peak));

    // Ash hardware repro: pad1 play → Shift+pad2 (focus+Seq) → wheel scroll steps.
    {
        Engine ash;
        ash.audio_opened(44100);
        ash.service_loads();
        ash.pad_press(0, 1.f); // pad 1 plays (toggle clip)
        ash.focused.store(1);
        ash.page.store(uint8_t(sg::cycle_focus_page(PadPage::Perform))); // → Seq
        assert(PadPage(ash.page.load()) == PadPage::Sequencer);
        assert(ash.focused.load() == 1);
        for (int i = 0; i < 64; ++i) {
            ash.move_seq_cursor(1);
            ash.move_seq_cursor(-1);
            ash.move_seq_cursor(7);
            render_peak(ash, 256);
        }
        ash.focus().clip.length = 0;
        ash.move_seq_cursor(3);
        ash.toggle_step_at_cursor();
        assert(std::isfinite(render_peak(ash, 512)));
    }

    // Concurrent audio render + wheel cursor (MIDI/audio race smoke).
    {
        Engine race;
        race.audio_opened(44100);
        race.service_loads();
        race.page.store(uint8_t(PadPage::Sequencer));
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
            if (i % 50 == 0) race.seq_pad_note_entry(1, 0.8f);
        }
        go.store(false);
        audio.join();
    }

    // Ash UX: mode change never stops clip; extreme pitch; loop modes; env/filter.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.clock.set_running(true);
        ux.pads[0].clip.playing = true;
        ux.pads[0].clip.step_index = 4;
        const bool was_playing = ux.pads[0].clip.playing;
        ux.enter_sequencer_page();
        assert(PadPage(ux.page.load()) == PadPage::Sequencer);
        assert(ux.pads[0].clip.playing == was_playing);
        ux.enter_edit_page();
        assert(PadPage(ux.page.load()) == PadPage::SampleEdit);
        assert(ux.pads[0].clip.playing == was_playing);

        assert(std::string(sg::page_label(PadPage::Perform)) == "PERFORM");
        assert(std::string(sg::page_label(PadPage::Sequencer)) == "SEQ");
        assert(std::string(sg::page_label(PadPage::SampleEdit)) == "EDIT");

        // Extreme pitch ±72 via nudge (knob maps the same range).
        ux.pads[0].voice.transpose_semitones = 0.f;
        ux.focused.store(0);
        for (int i = 0; i < 80; ++i) ux.nudge_edit(2, 1.f);
        assert(ux.pads[0].voice.transpose_semitones >= 71.f);
        for (int i = 0; i < 160; ++i) ux.nudge_edit(2, -1.f);
        assert(ux.pads[0].voice.transpose_semitones <= -71.f);

        // Env + filter knobs (nudge indices 3/4/5) engage looping modes.
        ux.nudge_edit(3, 50.f);
        assert(ux.pads[0].voice.amp_mode == sg::AmpEnvMode::LoopAd);
        assert(ux.pads[0].voice.amp_loop_ms >= 50.f);
        ux.nudge_edit(4, -0.2f);
        assert(ux.pads[0].voice.filter_mode == sg::FilterEnvMode::LoopAd);
        ux.nudge_edit(5, 20.f);
        assert(ux.pads[0].voice.filter_loop_ms >= 20.f);

        // Sample loop cycle covers fwd / ping-pong / wrap / scrub.
        ux.pads[0].voice.loop_mode = sg::LoopMode::OneShot;
        ux.cycle_sample_loop(0);
        assert(ux.pads[0].voice.loop_mode == sg::LoopMode::Forward);
        ux.cycle_sample_loop(0);
        assert(ux.pads[0].voice.loop_mode == sg::LoopMode::PingPong);
        ux.cycle_sample_loop(0);
        assert(ux.pads[0].voice.loop_mode == sg::LoopMode::Wrap);
        ux.cycle_sample_loop(0);
        assert(ux.pads[0].voice.loop_mode == sg::LoopMode::Scrub);
        assert(ux.pads[0].voice.loop_length_ms > 0.f);
        assert(std::string(sg::loop_mode_name(sg::LoopMode::PingPong)) == "ping-pong");

        // Audible render after extreme pitch + loopAD env.
        ux.pads[0].clip.playing = true;
        ux.pads[0].voice.transpose_semitones = 36.f;
        float p = render_peak(ux, 8192);
        assert(std::isfinite(p));
        assert(p > 0.0001f);
    }

    std::cout << "OK test_seq_mode\n";
    return 0;
}
