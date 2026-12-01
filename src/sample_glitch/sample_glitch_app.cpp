// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_glitch_app.h"
#include "drivers/card_share.h"
#include "runtime/screen.h"
#include "surface/controls.h"
#include "surface/leds.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <string>

SampleGlitchApp::SampleGlitchApp() = default;

void SampleGlitchApp::audio_opened(const AudioFormat& format) {
    engine_.audio_opened(format.rate ? format.rate : audio_rate);
    // Belt-and-suspenders with claims_wheel_push(): never let runtime treat
    // wheel press as stock-return (Ash reboot on boot + press).
    // session() is const Session&; push_exit is a non-mutable atomic in sample-base,
    // so clear it via const_cast (atomic store is thread-safe either way).
    const_cast<Session&>(session()).push_exit.store(false);
    engine_.enter_sample_mode();
}

void SampleGlitchApp::render(const AudioBlock&, AudioBlock& output) {
    float mix[audio_frames * 2];
    engine_.render(mix, audio_frames);
    for (unsigned i = 0; i < audio_frames * 2; ++i)
        output[i] = int32_t(std::clamp(mix[i], -0.95f, 0.95f) * 2147483647.0f);
}

void SampleGlitchApp::handle_wheel_scroll(int delta) {
    if (delta == 0) return;
    auto page = sg::PadPage(engine_.page.load());
    // Seq: wheel = hover step. Seq-hold+wheel = multi-select. Shift/16LVL+wheel = zoom.
    if (page == sg::PadPage::Sequencer || engine_.in_seq_mode()) {
        if (engine_.shift.load() || sixteen_levels_held_) {
            engine_.nudge_seq_zoom(delta > 0 ? 1 : -1);
            return;
        }
        if (seq_held_) {
            engine_.move_seq_cursor_selecting(delta);
            return;
        }
        engine_.clear_seq_selection();
        engine_.move_seq_cursor(delta);
        return;
    }
    if (page == sg::PadPage::Browser) {
        engine_.browser_move(delta);
        return;
    }
    if (page == sg::PadPage::Global) {
        engine_.clock.nudge_tempo(float(delta));
        return;
    }
    // Sample mode: pitch nudge on focused pad.
    engine_.nudge_edit(2, float(delta));
}

void SampleGlitchApp::handle_wheel_press() {
    // Ash: wheel press toggles note. Shift+wheel press = paste (cleaner than Shift+Erase+press).
    if (engine_.in_seq_mode() || sg::PadPage(engine_.page.load()) == sg::PadPage::Sequencer) {
        if (engine_.shift.load()) {
            engine_.paste_seq_at_cursor();
            return;
        }
        engine_.toggle_step_at_cursor();
        return;
    }
    engine_.set_status("wheel press — enter notes on SEQ");
}

void SampleGlitchApp::surface(const SurfaceEvent& event) {
    // Never let a surface handler exception kill the MIDI thread (looks like reboot).
    try {
        if (session().prompting.load()) return;

        if (event.input.kind == SurfaceInput::Kind::Button) {
            if (SurfaceButton(event.input.index) == SurfaceButton::WheelPush && event.input.pressed) {
                handle_wheel_press();
                return;
            }
            handle_button(SurfaceButton(event.input.index), event.input.pressed);
            return;
        }
        if (event.input.kind == SurfaceInput::Kind::Control) {
            handle_control(SurfaceControl(event.input.index), event.input, event.syncing);
            return;
        }
        if (event.pad < 0) return;

        unsigned kind = event.midi.status & 0xf0;
        if (kind == 0x90 && event.midi.value) {
            // Debounce identical pad note-ons (≈35 ms) — stops hardware double-fire.
            constexpr uint64_t k_pad_debounce_ns = 35ull * 1000ull * 1000ull;
            if (event.pad >= 0 && event.pad == last_pad_note_
                && event.timestamp_ns >= last_pad_note_ns_
                && (event.timestamp_ns - last_pad_note_ns_) < k_pad_debounce_ns) {
                return;
            }
            last_pad_note_ = event.pad;
            last_pad_note_ns_ = event.timestamp_ns;

            if (engine_.shift.load() && event.pad >= 0) {
                // Ash: Shift+pad = ONLY stock shortcuts — never page cycle.
                switch (event.pad) {
                case 1: // PAD 2 HALF SEQ
                    engine_.half_length();
                    return;
                case 2: // PAD 3 DOUBLE SEQ
                    engine_.double_length();
                    return;
                case 5: // PAD 6 HALF SPEED
                    engine_.half_speed();
                    return;
                case 6: // PAD 7 DOUBLE SPEED
                    engine_.double_speed();
                    return;
                case 15: // PAD 16 PROJECT
                    engine_.enter_project_page();
                    return;
                default:
                    // Pad1 FULL LEVEL etc. — ignore (no page cycle).
                    return;
                }
            }

            if (event.pad >= int(sg::k_num_pads)) return;

            // Sample mode (Sample lit): pad selects without triggering.
            if (engine_.in_sample_mode() && !engine_.is_overlay_page()) {
                engine_.select_pad(event.pad);
                return;
            }

            // Seq: pads NEVER enter notes — launch only. Notes = wheel scroll+press only.
            if (engine_.in_seq_mode() && !engine_.is_overlay_page()) {
                engine_.pad_press(event.pad, event.midi.value / 127.0f);
                return;
            }

            engine_.pad_press(event.pad, event.midi.value / 127.0f);
        } else if (kind == 0x80 || kind == 0x90) {
            if (!(engine_.in_sample_mode() && !engine_.is_overlay_page()))
                engine_.pad_release(event.pad);
        }
    } catch (const std::exception& e) {
        engine_.set_status(std::string("surface err ") + e.what());
    } catch (...) {
        engine_.set_status("surface err");
    }
}

