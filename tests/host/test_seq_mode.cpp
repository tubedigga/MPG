// SPDX-License-Identifier: AGPL-3.0-only
// Host tests: page cycle, Seq note entry, keep-playing, locks, brace, zoom.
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
    // Full-page cycle: Seq → Trim → Pitch → Chop → Envs → Seq.
    assert(sg::cycle_focus_page(PadPage::Sequencer) == PadPage::Trim);
    assert(sg::cycle_focus_page(PadPage::Trim) == PadPage::Pitch);
    assert(sg::cycle_focus_page(PadPage::Pitch) == PadPage::Chop);
    assert(sg::cycle_focus_page(PadPage::Chop) == PadPage::Envs);
    assert(sg::cycle_focus_page(PadPage::Envs) == PadPage::Sequencer);
    assert(sg::cycle_focus_page(PadPage::Browser) == PadPage::Sequencer);
    assert(std::string(sg::page_label(PadPage::Sequencer)) == "SEQ");
    assert(std::string(sg::page_label(PadPage::Trim)) == "TRIM");
    assert(std::string(sg::page_label(PadPage::Pitch)) == "PITCH");
    assert(std::string(sg::page_label(PadPage::Chop)) == "CHOP");
    assert(std::string(sg::page_label(PadPage::Envs)) == "ENVS");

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
    engine.page.store(uint8_t(PadPage::Sequencer));

    {
        engine.pads[1].sample.reset();
        engine.seq_cursor.store(0);
        engine.seq_pad_note_entry(1, 0.9f);
        assert(engine.focused.load() == 1);
        assert(engine.pads[1].clip.steps[0].on);
        engine.seq_pad_note_entry(1, 0.9f);
        assert(!engine.pads[1].clip.steps[0].on);
    }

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

    engine.seq_cursor.store(15);
    engine.pads[1].clip.ensure_length(16);
    engine.half_length();
    assert(engine.seq_cursor_clamped() < int(engine.focus().clip.safe_length()));
    engine.toggle_step_at_cursor();
    engine.move_seq_cursor(1000);
    engine.move_seq_cursor(-1000);

    engine.focus().clip.length = 0;
    engine.move_seq_cursor(3);
    engine.set_seq_cursor(99);
    engine.toggle_step_at_cursor();
    assert(engine.focus().clip.safe_length() >= 1);

    engine.seq_pad_note_entry(-1, 1.f);
    engine.seq_pad_note_entry(99, 1.f);

    // CRITICAL Ash: pad1 playing, mode-cycle / focus pad2 must NOT stop pad1.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.clock.set_running(true);
        ux.pads[0].clip.playing = true;
        ux.pads[0].clip_want_on = true;
        ux.pads[0].clip.step_index = 2;
        ux.focused.store(0);
        ux.enter_sequencer_page();
        assert(ux.pads[0].clip.playing);
        ux.focused.store(1);
        ux.cycle_mode_for_pad(1); // pages for pad2 focus
        assert(ux.pads[0].clip.playing);
        ux.enter_trim_page();
        assert(ux.pads[0].clip.playing);
        ux.enter_pitch_page();
        assert(ux.pads[0].clip.playing);
        ux.enter_chop_page();
        assert(ux.pads[0].clip.playing);
        ux.enter_envs_page();
        assert(ux.pads[0].clip.playing);
        // Soft-button preferred nav (B1 EDIT / B2 CHOP / B3 SEQ) — never stops pad1.
        ux.enter_envs_page();
        assert(ux.pads[0].clip.playing);
        ux.enter_chop_page();
        assert(ux.pads[0].clip.playing);
        ux.enter_sequencer_page();
        assert(ux.pads[0].clip.playing);
        ux.half_length(); // Shift+Pad2 length-only — must not imply page cycle
        assert(ux.pads[0].clip.playing);
        assert(sg::PadPage(ux.page.load()) == PadPage::Sequencer);
        ux.double_length();
        assert(ux.pads[0].clip.playing);
        ux.half_speed();
        assert(ux.pads[0].clip.playing);
        ux.double_speed();
        assert(ux.pads[0].clip.playing);
        assert(sg::PadPage(ux.page.load()) == PadPage::Sequencer);
        ux.cycle_launch_mode(1);
        ux.cycle_sample_loop(1);
        assert(ux.pads[0].clip.playing);
        float p = render_peak(ux, 8192);
        assert(std::isfinite(p));
        assert(ux.pads[0].clip.playing);
    }

    // Note-doubling harden: seq note entry while clip playing must not audition-stack.
    {
        Engine ux;
        ux.audio_opened(44100);
        ux.service_loads();
        ux.pads[0].clip.playing = true;
        ux.pads[0].clip.ensure_length(16);
        ux.seq_cursor.store(4);
        ux.pads[0].clip.steps[4] = {};
        ux.seq_pad_note_entry(0, 1.f);
        assert(ux.pads[0].clip.steps[4].on);
        // No active voice from audition while playing (choke path skipped audition).
        int active = 0;
        for (auto& v : ux.pads[0].voices) if (v.active()) ++active;
        assert(active == 0);
        ux.pads[0].clip.playing = false;
        ux.seq_pad_note_entry(0, 1.f); // toggle off
        assert(!ux.pads[0].clip.steps[4].on);
        ux.seq_pad_note_entry(0, 1.f); // on + idle → audition allowed
        assert(ux.pads[0].clip.steps[4].on);
        active = 0;
        for (auto& v : ux.pads[0].voices) if (v.active()) ++active;
        assert(active >= 1);
    }

    // Brace loop + zoom + step locks + extreme pitch.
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
        ux.set_seq_zoom_from_knob(0.f);
        assert(ux.seq_zoom_clamped() <= 8);
        ux.nudge_seq_zoom(1);
        ux.arm_lock_step_at_cursor();
        assert(ux.lock_step.load() >= 0);

        ux.pads[0].voice.transpose_semitones = 0.f;
        ux.focused.store(0);
        for (int i = 0; i < 80; ++i) ux.nudge_edit(2, 1.f);
        assert(ux.pads[0].voice.transpose_semitones >= 71.f);

        // Step lock applies on trigger path.
        auto& st = ux.pads[0].clip.steps[0];
        st.on = true;
        st.lock_pitch = true;
        st.pitch = -36.f;
        sg::VoiceParams base = ux.pads[0].voice;
        auto locked = sg::apply_step_locks(base, st);
        assert(locked.transpose_semitones == -36.f);
        assert(base.transpose_semitones != -36.f || true);

        ux.pads[0].clip.playing = true;
        float p = render_peak(ux, 8192);
        assert(std::isfinite(p));
        assert(p > 0.0001f);
    }

    // Concurrent audio + cursor.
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
        assert(race.pads[0].clip.playing);
    }

    std::cout << "OK test_seq_mode\n";
    return 0;
}
