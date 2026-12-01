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
    // Seq: wheel = hover step. Shift/16LVL+wheel = zoom. (Multi-select deferred.)
    if (page == sg::PadPage::Sequencer || engine_.in_seq_mode()) {
        if (engine_.shift.load() || sixteen_levels_held_) {
            engine_.nudge_seq_zoom(delta > 0 ? 1 : -1);
            return;
        }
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
    // Ash: wheel press toggles note. Shift+press arms step locks.
    if (engine_.in_seq_mode() || sg::PadPage(engine_.page.load()) == sg::PadPage::Sequencer) {
        if (engine_.shift.load()) {
            engine_.arm_lock_step_at_cursor();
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

            // SAMPLE: hold SAMPLE+pad = select only (stock). Else one-shot / NOTE ON play.
            // Never launches the sequencer from SAMPLE pads.
            if (engine_.in_sample_mode() && !engine_.is_overlay_page()) {
                if (sample_held_) {
                    engine_.select_pad(event.pad);
                    return;
                }
                engine_.pad_press_sample(event.pad, event.midi.value / 127.0f);
                return;
            }

            // SEQ: pads launch that pad's clip only — never note entry.
            if (engine_.in_seq_mode() && !engine_.is_overlay_page()) {
                engine_.pad_press(event.pad, event.midi.value / 127.0f);
                return;
            }

            engine_.pad_press(event.pad, event.midi.value / 127.0f);
        } else if (kind == 0x80 || kind == 0x90) {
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
        // Ash: Erase alone reserved. Only Erase+SEQ clears focused lane.
        if (seq_held_) {
            engine_.clear_focused_lane();
            return;
        }
        engine_.set_status("Erase reserved · hold SEQ + Erase clears lane");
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
        engine_.enter_seq_mode();
        return;
    }
    if (button == SurfaceButton::Sample) {
        // Track hold for SAMPLE+pad select-without-trigger (stock).
        sample_held_ = pressed;
        if (!pressed) return;
        engine_.enter_sample_mode();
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
        // Handled above (press/release for hold+pad select).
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
            p.release_clip_voices();
            p.release_audit_voices();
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
        // Stock LOOP = sample loop mode. Shift+LOOP still cycles loop.
        // Pad play mode (ONE SHOT / NOTE ON) is Shift+Chop — not LOOP.
        engine_.cycle_sample_loop(engine_.focused.load());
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
        else if (shift) engine_.apply_sample_shift_soft(0);
        else engine_.apply_sample_soft(0);
        break;
    case B::TopMiddle: // B2
        if (page == sg::PadPage::Browser) engine_.browser_activate();
        else if (page == sg::PadPage::Project) engine_.load_project();
        else if (engine_.in_seq_mode()) engine_.apply_seq_soft(1);
        else if (shift) engine_.apply_sample_shift_soft(1);
        else engine_.apply_sample_soft(1);
        break;
    case B::TopRight: // B3
        if (page == sg::PadPage::Project) engine_.new_project();
        else if (page == sg::PadPage::Browser) engine_.browser_activate();
        else if (engine_.in_seq_mode()) engine_.apply_seq_soft(2);
        else if (shift) engine_.apply_sample_shift_soft(2);
        else engine_.apply_sample_soft(2);
        break;
    case B::PadBank:
        engine_.select_pad((engine_.focused.load() + 1) % int(sg::k_num_pads));
        break;
    case B::Chop:
        // Stock: Shift+Chop = NOTE ON (gate) for focused pad — visible on screen.
        if (shift) engine_.toggle_sample_note_on();
        else engine_.enter_chop_page();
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
    const bool seq_mode = engine_.in_seq_mode() || page == sg::PadPage::Sequencer;
    const auto seq_tool = sg::SeqSub(engine_.seq_sub.load());
    const bool shift = engine_.shift.load();

    // Step locks ONLY while SEQ + LOCK armed. SAMPLE always pad-level.
    sg::SeqStep* lock = nullptr;
    if (seq_mode && seq_tool == sg::SeqSub::Lock) {
        const int armed = engine_.lock_step.load(std::memory_order_relaxed);
        if (armed >= 0 && armed < int(pad.clip.safe_length()))
            lock = &pad.clip.steps[size_t(armed)];
    }

    auto push_live = [&]() {
        // Live param push — never note_on / release / stop other pads.
        pad.sync_edit_to_voice();
    };
    auto set_start = [&](float t) {
        voice.start = std::clamp(t, 0.f, 1.f);
        if (engine_.loop_lock.load()) voice.loop_point = voice.start;
        push_live();
    };
    auto set_end = [&](float t) {
        voice.end = std::clamp(t, 0.f, 1.f);
        push_live();
    };
    auto discrete5 = [](float t) { return std::clamp(int(t * 4.999f), 0, 4); };

    // Stock Shift+K secondaries (Trim zoom, Amp Decay-From, Filter depth hints).
    if (!seq_mode && shift && page != sg::PadPage::Global
        && (control == SurfaceControl::K1 || control == SurfaceControl::K2
            || control == SurfaceControl::K3)) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Trim || page == sg::PadPage::Chop) {
            if (control == SurfaceControl::K1) pad.zoom_start = t;
            else if (control == SurfaceControl::K2) pad.zoom_end = t;
            else pad.zoom_loop = t;
            engine_.set_status("Zoom S/E/L");
            return;
        }
        if (page == sg::PadPage::Envs && control == SurfaceControl::K2) {
            voice.amp_sustain = t; // Decay From stand-in: sustain bias
            push_live();
            engine_.set_status("Decay From / sustain");
            return;
        }
        if (page == sg::PadPage::Pitch && control == SurfaceControl::K3) {
            // Shift+K3 #Beats stand-in → scrub/loop length for warp-ish micro edit.
            voice.loop_length_ms = 5.f + t * 495.f;
            if (voice.loop_mode == sg::LoopMode::OneShot) voice.loop_mode = sg::LoopMode::Scrub;
            push_live();
            engine_.set_status("Warp/#Beats → scrub ms");
            return;
        }
        if ((page == sg::PadPage::Filter || page == sg::PadPage::FiltEnv)
            && control == SurfaceControl::K2) {
            voice.filter_sustain = t;
            push_live();
            return;
        }
        // Fall through for other Shift+K on pages without a dedicated secondary.
    }

    if (control == SurfaceControl::K1) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_tempo(40.f + t * 200.f);
            return;
        }
        if (seq_mode) {
            if (seq_tool == sg::SeqSub::Brace || seq_tool == sg::SeqSub::Grid) {
                const unsigned len = pad.clip.safe_length();
                engine_.set_loop_brace_start(unsigned(t * float(std::max(1u, len) - 1)));
            } else if (lock) {
                lock->lock_start = true;
                lock->start = t;
            }
            return;
        }
        switch (page) {
        case sg::PadPage::Trim:
        case sg::PadPage::Chop:
            set_start(t);
            break;
        case sg::PadPage::Mix:
            pad.level = t;
            push_live();
            break;
        case sg::PadPage::Envs:
            voice.amp_mode = sg::AmpEnvMode::LoopAd;
            voice.amp_attack_ms = 0.2f + t * 200.f;
            push_live();
            break;
        case sg::PadPage::Pitch:
            voice.transpose_semitones = (t - 0.5f) * 144.f; // ±72 intentional
            push_live();
            break;
        case sg::PadPage::Launch:
            // Play page: SAMPLE pad mode (ONE SHOT ↔ NOTE ON). SEQ always clip-launches.
            pad.sample_note_on = t >= 0.5f;
            engine_.set_status(pad.sample_note_on ? "NOTE ON (gate)" : "ONE SHOT");
            break;
        case sg::PadPage::Filter:
            voice.filter_mode = (t < 0.02f) ? sg::FilterEnvMode::Off : sg::FilterEnvMode::LoopAd;
            voice.filter_base = t;
            if (voice.filter_mode != sg::FilterEnvMode::Off && voice.filter_amount < 0.05f)
                voice.filter_amount = 0.65f;
            push_live();
            break;
        case sg::PadPage::FiltEnv:
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_attack_ms = 0.5f + t * 250.f;
            voice.filter_loop_ms = std::max(voice.filter_loop_ms, 20.f);
            push_live();
            break;
        default:
            set_start(t);
            break;
        }
    } else if (control == SurfaceControl::K2) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_global_quant(sg::LaunchQuant(std::min(5, int(t * 6.f))));
            return;
        }
        if (seq_mode) {
            if (seq_tool == sg::SeqSub::Brace || seq_tool == sg::SeqSub::Grid) {
                const unsigned len = pad.clip.safe_length();
                engine_.set_loop_brace_end(unsigned(t * float(std::max(1u, len) - 1)));
            } else if (lock) {
                lock->lock_end = true;
                lock->end = t;
            }
            return;
        }
        switch (page) {
        case sg::PadPage::Trim:
        case sg::PadPage::Chop:
            set_end(t);
            break;
        case sg::PadPage::Mix:
            // Pan stub — keep level usable via fader; map to delay_mix as secondary texture.
            voice.delay_mix = t * 0.35f;
            push_live();
            break;
        case sg::PadPage::Envs:
            voice.amp_decay_ms = 5.f + t * 600.f;
            voice.amp_release_ms = 5.f + t * 400.f;
            push_live();
            break;
        case sg::PadPage::Pitch:
            voice.fine_cents = (t - 0.5f) * 200.f; // ±100 c
            push_live();
            break;
        case sg::PadPage::Launch:
            voice.loop_mode = sg::LoopMode(discrete5(t));
            if (voice.loop_mode == sg::LoopMode::Scrub && voice.loop_length_ms <= 0.f)
                voice.loop_length_ms = 40.f;
            push_live();
            engine_.set_status(std::string("LOOP ") + sg::loop_mode_name(voice.loop_mode));
            break;
        case sg::PadPage::Filter:
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_reso = t;
            push_live();
            break;
        case sg::PadPage::FiltEnv:
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_decay_ms = 5.f + t * 600.f;
            voice.filter_loop_ms = 5.f + t * 395.f;
            push_live();
            break;
        default:
            set_end(t);
            break;
        }
    } else if (control == SurfaceControl::K3) {
        float t = input.value / 127.f;
        if (seq_mode) {
            if (seq_tool == sg::SeqSub::Zoom || seq_tool == sg::SeqSub::Grid
                || seq_tool == sg::SeqSub::Brace) {
                engine_.set_seq_zoom_from_knob(t);
            } else if (lock) {
                lock->lock_pitch = true;
                lock->pitch = (t - 0.5f) * 144.f;
            }
            return;
        }
        switch (page) {
        case sg::PadPage::Trim:
            voice.loop_point = std::clamp(t, 0.f, 1.f);
            if (engine_.loop_lock.load()) voice.loop_point = voice.start;
            // Enabling a loop return implies a looping mode if still one-shot.
            if (voice.loop_mode == sg::LoopMode::OneShot && t > 0.02f)
                voice.loop_mode = sg::LoopMode::Forward;
            push_live();
            break;
        case sg::PadPage::Chop:
            voice.loop_mode = sg::LoopMode(discrete5(t));
            if (voice.loop_mode == sg::LoopMode::Scrub && voice.loop_length_ms <= 0.f)
                voice.loop_length_ms = 40.f;
            push_live();
            break;
        case sg::PadPage::Mix:
            voice.reverb_mix = t * 0.4f;
            push_live();
            break;
        case sg::PadPage::Envs:
            // Intentional glitch: snappy looping amp envelope.
            voice.amp_mode = sg::AmpEnvMode::LoopAd;
            voice.amp_loop_ms = 5.f + t * 395.f;
            push_live();
            break;
        case sg::PadPage::Pitch:
            // Extreme pad-level pitch (same ±72 continuous; K3 mirrors for reach).
            voice.transpose_semitones = (t - 0.5f) * 144.f;
            push_live();
            break;
        case sg::PadPage::Launch:
            pad.use_global_quant = t < 0.5f;
            if (!pad.use_global_quant)
                pad.launch_quant = sg::LaunchQuant(std::min(5, int(t * 6.f)));
            engine_.set_status(pad.use_global_quant ? "quant GLOBAL"
                : std::string("quant ") + sg::quant_name(pad.launch_quant));
            break;
        case sg::PadPage::Filter: {
            // Type continuum: Off → LoopAd amount.
            if (t < 0.08f) {
                voice.filter_mode = sg::FilterEnvMode::Off;
            } else {
                voice.filter_mode = sg::FilterEnvMode::LoopAd;
                voice.filter_amount = std::clamp((t - 0.08f) / 0.92f, 0.f, 1.f);
            }
            push_live();
            break;
        }
        case sg::PadPage::FiltEnv:
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_amount = t;
            push_live();
            break;
        default:
            voice.transpose_semitones = (t - 0.5f) * 144.f;
            push_live();
            break;
        }
    } else if (control == SurfaceControl::Fader) {
        pad.level = input.value / 127.f;
        push_live();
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
    // Warm charcoal well — not turquoise mush.
    g.setColour(juce::Colour(0xff1c1612));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xff3a2e24));
    g.drawRect(x, y, w, h, 1);
    const auto& pad = engine_.focus();
    auto sample = pad.sample_ptr();
    if (!sample || sample->mono.empty() || w <= 2) return;
    const auto& data = sample->mono;
    const size_t n = data.size();
    // Stock Shift+K zoom: narrow the visible window around start/end/loop.
    const float z = std::max({pad.zoom_start, pad.zoom_end, pad.zoom_loop});
    const float span = std::max(0.05f, 1.f - z * 0.92f);
    float center = 0.5f * (pad.voice.start + pad.voice.end);
    float view0 = std::clamp(center - span * 0.5f, 0.f, 1.f - span);
    float view1 = view0 + span;
    const int mid = y + h / 2;
    g.setColour(juce::Colour(0xffd9b48a));
    for (int col = 0; col < w; ++col) {
        float u0 = view0 + (view1 - view0) * (float(col) / float(w));
        float u1 = view0 + (view1 - view0) * (float(col + 1) / float(w));
        size_t a = size_t(u0 * float(n - 1));
        size_t b = size_t(u1 * float(n - 1)) + 1;
        if (b <= a) b = std::min(n, a + 1);
        if (b > n) b = n;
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
    auto x_at = [&](float u) {
        float t = (u - view0) / std::max(1e-4f, view1 - view0);
        return x + int(std::clamp(t, 0.f, 1.f) * float(w - 1));
    };
    g.setColour(juce::Colour(0xfff0a030));
    g.drawVerticalLine(x_at(pad.voice.start), float(y), float(y + h));
    g.setColour(juce::Colour(0xffe85d4c));
    g.drawVerticalLine(x_at(pad.voice.end), float(y), float(y + h));
    g.setColour(juce::Colour(0xff6ec1ff));
    g.drawVerticalLine(x_at(pad.voice.loop_point), float(y + 2), float(y + h - 2));
}