void SampleGlitchApp::handle_button(SurfaceButton button, bool pressed) {
    if (button == SurfaceButton::Shift) {
        engine_.shift.store(pressed);
        return;
    }
    if (button == SurfaceButton::SixteenLevels) {
        sixteen_levels_held_ = pressed;
        if (pressed && engine_.in_seq_mode())
            engine_.set_status("16 LVL+wheel ZOOM · or Shift+wheel");
        return;
    }
    if (button == SurfaceButton::Erase) {
        erase_held_ = pressed;
        if (!pressed) return;
        // Erase+Seq ONLY clears focused lane.
        if (seq_held_) {
            engine_.clear_focused_lane();
            return;
        }
        // Shift+Erase = copy selection (or hovered step).
        if (engine_.shift.load()
            && (engine_.in_seq_mode()
                || sg::PadPage(engine_.page.load()) == sg::PadPage::Sequencer)) {
            engine_.copy_seq_selection();
            return;
        }
        // Erase alone is reserved — must NOT erase hovered step.
        engine_.set_status("Erase reserved · Erase+SEQ=clear · Shift+Erase=copy");
        return;
    }
    if (button == SurfaceButton::Seq) {
        seq_held_ = pressed;
        if (!pressed) return;
        // Erase+Seq = clear all notes on focused pad lane.
        if (erase_held_) {
            engine_.clear_focused_lane();
            return;
        }
        if (engine_.in_seq_mode() && !engine_.is_overlay_page()) {
            // Already in Seq: Seq-hold anchors multi-select for wheel.
            engine_.begin_seq_multiselect();
            return;
        }
        engine_.enter_seq_mode();
        engine_.begin_seq_multiselect();
        return;
    }
    if (!pressed) return;

    using B = SurfaceButton;
    auto page = sg::PadPage(engine_.page.load());
    const bool shift = engine_.shift.load();

    switch (button) {
    case B::SampleSelect:
        if (shift) engine_.save_focused_sample();
        else engine_.open_browser();
        break;
    case B::Sample:
        // Primary SAMPLE mode. Re-press flips soft bank (TRIM/ENV/PITCH ↔ FILT/CHOP/LAUNCH).
        if (engine_.in_sample_mode() && !engine_.is_overlay_page())
            engine_.flip_sample_soft_bank();
        else
            engine_.enter_sample_mode();
        break;
    case B::Play:
        engine_.clock.set_running(true);
        engine_.set_status("clock run");
        break;
    case B::Stop:
        engine_.clock.set_running(false);
        for (auto& p : engine_.pads) {
            p.clip.playing = false;
            p.clip.last_tick_step = -1;
            p.release_all();
        }
        engine_.set_status("clock stop");
        break;
    case B::TapTempo:
        engine_.clock.nudge_tempo(0);
        engine_.set_status("BPM " + std::to_string(int(engine_.clock.tempo())));
        break;
    case B::Plus:
        if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(1.f);
        else if (engine_.in_seq_mode()) {
            if (shift) engine_.double_length();
            else engine_.move_seq_cursor(1);
        } else if (page == sg::PadPage::Browser) engine_.browser_move(1);
        else engine_.clock.cycle_global_quant(1);
        break;
    case B::Minus:
        if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(-1.f);
        else if (engine_.in_seq_mode()) {
            if (shift) engine_.half_length();
            else engine_.move_seq_cursor(-1);
        } else if (page == sg::PadPage::Browser) engine_.browser_move(-1);
        else engine_.clock.cycle_global_quant(-1);
        break;
    case B::Loop:
        // Launch mode (clip/gate/one-shot) vs sample loop.
        if (page == sg::PadPage::Envs || page == sg::PadPage::Chop || page == sg::PadPage::Filter || shift)
            engine_.cycle_sample_loop(engine_.focused.load());
        else
            engine_.cycle_launch_mode(engine_.focused.load());
        break;
    case B::Mute: {
        auto& p = engine_.focus();
        p.clip.muted = !p.clip.muted;
        engine_.set_status(p.clip.muted ? "muted" : "unmuted");
        break;
    }
    case B::TopLeft: // B1
        if (page == sg::PadPage::Browser) engine_.browser_up();
        else if (page == sg::PadPage::Project) engine_.save_project();
        else if (engine_.in_seq_mode()) engine_.apply_seq_soft(0);
        else engine_.apply_sample_soft(0);
        break;
    case B::TopMiddle: // B2
        if (page == sg::PadPage::Browser) engine_.browser_activate();
        else if (page == sg::PadPage::Project) engine_.load_project();
        else if (engine_.in_seq_mode()) engine_.apply_seq_soft(1);
        else engine_.apply_sample_soft(1);
        break;
    case B::TopRight: // B3
        if (page == sg::PadPage::Project) engine_.new_project();
        else if (page == sg::PadPage::Browser) engine_.browser_activate();
        else if (engine_.in_seq_mode()) engine_.apply_seq_soft(2);
        else engine_.apply_sample_soft(2);
        break;
    case B::PadBank:
        engine_.select_pad((engine_.focused.load() + 1) % int(sg::k_num_pads));
        break;
    case B::Chop:
        engine_.enter_chop_page();
        break;
    case B::PadFx:
        engine_.enter_project_page();
        break;
    case B::KnobFx:
        engine_.enter_envs_page();
        engine_.set_status("KNOB FX → ENV (no FX DSP yet)");
        break;
    case B::NoteRepeat:
        engine_.double_speed();
        break;
    case B::SampleRecord:
        engine_.open_browser();
        engine_.set_status("SAMPLE REC → import (record DSP not in slice)");
        break;
    case B::SeqRecord:
        engine_.enter_seq_mode();
        engine_.set_status("SEQ REC → SEQ grid (no record DSP)");
        break;
    default:
        break;
    }
}

void SampleGlitchApp::handle_control(SurfaceControl control, const SurfaceInput& input, bool syncing) {
    auto page = sg::PadPage(engine_.page.load());
    if (control == SurfaceControl::MainVolume) {
        engine_.main_volume.store(input.value);
        knobs_synced_ = true;
        return;
    }
    if (syncing) {
        knobs_synced_ = true;
        return;
    }
    knobs_synced_ = true;
    if (control == SurfaceControl::Wheel) {
        handle_wheel_scroll(input.delta);
        return;
    }
    auto& pad = engine_.focus();
    auto& voice = pad.voice;
    const int armed = engine_.lock_step.load(std::memory_order_relaxed);
    sg::SeqStep* lock = nullptr;
    if (armed >= 0 && armed < int(pad.clip.safe_length()))
        lock = &pad.clip.steps[size_t(armed)];

    const auto seq_tool = sg::SeqSub(engine_.seq_sub.load());

    if (control == SurfaceControl::K1) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_tempo(40.f + t * 200.f);
        } else if (page == sg::PadPage::Envs) {
            if (lock) { lock->lock_amp = true; lock->amp_loop_ms = 5.f + t * 395.f; }
            else {
                voice.amp_mode = sg::AmpEnvMode::LoopAd;
                voice.amp_loop_ms = 5.f + t * 395.f;
                pad.sync_edit_to_voice();
            }
        } else if (page == sg::PadPage::Filter) {
            if (lock) { lock->lock_filt = true; lock->filter_base = t; }
            else {
                voice.filter_mode = sg::FilterEnvMode::LoopAd;
                voice.filter_base = t;
                pad.sync_edit_to_voice();
            }
        } else if (page == sg::PadPage::Sequencer || page == sg::PadPage::Chop
                   || seq_tool == sg::SeqSub::Brace) {
            const unsigned len = pad.clip.safe_length();
            engine_.set_loop_brace_start(unsigned(t * float(std::max(1u, len) - 1)));
        } else {
            if (lock) { lock->lock_start = true; lock->start = t; }
            else { voice.start = t; pad.sync_edit_to_voice(); }
        }
    } else if (control == SurfaceControl::K2) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_global_quant(sg::LaunchQuant(std::min(5, int(t * 6.f))));
        } else if (page == sg::PadPage::Envs) {
            if (lock) { lock->lock_filt = true; lock->filter_base = t; }
            else {
                voice.filter_mode = sg::FilterEnvMode::LoopAd;
                voice.filter_base = t;
                voice.filter_amount = 0.55f + (1.f - std::fabs(t - 0.5f) * 2.f) * 0.4f;
                if (voice.filter_loop_ms < 5.f) voice.filter_loop_ms = 90.f;
                pad.sync_edit_to_voice();
            }
        } else if (page == sg::PadPage::Filter) {
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_amount = t;
            voice.filter_loop_ms = 5.f + t * 395.f;
            pad.sync_edit_to_voice();
        } else if (page == sg::PadPage::Sequencer || page == sg::PadPage::Chop
                   || seq_tool == sg::SeqSub::Brace) {
            const unsigned len = pad.clip.safe_length();
            engine_.set_loop_brace_end(unsigned(t * float(std::max(1u, len) - 1)));
        } else {
            if (lock) { lock->lock_end = true; lock->end = t; }
            else { voice.end = t; pad.sync_edit_to_voice(); }
        }
    } else if (control == SurfaceControl::K3) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Sequencer || seq_tool == sg::SeqSub::Zoom) {
            engine_.set_seq_zoom_from_knob(t);
        } else if (page == sg::PadPage::Filter) {
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_loop_ms = 5.f + t * 395.f;
            pad.sync_edit_to_voice();
        } else {
            const float pitch = (t - 0.5f) * 144.f; // ±72 st
            if (lock) { lock->lock_pitch = true; lock->pitch = pitch; }
            else { voice.transpose_semitones = pitch; pad.sync_edit_to_voice(); }
        }
    } else if (control == SurfaceControl::Fader) {
        pad.level = input.value / 127.f;
        pad.sync_edit_to_voice();
    }
}