void SampleGlitchApp::draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3) {
    draw_soft_labels(g, b1, b2, b3, -1);
}

void SampleGlitchApp::draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2,
                                       const char* b3, int active_col) {
    const int soft_y = 200;
    const char* labels[3] = {b1, b2, b3};
    for (int i = 0; i < 3; ++i) {
        const float x = 8.f + float(i) * 104.f;
        const bool on = active_col == i;
        g.setColour(on ? juce::Colour(0xff3a2418) : juce::Colour(0xff241c18));
        g.fillRoundedRectangle(x, float(soft_y), 96.f, 20.f, 3.f);
        if (on) {
            g.setColour(juce::Colour(0xfff0a030));
            g.fillRect(x + 8.f, float(soft_y + 17), 80.f, 2.f);
        }
        g.setColour(on ? juce::Colour(0xfffff6ea) : juce::Colour(0xffcbbba8));
        g.setFont(on ? 11.0f : 10.0f);
        g.drawText(labels[i], int(x), soft_y, 96, 18, juce::Justification::centred, false);
    }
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
        juce::Colour fill = juce::Colour(0xff2a2e3c);
        if (!in_br) fill = juce::Colour(0xff1a1c24);
        if (on) fill = juce::Colour(0xffd45d7a);
        if (play) fill = juce::Colour(0xffffbf3f);
        g.setColour(fill);
        g.fillRect(8 + int(i * step_w) + 1, lane_y + 6, std::max(2, int(step_w) - 2), lane_h - 12);
        if (is_armed) {
            g.setColour(juce::Colour(0xffc45cff));
            g.drawRect(8 + int(i * step_w), lane_y + 2, std::max(3, int(step_w)), lane_h - 4, 2);
        } else if (cur) {
            g.setColour(juce::Colour(0xffa8d4ff));
            g.drawRect(8 + int(i * step_w), lane_y + 3, std::max(3, int(step_w)), lane_h - 6, 2);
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
    g.drawText("wheel=hover  press=toggle note  pads=launch only",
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
    const bool shift = engine_.shift.load();
    const int active_col = int(engine_.soft_active_col.load() % 3u);

    // Brand + page badge (warm hierarchy, not teal mush).
    g.setColour(juce::Colour(0xfffff1e2));
    g.setFont(16.0f);
    g.drawText("Sample Glitch", 8, 2, 130, 20, juce::Justification::centredLeft, false);

    juce::Colour badge = juce::Colour(0xffc45a2c);
    if (page == sg::PadPage::Pitch) badge = juce::Colour(0xffd6456a);
    else if (page == sg::PadPage::Chop) badge = juce::Colour(0xff8b5cf6);
    else if (page == sg::PadPage::Envs) badge = juce::Colour(0xffe0a020);
    else if (page == sg::PadPage::Filter || page == sg::PadPage::FiltEnv) badge = juce::Colour(0xff3d7cc8);
    else if (page == sg::PadPage::Launch) badge = juce::Colour(0xff2f9e6f);
    else if (page == sg::PadPage::Mix) badge = juce::Colour(0xffb07a3a);
    g.setColour(badge);
    g.fillRoundedRectangle(140.f, 3.f, 100.f, 20.f, 3.f);
    g.setColour(juce::Colour(0xfffff6ea));
    g.setFont(12.0f);
    g.drawText(sg::sample_sub_label(sub), 140, 3, 100, 20, juce::Justification::centred, false);

    char pads_run[48];
    std::snprintf(pads_run, sizeof(pads_run), "P1%s P2%s %d",
                  engine_.pads[0].clip.playing ? ">" : ".",
                  engine_.pads[1].clip.playing ? ">" : ".",
                  int(engine_.clock.tempo()));
    g.setColour(juce::Colour(0xffcbbba8));
    g.setFont(10.0f);
    g.drawText(pads_run, 244, 3, 68, 20, juce::Justification::centredRight, false);

    draw_waveform(g, 8, 26, 304, 70);

    auto sample = pad.sample_ptr();
    // Stock-visible pad play mode: ONE SHOT (default) vs NOTE ON (Shift+Chop).
    const char* play_mode = pad.sample_note_on ? "NOTE ON" : "ONE SHOT";
    juce::Colour play_col = pad.sample_note_on ? juce::Colour(0xff6ec1ff) : juce::Colour(0xfff0a030);
    g.setColour(play_col);
    g.fillRoundedRectangle(8.f, 98.f, 72.f, 14.f, 2.f);
    g.setColour(juce::Colour(0xff1a1410));
    g.setFont(10.0f);
    g.drawText(play_mode, 8, 98, 72, 14, juce::Justification::centred, false);

    char meta[80];
    std::snprintf(meta, sizeof(meta), "P%d %s  loop %s  Sh+Chop=NOTE ON",
                  focus + 1, sample ? sample->name.c_str() : "empty",
                  sg::loop_mode_name(voice.loop_mode));
    g.setColour(juce::Colour(0xfffff1e2));
    g.setFont(10.0f);
    g.drawText(meta, 86, 98, 226, 14, juce::Justification::centredLeft, false);

    // Bottom of screen: ACTIVE page knob labels/values only (stock).
    char k1[52], k2[52], k3[52];
    switch (page) {
    case sg::PadPage::Mix:
        std::snprintf(k1, sizeof(k1), "K1 Level %.2f", double(pad.level));
        std::snprintf(k2, sizeof(k2), "K2 Delay %.2f", double(voice.delay_mix));
        std::snprintf(k3, sizeof(k3), "K3 Reverb %.2f", double(voice.reverb_mix));
        break;
    case sg::PadPage::Envs:
        std::snprintf(k1, sizeof(k1), "K1 Attack %dms", int(voice.amp_attack_ms));
        std::snprintf(k2, sizeof(k2), "K2 Decay %dms", int(voice.amp_decay_ms));
        std::snprintf(k3, sizeof(k3), "K3 AmpLoop %dms", int(voice.amp_loop_ms));
        break;
    case sg::PadPage::Pitch:
        std::snprintf(k1, sizeof(k1), "K1 Semi %+.1fst", double(voice.transpose_semitones));
        std::snprintf(k2, sizeof(k2), "K2 Fine %+.0fc", double(voice.fine_cents));
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.1fst", double(voice.transpose_semitones));
        break;
    case sg::PadPage::Launch:
        std::snprintf(k1, sizeof(k1), "K1 PadPlay %s", pad.sample_note_on ? "NOTE ON" : "ONE SHOT");
        std::snprintf(k2, sizeof(k2), "K2 Loop %s", sg::loop_mode_name(voice.loop_mode));
        std::snprintf(k3, sizeof(k3), "K3 Quant %s",
                      pad.use_global_quant ? "GLOBAL" : sg::quant_name(pad.launch_quant));
        break;
    case sg::PadPage::Filter:
        std::snprintf(k1, sizeof(k1), "K1 Cutoff %.2f", double(voice.filter_base));
        std::snprintf(k2, sizeof(k2), "K2 Reso %.2f", double(voice.filter_reso));
        std::snprintf(k3, sizeof(k3), "K3 Type %s/%.2f",
                      sg::filter_mode_name(voice.filter_mode), double(voice.filter_amount));
        break;
    case sg::PadPage::FiltEnv:
        std::snprintf(k1, sizeof(k1), "K1 FAtk %dms", int(voice.filter_attack_ms));
        std::snprintf(k2, sizeof(k2), "K2 FDec %dms", int(voice.filter_decay_ms));
        std::snprintf(k3, sizeof(k3), "K3 Depth %.2f", double(voice.filter_amount));
        break;
    case sg::PadPage::Chop:
        std::snprintf(k1, sizeof(k1), "K1 SliceStart %.3f", double(voice.start));
        std::snprintf(k2, sizeof(k2), "K2 SliceEnd %.3f", double(voice.end));
        std::snprintf(k3, sizeof(k3), "K3 Loop %s", sg::loop_mode_name(voice.loop_mode));
        break;
    case sg::PadPage::Trim:
    default:
        if (shift) {
            std::snprintf(k1, sizeof(k1), "Sh+K1 ZoomStart %.0f%%", double(pad.zoom_start * 100.f));
            std::snprintf(k2, sizeof(k2), "Sh+K2 ZoomEnd %.0f%%", double(pad.zoom_end * 100.f));
            std::snprintf(k3, sizeof(k3), "Sh+K3 ZoomLoop %.0f%%", double(pad.zoom_loop * 100.f));
        } else {
            std::snprintf(k1, sizeof(k1), "K1 Start %.3f", double(voice.start));
            std::snprintf(k2, sizeof(k2), "K2 End %.3f", double(voice.end));
            std::snprintf(k3, sizeof(k3), "K3 LoopPt %.3f%s", double(voice.loop_point),
                          engine_.loop_lock.load() ? " LOCK" : "");
        }
        break;
    }

    g.setColour(juce::Colour(0xff2a2018));
    g.fillRoundedRectangle(8.f, 116.f, 304.f, 52.f, 4.f);
    g.setColour(juce::Colour(0xfff0a030));
    g.fillRect(8, 116, 4, 52);
    g.setColour(juce::Colour(0xfffff6ea));
    g.setFont(12.0f);
    g.drawText(k1, 18, 120, 286, 14, juce::Justification::centredLeft, false);
    g.drawText(k2, 18, 136, 286, 14, juce::Justification::centredLeft, false);
    g.drawText(k3, 18, 152, 286, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xffa89888));
    g.setFont(9.0f);
    g.drawText(engine_.status_text(), 8, 172, 304, 12, juce::Justification::centredLeft, false);
    g.drawText("live edit · other pads keep playing · Sh+Pad2/3/6/7 stock only",
               8, 184, 304, 10, juce::Justification::centredLeft, false);

    // Soft row = CURRENT column pages (or Shift secondaries) — not a forever TRIM/ENV/PITCH footer.
    if (shift) {
        draw_soft_labels(g, "LpLock", "Launch", "FiltEnv", active_col);
    } else if (sub == sg::SampleSub::Chop) {
        draw_soft_labels(g, "TRIM", "TUNE", "FILTER", 0);
    } else {
        draw_soft_labels(g,
                         sg::sample_soft_chip(engine_.soft_column_current(0)),
                         sg::sample_soft_chip(engine_.soft_column_current(1)),
                         sg::sample_soft_chip(engine_.soft_column_current(2)),
                         active_col);
    }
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
    g.setColour(juce::Colour(0xfffff1e2));
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(16)));
    g.drawText("Sample Select", 8, 4, 200, 18, juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(11)));
    g.setColour(juce::Colour(0xffcbbba8));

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
    char title[96];
    std::snprintf(title, sizeof(title), "%s  →  Pad %d",
                  shown.empty() ? "Samples" : shown.c_str(),
                  engine_.focused.load() + 1);
    g.setColour(juce::Colour(0xfff0a030));
    g.drawText(title, 8, 24, 304, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xffa89888));
    g.drawText("opens Samples/  ·  B1 up  B2/B3 load focused pad  ·  wheel",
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
        // Warm charcoal base — clearer than stock turquoise-black.
        g.fillAll(juce::Colour(0xff14110e));
        auto page = sg::PadPage(engine_.page.load());
        if (page == sg::PadPage::Browser) draw_browser(g);
        else if (page == sg::PadPage::Global) draw_global(g);
        else if (page == sg::PadPage::Project) draw_project(g);
        else if (engine_.in_seq_mode() || page == sg::PadPage::Sequencer) draw_seq_mode(g);
        else draw_sample_mode(g);
    } catch (const std::exception& e) {
        g.fillAll(juce::Colour(0xff14110e));
        g.setColour(juce::Colour(0xffff6666));
        g.drawSingleLineText(juce::String("draw err: ") + e.what(), 8, 24);
    } catch (...) {
        g.fillAll(juce::Colour(0xff14110e));
    }
}