void SampleGlitchApp::lights(SurfaceLights& lights, Clock::time_point) {
    // Primary mode lights (Sample lit when selecting without trigger).
    const bool sample_on = engine_.in_sample_mode() && !engine_.is_overlay_page();
    const bool seq_on = engine_.in_seq_mode() && !engine_.is_overlay_page();
    lights.button(SurfaceButton::Sample, sample_on ? ButtonLight::Bright : ButtonLight::Dim);
    lights.button(SurfaceButton::Seq, seq_on ? ButtonLight::Bright : ButtonLight::Dim);

    for (unsigned pad = 0; pad < 16; ++pad) {
        if (pad >= sg::k_num_pads) { lights.pad(pad, Rgb {}); continue; }
        const auto& p = engine_.pads[pad];
        Rgb c {};
        if (p.held) c = Rgb {220, 70, 90};
        else if (p.clip.playing) c = Rgb {240, 160, 40};
        else if (int(pad) == engine_.focused.load()) c = Rgb {70, 120, 200};
        else if (p.has_sample()) c = Rgb {50, 40, 70};
        lights.pad(pad, c);
    }
}

void SampleGlitchApp::service(Hardware&) {
    if (CardShareState(session().card_share.load()) != CardShareState::Home) return;

    const uint64_t returns = session().card_returns.load();
    if (returns != last_card_returns_.load()) {
        last_card_returns_.store(returns);
        engine_.browser_dirty.store(true);
    }
    if (engine_.browser_dirty.load()) engine_.refresh_card();
    engine_.service_loads();
}

std::string SampleGlitchApp::status() const {
    return "app=sample_glitch pads=2 bpm=" + std::to_string(int(engine_.clock.tempo()))
        + " mode=" + std::string(sg::primary_label(sg::PrimaryMode(engine_.primary.load())));
}

std::string SampleGlitchApp::command_names() const {
    return "browse load-demo focus";
}

std::string SampleGlitchApp::command(const std::string& action, const std::string& argument, Hardware&) {
    if (action == "browse") {
        engine_.open_browser();
        return "OK browse";
    }
    if (action == "load-demo") {
        engine_.queue_demo_if_empty();
        return "OK load-demo";
    }
    if (action == "focus") {
        int n = argument.empty() ? 0 : std::stoi(argument);
        engine_.select_pad(std::clamp(n, 0, int(sg::k_num_pads) - 1));
        return "OK focus";
    }
    return {};
}

void SampleGlitchApp::draw_waveform(juce::Graphics& g, int x, int y, int w, int h) {
    g.setColour(juce::Colour(0xff1a1e2a));
    g.fillRect(x, y, w, h);
    const auto& pad = engine_.focus();
    auto sample = pad.sample_ptr();
    if (!sample || sample->mono.empty() || w <= 2) return;
    const auto& data = sample->mono;
    const size_t n = data.size();
    const int mid = y + h / 2;
    g.setColour(juce::Colour(0xff7a8fc4));
    for (int col = 0; col < w; ++col) {
        size_t a = size_t(col) * n / size_t(w);
        size_t b = size_t(col + 1) * n / size_t(w);
        if (b <= a) b = std::min(n, a + 1);
        float mn = 1.f, mx = -1.f;
        for (size_t i = a; i < b; ++i) {
            mn = std::min(mn, data[i]);
            mx = std::max(mx, data[i]);
        }
        int y0 = mid - int(mx * (h / 2 - 1));
        int y1 = mid - int(mn * (h / 2 - 1));
        if (y1 < y0) std::swap(y0, y1);
        g.drawVerticalLine(x + col, float(y0), float(y1 + 1));
    }
    int sx = x + int(pad.voice.start * (w - 1));
    int ex = x + int(pad.voice.end * (w - 1));
    g.setColour(juce::Colour(0xffe0b040));
    g.drawVerticalLine(sx, float(y), float(y + h));
    g.drawVerticalLine(ex, float(y), float(y + h));
}

void SampleGlitchApp::draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3) {
    const int soft_y = 198;
    g.setColour(juce::Colour(0xff243044));
    g.fillRoundedRectangle(8.f, float(soft_y), 96.f, 18.f, 2.f);
    g.fillRoundedRectangle(112.f, float(soft_y), 96.f, 18.f, 2.f);
    g.fillRoundedRectangle(216.f, float(soft_y), 96.f, 18.f, 2.f);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(10.0f);
    g.drawText(b1, 8, soft_y, 96, 18, juce::Justification::centred, false);
    g.drawText(b2, 112, soft_y, 96, 18, juce::Justification::centred, false);
    g.drawText(b3, 216, soft_y, 96, 18, juce::Justification::centred, false);
}

void SampleGlitchApp::draw_seq_mode(juce::Graphics& g) {
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    const int armed = engine_.lock_step.load(std::memory_order_relaxed);
    const auto tool = sg::SeqSub(engine_.seq_sub.load());

    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(15.0f);
    g.drawText("Sample Glitch", 8, 3, 120, 18, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xffe06b4c));
    g.fillRoundedRectangle(128.f, 3.f, 88.f, 20.f, 3.f);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(13.0f);
    g.drawText("SEQ", 128, 3, 88, 20, juce::Justification::centred, false);

    g.setFont(10.0f);
    char pads_run[64];
    std::snprintf(pads_run, sizeof(pads_run), "P%d lane  P1%s P2%s  %dbpm",
                  focus + 1,
                  engine_.pads[0].clip.playing ? ">" : ".",
                  engine_.pads[1].clip.playing ? ">" : ".",
                  int(engine_.clock.tempo()));
    g.setColour(juce::Colour(0xffa8b4c8));
    g.drawText(pads_run, 220, 3, 92, 20, juce::Justification::centredRight, false);

    // Full-screen single-lane grid (no waveform — Ash).
    const unsigned raw_len = pad.clip.length;
    const unsigned len = (raw_len == 0 || raw_len > sg::k_max_steps) ? 32u : raw_len;
    const int zoom = engine_.seq_zoom_clamped();
    const int view = engine_.seq_view_clamped();
    const unsigned show = unsigned(std::min(zoom, int(len)));
    const int cursor = engine_.seq_cursor_clamped();
    const unsigned play_step = pad.clip.step_index;
    const unsigned brace_a = pad.clip.safe_loop_start();
    const unsigned brace_b = pad.clip.safe_loop_end();
    const bool has_sel = engine_.seq_selection_active();
    const int sel_lo = engine_.seq_sel_lo();
    const int sel_hi = engine_.seq_sel_hi();

    const int lane_y = 28;
    const int lane_h = 120;
    g.setColour(juce::Colour(0xff161822));
    g.fillRect(8, lane_y, 304, lane_h);
    const float step_w = 304.f / float(std::max(1u, show));
    for (unsigned i = 0; i < show; ++i) {
        const unsigned abs = unsigned(view) + i;
        if (abs >= len) break;
        const bool on = pad.clip.steps[abs].on;
        const bool in_br = abs >= brace_a && abs <= brace_b;
        const bool cur = int(abs) == cursor;
        const bool play = pad.clip.playing && play_step == abs;
        const bool is_armed = armed >= 0 && abs == unsigned(armed);
        const bool selected = has_sel && int(abs) >= sel_lo && int(abs) <= sel_hi;
        juce::Colour fill = juce::Colour(0xff2a2e3c);
        if (!in_br) fill = juce::Colour(0xff1a1c24);
        if (selected) fill = juce::Colour(0xff3a5080);
        if (on) fill = selected ? juce::Colour(0xffe08aa8) : juce::Colour(0xffd45d7a);
        if (play) fill = juce::Colour(0xffffbf3f);
        g.setColour(fill);
        g.fillRect(8 + int(i * step_w) + 1, lane_y + 6, std::max(2, int(step_w) - 2), lane_h - 12);
        if (is_armed) {
            g.setColour(juce::Colour(0xffc45cff));
            g.drawRect(8 + int(i * step_w), lane_y + 2, std::max(3, int(step_w)), lane_h - 4, 2);
        } else if (cur) {
            g.setColour(juce::Colour(0xffa8d4ff));
            g.drawRect(8 + int(i * step_w), lane_y + 3, std::max(3, int(step_w)), lane_h - 6, 2);
        } else if (selected) {
            g.setColour(juce::Colour(0xff6a90d0));
            g.drawRect(8 + int(i * step_w), lane_y + 4, std::max(3, int(step_w)), lane_h - 8, 1);
        }
    }
    if (brace_a >= unsigned(view) && brace_a < unsigned(view) + show) {
        int x = 8 + int(float(brace_a - unsigned(view)) * step_w);
        g.setColour(juce::Colour(0xffc45cff));
        g.drawVerticalLine(x, float(lane_y), float(lane_y + lane_h));
    }
    if (brace_b >= unsigned(view) && brace_b < unsigned(view) + show) {
        int x = 8 + int(float(brace_b - unsigned(view) + 1) * step_w) - 1;
        g.setColour(juce::Colour(0xffc45cff));
        g.drawVerticalLine(x, float(lane_y), float(lane_y + lane_h));
    }

    g.setColour(juce::Colour(0xffa8b4c8));
    g.setFont(10.0f);
    char lane[112];
    std::snprintf(lane, sizeof(lane),
                  "hover %d  zoom %d  brace %u-%u  %s  LAUNCH %s",
                  cursor + 1, zoom, brace_a + 1, brace_b + 1,
                  pad.clip.playing ? "PLAY" : "stop",
                  sg::launch_name(pad.launch_mode));
    g.drawText(lane, 8, lane_y + lane_h + 4, 304, 12, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xff1c2030));
    g.fillRect(8, 168, 304, 26);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(10.0f);
    g.drawText("wheel+press=note  Seq+wheel=select  Sh+Erase=copy  Sh+press=paste",
               10, 170, 300, 12, juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xffa8b4c8));
    g.drawText(std::string("tool ") + sg::seq_sub_label(tool)
                   + " · Erase+SEQ=clear lane · Erase alone reserved",
               10, 182, 300, 12, juce::Justification::centredLeft, false);

    draw_soft_labels(g, "B1 BRACE", "B2 ZOOM", "B3 LOCK");

    g.setColour(juce::Colour(0xff7a8498));
    g.setFont(9.0f);
    g.drawText(engine_.status_text(), 8, 218, 304, 12, juce::Justification::centredLeft, false);
    g.drawText("Sh+Pad2/3 len · Sh+Pad6/7 speed · each pad own seq",
               8, 228, 304, 10, juce::Justification::centredLeft, false);
}

void SampleGlitchApp::draw_sample_mode(juce::Graphics& g) {
    auto page = sg::PadPage(engine_.page.load());
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    const auto& voice = pad.voice;
    const auto sub = sg::SampleSub(engine_.sample_sub.load());
    const unsigned bank = engine_.sample_soft_bank.load() & 1u;

    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(15.0f);
    g.drawText("Sample Glitch", 8, 3, 120, 18, juce::Justification::centredLeft, false);

    juce::Colour badge = juce::Colour(0xff5a9e6f);
    if (page == sg::PadPage::Pitch) badge = juce::Colour(0xffd45d7a);
    else if (page == sg::PadPage::Chop) badge = juce::Colour(0xffc45cff);
    else if (page == sg::PadPage::Envs) badge = juce::Colour(0xffd4a017);
    else if (page == sg::PadPage::Filter) badge = juce::Colour(0xff3d6ea8);
    g.setColour(badge);
    g.fillRoundedRectangle(128.f, 3.f, 88.f, 20.f, 3.f);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(13.0f);
    g.drawText(sg::sample_sub_label(sub), 128, 3, 88, 20, juce::Justification::centred, false);

    g.setFont(10.0f);
    char pads_run[48];
    std::snprintf(pads_run, sizeof(pads_run), "P1%s P2%s  %dbpm",
                  engine_.pads[0].clip.playing ? ">" : ".",
                  engine_.pads[1].clip.playing ? ">" : ".",
                  int(engine_.clock.tempo()));
    g.setColour(juce::Colour(0xffa8b4c8));
    g.drawText(pads_run, 220, 3, 92, 20, juce::Justification::centredRight, false);

    draw_waveform(g, 8, 26, 304, 72);

    g.setFont(10.0f);
    g.setColour(juce::Colour(0xfff2ebe0));
    auto sample = pad.sample_ptr();
    char meta[96];
    std::snprintf(meta, sizeof(meta), "P%d %s | LAUNCH %s | LOOP %s  (pad=select)",
                  focus + 1, sample ? sample->name.c_str() : "empty",
                  sg::launch_name(pad.launch_mode), sg::loop_mode_name(voice.loop_mode));
    g.drawText(meta, 8, 102, 304, 12, juce::Justification::centredLeft, false);

    char k1[48], k2[48], k3[48];
    if (page == sg::PadPage::Envs) {
        std::snprintf(k1, sizeof(k1), "K1 AmpEnv %dms", int(voice.amp_loop_ms));
        std::snprintf(k2, sizeof(k2), "K2 Filt %.2f", double(voice.filter_base));
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.0fst", double(voice.transpose_semitones));
    } else if (page == sg::PadPage::Filter) {
        std::snprintf(k1, sizeof(k1), "K1 FiltBase %.2f", double(voice.filter_base));
        std::snprintf(k2, sizeof(k2), "K2 FiltAmt %.2f", double(voice.filter_amount));
        std::snprintf(k3, sizeof(k3), "K3 FiltEnv %dms", int(voice.filter_loop_ms));
    } else if (page == sg::PadPage::Pitch) {
        std::snprintf(k1, sizeof(k1), "K1 Start %.2f", double(voice.start));
        std::snprintf(k2, sizeof(k2), "K2 End %.2f", double(voice.end));
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.0fst", double(voice.transpose_semitones));
    } else if (page == sg::PadPage::Chop) {
        std::snprintf(k1, sizeof(k1), "K1 BraceA %u", pad.clip.safe_loop_start() + 1);
        std::snprintf(k2, sizeof(k2), "K2 BraceB %u", pad.clip.safe_loop_end() + 1);
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.0fst", double(voice.transpose_semitones));
    } else {
        std::snprintf(k1, sizeof(k1), "K1 Start %.2f", double(voice.start));
        std::snprintf(k2, sizeof(k2), "K2 End %.2f", double(voice.end));
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.0fst", double(voice.transpose_semitones));
    }

    g.setColour(juce::Colour(0xff1c2030));
    g.fillRect(8, 120, 304, 48);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(11.0f);
    g.drawText(k1, 10, 124, 300, 14, juce::Justification::centredLeft, false);
    g.drawText(k2, 10, 138, 300, 14, juce::Justification::centredLeft, false);
    g.drawText(k3, 10, 152, 300, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xffa8b4c8));
    g.setFont(10.0f);
    g.drawText("SAMPLE lit · pad selects · LOOP=launch/clip · envelopes apply",
               8, 176, 304, 12, juce::Justification::centredLeft, false);
    g.drawText(bank ? "soft bank 2 — press SAMPLE again for TRIM/ENV/PITCH"
                    : "soft bank 1 — press SAMPLE again for FILT/CHOP/LAUNCH",
               8, 188, 304, 10, juce::Justification::centredLeft, false);

    if (bank)
        draw_soft_labels(g, "B1 FILT", "B2 CHOP", "B3 LAUNCH");
    else
        draw_soft_labels(g, "B1 TRIM", "B2 ENV", "B3 PITCH");

    g.setColour(juce::Colour(0xff7a8498));
    g.setFont(9.0f);
    g.drawText(engine_.status_text(), 8, 218, 304, 12, juce::Justification::centredLeft, false);
    g.drawText("SEQ button = sequencer · Sh+Pad2/3/6/7 stock only",
               8, 228, 304, 10, juce::Justification::centredLeft, false);
}

void SampleGlitchApp::draw_project(juce::Graphics& g) {
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(18.0f);
    g.drawText("PROJECT", 8, 8, 200, 22, juce::Justification::centredLeft, false);
    g.setFont(12.0f);
    g.setColour(juce::Colour(0xffa8b4c8));
    g.drawText("Stock Shift+Pad16 · also Pad FX", 8, 36, 300, 16,
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.drawText("B1  Save project  →  MPG/projects/glitch2pad.txt", 8, 70, 304, 18,
               juce::Justification::centredLeft, false);
    g.drawText("B2  Load project", 8, 94, 304, 18, juce::Justification::centredLeft, false);
    g.drawText("B3  New project (demos; clips keep flags)", 8, 118, 304, 18,
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xffa8b4c8));
    g.setFont(11.0f);
    g.drawText("Shift+Sample Select = SAVE SAMPLE to MPG/samples/", 8, 160, 304, 16,
               juce::Justification::centredLeft, false);
    g.drawText(engine_.status_text(), 8, 200, 304, 14, juce::Justification::centredLeft, false);
}

void SampleGlitchApp::draw_browser(juce::Graphics& g) {
    g.setColour(juce::Colour(0xffe8f0ea));
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(16)));
    g.drawText("Samples", 8, 4, 200, 18, juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(11)));
    g.setColour(juce::Colour(0xff9bb0a4));

    std::string folder;
    std::vector<sg::BrowserEntry> entries;
    int cursor = 0;
    {
        std::lock_guard<std::mutex> guard(engine_.browser_lock);
        folder = engine_.browser_folder;
        entries = engine_.browser_entries;
        cursor = engine_.browser_cursor.load();
    }
    std::string shown = folder;
    if (!engine_.card.card_top.empty() && folder.rfind(engine_.card.card_top, 0) == 0)
        shown = folder.size() == engine_.card.card_top.size()
            ? std::string("CARD TOP")
            : folder.substr(engine_.card.card_top.size() + 1);
    g.drawText(shown, 8, 24, 304, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xff7a9088));
    g.drawText("stock Samples/ · samples/ · MPG/samples  |  B1 up  B2 load  wheel",
               8, 38, 304, 12, juce::Justification::centredLeft, false);

    const int row_h = 14;
    const int top = 54;
    const int visible = 11;
    int start = std::max(0, cursor - visible / 2);
    for (int row = 0; row < visible; ++row) {
        int idx = start + row;
        if (idx >= int(entries.size())) break;
        const auto& e = entries[size_t(idx)];
        const bool sel = idx == cursor;
        if (sel) {
            g.setColour(juce::Colour(0xff243830));
            g.fillRect(6, top + row * row_h, 308, row_h);
        }
        g.setColour(sel ? juce::Colour(0xffe8f0ea) : (e.is_folder ? juce::Colour(0xffc4ddcf) : juce::Colour(0xff9bb0a4)));
        juce::String label = (e.is_folder ? "[ ] " : "    ") + juce::String(e.name);
        g.drawText(label, 10, top + row * row_h, 300, row_h, juce::Justification::centredLeft, false);
    }
    if (entries.empty()) {
        g.setColour(juce::Colour(0xff9bb0a4));
        g.drawText("No audio here — demos stay loaded. Drop WAV/AIFF under Samples/",
                   10, 100, 300, 40, juce::Justification::centredLeft, true);
    }
}

void SampleGlitchApp::draw_global(juce::Graphics& g) {
    g.setColour(juce::Colour(0xffe8f0ea));
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(18)));
    g.drawText("Global", 8, 8, 200, 22, juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(14)));
    g.setColour(juce::Colour(0xffc8d8ce));
    g.drawText("Tempo  " + juce::String(engine_.clock.tempo(), 1) + " BPM", 8, 48, 300, 20,
               juce::Justification::centredLeft, false);
    g.drawText(juce::String("Launch quant  ") + sg::quant_name(engine_.clock.global_quant()),
               8, 72, 300, 20, juce::Justification::centredLeft, false);
    g.drawText(engine_.clock.running() ? "Clock RUNNING" : "Clock STOPPED", 8, 96, 300, 20,
               juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(11)));
    g.setColour(juce::Colour(0xff7a9088));
    char gk1[48], gk2[48];
    std::snprintf(gk1, sizeof(gk1), "K1 Tempo %.1f BPM", double(engine_.clock.tempo()));
    std::snprintf(gk2, sizeof(gk2), "K2 Quant %s", sg::quant_name(engine_.clock.global_quant()));
    g.drawText(gk1, 8, 140, 304, 16, juce::Justification::centredLeft, false);
    g.drawText(gk2, 8, 158, 304, 16, juce::Justification::centredLeft, false);
    g.drawText("−/+ tempo/quant · PLAY/STOP · SAMPLE/SEQ primary · pads keep lanes", 8, 184, 304, 30,
               juce::Justification::centredLeft, true);
}

void SampleGlitchApp::draw(juce::Graphics& g) {
    try {
        if (!font_) font_ = load_typeface();
        g.fillAll(juce::Colour(0xff12141c));
        auto page = sg::PadPage(engine_.page.load());
        if (page == sg::PadPage::Browser) draw_browser(g);
        else if (page == sg::PadPage::Global) draw_global(g);
        else if (page == sg::PadPage::Project) draw_project(g);
        else if (engine_.in_seq_mode() || page == sg::PadPage::Sequencer) draw_seq_mode(g);
        else draw_sample_mode(g);
    } catch (const std::exception& e) {
        g.fillAll(juce::Colour(0xff12141c));
        g.setColour(juce::Colour(0xffff6666));
        g.drawSingleLineText(juce::String("draw err: ") + e.what(), 8, 24);
    } catch (...) {
        g.fillAll(juce::Colour(0xff12141c));
    }
}
