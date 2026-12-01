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
    // Browser: wheel click enters folder or commits focused file to focused pad.
    if (sg::PadPage(engine_.page.load()) == sg::PadPage::Browser) {
        engine_.browser_activate();
        return;
    }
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
        // Ash: Pad FX stays unassigned — project save/load is Shift+Pad16 only.
        engine_.set_status("Pad FX unassigned · PROJECT = Shift+Pad16");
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
        if (page == sg::PadPage::Envs) {
            if (control == SurfaceControl::K1) {
                // Shift+K1 cycles amp shape (ADSR / loopAD / loopFull) — glitch secondary.
                voice.amp_mode = sg::AmpEnvMode((uint8_t(voice.amp_mode) + 1) % 3);
                push_live();
                engine_.set_status(std::string("Amp ") + sg::amp_mode_name(voice.amp_mode));
                return;
            }
            if (control == SurfaceControl::K2) {
                voice.amp_sustain = t;
                voice.amp_mode = sg::AmpEnvMode::Adsr;
                push_live();
                engine_.set_status("Sustain");
                return;
            }
            if (control == SurfaceControl::K3) {
                voice.amp_release_ms = 5.f + t * 900.f;
                voice.amp_mode = sg::AmpEnvMode::Adsr;
                push_live();
                engine_.set_status("Release");
                return;
            }
        }
        if (page == sg::PadPage::Pitch) {
            // Shift+K on Tune = pitch envelope (glitch / kick-from-noise).
            if (control == SurfaceControl::K1) {
                voice.pitch_env_amount = (t - 0.5f) * 48.f; // ±24 st peak
                if (std::fabs(voice.pitch_env_amount) > 0.5f
                    && voice.pitch_env_mode == sg::PitchEnvMode::Off)
                    voice.pitch_env_mode = sg::PitchEnvMode::Decay;
                push_live();
                engine_.set_status("PitchEnv amount");
                return;
            }
            if (control == SurfaceControl::K2) {
                voice.pitch_env_decay_ms = 5.f + t * 395.f;
                voice.pitch_env_loop_ms = voice.pitch_env_decay_ms;
                push_live();
                engine_.set_status("PitchEnv decay/loop ms");
                return;
            }
            if (control == SurfaceControl::K3) {
                const int m = std::clamp(int(t * 2.999f), 0, 2);
                voice.pitch_env_mode = sg::PitchEnvMode(m);
                push_live();
                engine_.set_status(std::string("PitchEnv ") + sg::pitch_env_name(voice.pitch_env_mode));
                return;
            }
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
            // Full ADSR — Attack. (Loop modes via Shift+K1 secondary.)
            voice.amp_mode = sg::AmpEnvMode::Adsr;
            voice.amp_attack_ms = 0.2f + t * 800.f;
            push_live();
            engine_.set_status("Attack");
            break;
        case sg::PadPage::Pitch:
            // Semi only (−12..+12). Octave is K3 — no duplicate.
            voice.transpose_semitones = (t - 0.5f) * 24.f;
            push_live();
            engine_.set_status("Semi");
            break;
        case sg::PadPage::Launch:
            // Play page: pad level (ONE SHOT/NOTE ON is Shift+Chop — not a buried knob).
            pad.level = t;
            push_live();
            break;
        case sg::PadPage::Filter:
            // Always LP; cutoff is audible. Env mode lives on FiltEnv.
            voice.filter_base = t;
            push_live();
            engine_.set_status("Cutoff");
            break;
        case sg::PadPage::FiltEnv:
            // Attack + ensure envelope is active (ADSR).
            if (voice.filter_mode == sg::FilterEnvMode::Off)
                voice.filter_mode = sg::FilterEnvMode::Adsr;
            voice.filter_attack_ms = 0.5f + t * 400.f;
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
            voice.amp_mode = sg::AmpEnvMode::Adsr;
            voice.amp_decay_ms = 5.f + t * 900.f;
            push_live();
            engine_.set_status("Decay");
            break;
        case sg::PadPage::Pitch:
            voice.fine_cents = (t - 0.5f) * 200.f; // ±100 c
            push_live();
            engine_.set_status("Fine");
            break;
        case sg::PadPage::Launch:
            // Sample loop mode (fwd/pp/…) — not pad ONE SHOT/NOTE ON.
            voice.loop_mode = sg::LoopMode(discrete5(t));
            if (voice.loop_mode == sg::LoopMode::Scrub && voice.loop_length_ms <= 0.f)
                voice.loop_length_ms = 40.f;
            push_live();
            engine_.set_status(std::string("SAMPLE LOOP ") + sg::loop_mode_name(voice.loop_mode));
            break;
        case sg::PadPage::Filter:
            voice.filter_reso = t;
            push_live();
            engine_.set_status("Resonance");
            break;
        case sg::PadPage::FiltEnv:
            if (voice.filter_mode == sg::FilterEnvMode::Off)
                voice.filter_mode = sg::FilterEnvMode::Adsr;
            voice.filter_decay_ms = 5.f + t * 800.f;
            voice.filter_release_ms = 5.f + t * 600.f;
            // Looping env time when in LoopAd/LoopFull.
            voice.filter_loop_ms = 15.f + t * 485.f;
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
            // K3 = Sustain (full ADSR). Release = Shift+K3. Loop time if LoopAd via Shift+K1.
            voice.amp_mode = sg::AmpEnvMode::Adsr;
            voice.amp_sustain = t;
            voice.amp_loop_ms = 5.f + t * 395.f; // kept for loop secondary
            push_live();
            engine_.set_status("Sustain");
            break;
        case sg::PadPage::Pitch:
            // Octave (−6..+6). Combined with semi/fine → ±72 intentional range.
            voice.octave = std::round((t - 0.5f) * 12.f);
            voice.octave = std::clamp(voice.octave, -6.f, 6.f);
            push_live();
            engine_.set_status("Octave");
            break;
        case sg::PadPage::Launch:
            pad.use_global_quant = t < 0.5f;
            if (!pad.use_global_quant)
                pad.launch_quant = sg::LaunchQuant(std::min(5, int(t * 6.f)));
            engine_.set_status(pad.use_global_quant ? "quant GLOBAL"
                : std::string("quant ") + sg::quant_name(pad.launch_quant));
            break;
        case sg::PadPage::Filter:
            // K3 = Env Depth (not “loop”). 0 → static cutoff; up → FiltEnv amount.
            voice.filter_amount = t;
            if (t < 0.02f) {
                voice.filter_mode = sg::FilterEnvMode::Off;
            } else if (voice.filter_mode == sg::FilterEnvMode::Off) {
                voice.filter_mode = sg::FilterEnvMode::Adsr;
            }
            push_live();
            engine_.set_status(t < 0.02f ? "Filter static" : "Env Depth");
            break;
        case sg::PadPage::FiltEnv: {
            // K3 cycles env shape: Off → ADSR → LoopAd → LoopFull + sets depth.
            const int shape = std::clamp(int(t * 3.999f), 0, 3);
            voice.filter_mode = sg::FilterEnvMode(shape);
            voice.filter_amount = std::max(0.35f, t);
            if (shape >= 2 && voice.filter_loop_ms < 20.f) voice.filter_loop_ms = 80.f;
            push_live();
            engine_.set_status(std::string("FiltEnv ") + sg::filter_mode_name(voice.filter_mode));
            break;
        }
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
    // Play LED must light while the master clock is running.
    lights.button(SurfaceButton::Play,
                  engine_.clock.running() ? ButtonLight::Bright : ButtonLight::Dim);
    lights.button(SurfaceButton::Stop,
                  engine_.clock.running() ? ButtonLight::Dim : ButtonLight::Bright);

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
    // Under physical B1/B2/B3 at the TOP — labeled column page names (+ optional \n dots).
    const int soft_y = 2;
    const char* labels[3] = {b1, b2, b3};
    for (int i = 0; i < 3; ++i) {
        const float x = 8.f + float(i) * 104.f;
        const bool on = active_col == i;
        g.setColour(on ? juce::Colour(0xff3a2418) : juce::Colour(0xff241c18));
        g.fillRoundedRectangle(x, float(soft_y), 96.f, 28.f, 3.f);
        if (on) {
            g.setColour(juce::Colour(0xfff0a030));
            g.fillRect(x + 8.f, float(soft_y + 25), 80.f, 2.f);
        }
        g.setColour(on ? juce::Colour(0xfffff6ea) : juce::Colour(0xffcbbba8));
        g.setFont(on ? 11.0f : 10.0f);
        g.drawFittedText(labels[i], int(x) + 2, soft_y + 1, 92, 26,
                         juce::Justification::centred, 2);
    }
}

void SampleGlitchApp::draw_sample_column_chips(juce::Graphics& g) {
    // Soft chips = labeled columns with stock three-dot subpage cues — not a mid badge.
    const bool shift = engine_.shift.load();
    const int active_col = int(engine_.soft_active_col.load() % 3u);
    if (shift) {
        draw_soft_labels(g, "LpLock\n*.*", "Launch\n*.*", "FiltEnv\n*.*", active_col);
        return;
    }
    if (sg::SampleSub(engine_.sample_sub.load()) == sg::SampleSub::Chop) {
        // CHOP hardware overlay — still label the three soft columns.
        draw_soft_labels(g, "CHOP\n***", "TUNE\n*. ", "FILT\n*. ", 0);
        return;
    }
    char c0[24], c1[24], c2[24];
    sg::format_sample_column_chip(c0, sizeof(c0), 0, engine_.soft_col0.load());
    sg::format_sample_column_chip(c1, sizeof(c1), 1, engine_.soft_col1.load());
    sg::format_sample_column_chip(c2, sizeof(c2), 2, engine_.soft_col2.load());
    draw_soft_labels(g, c0, c1, c2, active_col);
}

void SampleGlitchApp::draw_knob_strip(juce::Graphics& g, const char* k1, const char* k2,
                                      const char* k3) {
    // Strip above the three knobs — live values only (never page names).
    const int y = 198;
    const char* vals[3] = {k1, k2, k3};
    for (int i = 0; i < 3; ++i) {
        const float x = 8.f + float(i) * 104.f;
        g.setColour(juce::Colour(0xff1e1814));
        g.fillRoundedRectangle(x, float(y), 96.f, 34.f, 3.f);
        g.setColour(juce::Colour(0xfff0a030));
        g.fillRect(x, float(y), 96.f, 2.f);
        g.setColour(juce::Colour(0xfffff6ea));
        g.setFont(10.0f);
        g.drawFittedText(vals[i], int(x) + 4, y + 4, 88, 28,
                         juce::Justification::centred, 2);
    }
}

void SampleGlitchApp::draw_adsr_graph(juce::Graphics& g, int x, int y, int w, int h,
                                      float a_ms, float d_ms, float sustain, float r_ms) {
    g.setColour(juce::Colour(0xff1a1410));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xff3a2e24));
    g.drawRect(x, y, w, h, 1);
    a_ms = std::max(1.f, a_ms);
    d_ms = std::max(1.f, d_ms);
    r_ms = std::max(1.f, r_ms);
    sustain = std::clamp(sustain, 0.f, 1.f);
    const float sustain_ms = 120.f;
    const float total = a_ms + d_ms + sustain_ms + r_ms;
    auto X = [&](float ms) { return float(x) + float(w - 1) * (ms / total); };
    auto Y = [&](float lvl) { return float(y + h - 2) - float(h - 4) * std::clamp(lvl, 0.f, 1.f); };
    juce::Path path;
    path.startNewSubPath(X(0.f), Y(0.f));
    path.lineTo(X(a_ms), Y(1.f));
    path.lineTo(X(a_ms + d_ms), Y(sustain));
    path.lineTo(X(a_ms + d_ms + sustain_ms), Y(sustain));
    path.lineTo(X(total), Y(0.f));
    g.setColour(juce::Colour(0xfff0a030));
    g.strokePath(path, juce::PathStrokeType(1.5f));
    // Segment ticks A D S R
    g.setColour(juce::Colour(0xff7a8498));
    g.setFont(8.0f);
    g.drawText("A", int(X(a_ms * 0.5f)) - 4, y + h - 10, 10, 8, juce::Justification::centred, false);
    g.drawText("D", int(X(a_ms + d_ms * 0.5f)) - 4, y + h - 10, 10, 8, juce::Justification::centred, false);
    g.drawText("S", int(X(a_ms + d_ms + sustain_ms * 0.5f)) - 4, y + 1, 10, 8, juce::Justification::centred, false);
    g.drawText("R", int(X(a_ms + d_ms + sustain_ms + r_ms * 0.5f)) - 4, y + h - 10, 10, 8,
               juce::Justification::centred, false);
}

void SampleGlitchApp::draw_mid_status(juce::Graphics& g, const sg::PadCell& pad, sg::PadPage page) {
    const auto& voice = pad.voice;
    g.setColour(juce::Colour(0xff2a2018));
    g.fillRoundedRectangle(8.f, 104.f, 304.f, 72.f, 4.f);
    g.setColour(juce::Colour(0xfff0a030));
    g.fillRect(8, 104, 4, 72);

    const char* play_mode = pad.sample_note_on ? "NOTE ON" : "ONE SHOT";
    juce::Colour play_col = pad.sample_note_on ? juce::Colour(0xff6ec1ff) : juce::Colour(0xfff0a030);
    g.setColour(play_col);
    g.fillRoundedRectangle(18.f, 108.f, 100.f, 18.f, 3.f);
    g.setColour(juce::Colour(0xff1a1410));
    g.setFont(12.0f);
    g.drawText(play_mode, 18, 108, 100, 18, juce::Justification::centred, false);

    g.setColour(juce::Colour(0xfffff6ea));
    g.setFont(14.0f);
    char loop_big[40];
    std::snprintf(loop_big, sizeof(loop_big), "LOOP %s", sg::loop_mode_name(voice.loop_mode));
    g.drawText(loop_big, 126, 108, 178, 18, juce::Justification::centredLeft, false);

    if (page == sg::PadPage::Envs || page == sg::PadPage::FiltEnv) {
        // Visible full ADSR (amp) or filter env shape in the mid rect.
        const bool filt = page == sg::PadPage::FiltEnv;
        draw_adsr_graph(g, 18, 130, 200, 40,
                        filt ? voice.filter_attack_ms : voice.amp_attack_ms,
                        filt ? voice.filter_decay_ms : voice.amp_decay_ms,
                        filt ? voice.filter_sustain : voice.amp_sustain,
                        filt ? voice.filter_release_ms : voice.amp_release_ms);
        g.setColour(juce::Colour(0xffa8c4e8));
        g.setFont(9.0f);
        g.drawText(filt ? sg::filter_mode_name(voice.filter_mode) : sg::amp_mode_name(voice.amp_mode),
                   224, 132, 80, 12, juce::Justification::centredLeft, false);
        g.drawText("Sh+K3 = Rel", 224, 146, 80, 12, juce::Justification::centredLeft, false);
        g.drawText("Shift+Chop play", 224, 160, 80, 12, juce::Justification::centredLeft, false);
    } else if (page == sg::PadPage::Filter) {
        float cutoff_viz = voice.filter_base;
        for (const auto& v : pad.voices) {
            if (v.active()) { cutoff_viz = v.live_cutoff01(); break; }
        }
        g.setColour(juce::Colour(0xffa8c4e8));
        g.setFont(12.0f);
        char filt_line[72];
        std::snprintf(filt_line, sizeof(filt_line), "LP %s", sg::filter_mode_name(voice.filter_mode));
        g.drawText(filt_line, 18, 132, 120, 14, juce::Justification::centredLeft, false);
        g.setFont(10.0f);
        g.drawText("cutoff sweep", 18, 148, 100, 12, juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xff1a1410));
        g.fillRect(130, 136, 170, 28);
        g.setColour(juce::Colour(0xff3d7cc8));
        g.fillRect(130, 136, int(170.f * std::clamp(cutoff_viz, 0.f, 1.f)), 28);
        g.setColour(juce::Colour(0xfff0a030));
        g.drawRect(130, 136, 170, 28, 1);
        g.setColour(juce::Colour(0xfffff6ea));
        g.setFont(11.0f);
        char pct[32];
        std::snprintf(pct, sizeof(pct), "%.0f%%  R%.0f%%",
                      double(cutoff_viz * 100.f), double(voice.filter_reso * 100.f));
        g.drawText(pct, 130, 142, 170, 16, juce::Justification::centred, false);
    } else if (page == sg::PadPage::Pitch) {
        const float total = voice.octave * 12.f + voice.transpose_semitones + voice.fine_cents / 100.f;
        g.setColour(juce::Colour(0xfffff6ea));
        g.setFont(16.0f);
        char pitch_line[48];
        std::snprintf(pitch_line, sizeof(pitch_line), "%+.0foct  %+.0fst  %+.0fc",
                      double(voice.octave), double(voice.transpose_semitones),
                      double(voice.fine_cents));
        g.drawText(pitch_line, 18, 132, 280, 18, juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xffa8c4e8));
        g.setFont(11.0f);
        char env_line[72];
        std::snprintf(env_line, sizeof(env_line), "PEnv %s  amt %+.0f  %dms  · total %+.1fst",
                      sg::pitch_env_name(voice.pitch_env_mode),
                      double(voice.pitch_env_amount), int(voice.pitch_env_decay_ms),
                      double(total));
        g.drawText(env_line, 18, 154, 280, 14, juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xffcbbba8));
        g.setFont(9.0f);
        g.drawText("Shift+K = pitch envelope (drop/loop)", 18, 168, 280, 10,
                   juce::Justification::centredLeft, false);
    } else {
        g.setColour(juce::Colour(0xffcbbba8));
        g.setFont(10.0f);
        g.drawText("Shift+Chop toggles ONE SHOT / NOTE ON", 18, 132, 280, 12,
                   juce::Justification::centredLeft, false);
        auto sample = pad.sample_ptr();
        char meta[96];
        std::snprintf(meta, sizeof(meta), "%s  ·  %s",
                      sample ? sample->name.c_str() : "empty",
                      engine_.status_text().c_str());
        g.setColour(juce::Colour(0xffa89888));
        g.setFont(9.0f);
        g.drawText(meta, 18, 150, 280, 20, juce::Justification::centredLeft, true);
    }
}

void SampleGlitchApp::draw_seq_mode(juce::Graphics& g) {
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    const int armed = engine_.lock_step.load(std::memory_order_relaxed);
    const auto tool = sg::SeqSub(engine_.seq_sub.load());
    const int active_col = tool == sg::SeqSub::Brace ? 0
        : tool == sg::SeqSub::Zoom ? 1
        : tool == sg::SeqSub::Lock ? 2 : -1;

    // SEQ soft chips: labeled tools (dots mark the active tool).
    draw_soft_labels(g,
                     active_col == 0 ? "BRACE\n*.." : "BRACE\n...",
                     active_col == 1 ? "ZOOM\n.*." : "ZOOM\n...",
                     active_col == 2 ? "LOCK\n..*" : "LOCK\n...",
                     active_col);

    g.setColour(juce::Colour(0xffe06b4c));
    g.fillRoundedRectangle(8.f, 34.f, 52.f, 14.f, 3.f);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(11.0f);
    g.drawText("SEQ", 8, 34, 52, 14, juce::Justification::centred, false);

    char pads_run[72];
    std::snprintf(pads_run, sizeof(pads_run), "P%d  P1%s P2%s  %dbpm",
                  focus + 1,
                  engine_.pads[0].clip.playing ? ">" : ".",
                  engine_.pads[1].clip.playing ? ">" : ".",
                  int(engine_.clock.tempo()));
    g.setColour(juce::Colour(0xffa8b4c8));
    g.setFont(10.0f);
    g.drawText(pads_run, 66, 34, 246, 14, juce::Justification::centredRight, false);

    const unsigned raw_len = pad.clip.length;
    const unsigned len = (raw_len == 0 || raw_len > sg::k_max_steps) ? 32u : raw_len;
    const int zoom = engine_.seq_zoom_clamped();
    const int view = engine_.seq_view_clamped();
    const unsigned show = unsigned(std::min(zoom, int(len)));
    const int cursor = engine_.seq_cursor_clamped();
    const unsigned play_step = pad.clip.step_index;
    const unsigned brace_a = pad.clip.safe_loop_start();
    const unsigned brace_b = pad.clip.safe_loop_end();

    const int lane_y = 52;
    const int lane_h = 118;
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
                  "hover %d  %s  LAUNCH %s  wheel=note",
                  cursor + 1, pad.clip.playing ? "PLAY" : "stop",
                  sg::launch_name(pad.launch_mode));
    g.drawText(lane, 8, lane_y + lane_h + 2, 304, 12, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xff7a8498));
    g.setFont(9.0f);
    g.drawText(engine_.status_text(), 8, 182, 304, 12, juce::Justification::centredLeft, false);

    char k1[40], k2[40], k3[40];
    std::snprintf(k1, sizeof(k1), "BraceStart %u", brace_a + 1);
    std::snprintf(k2, sizeof(k2), "BraceEnd %u", brace_b + 1);
    std::snprintf(k3, sizeof(k3), "Zoom %d", zoom);
    draw_knob_strip(g, k1, k2, k3);
}

void SampleGlitchApp::draw_sample_mode(juce::Graphics& g) {
    auto page = sg::PadPage(engine_.page.load());
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    const auto& voice = pad.voice;
    const bool shift = engine_.shift.load();

    // Soft chips = labeled columns + three-dot subpage cues under B1/B2/B3.
    draw_sample_column_chips(g);

    // Compact brand / pad / tempo under soft row (not the page navigator).
    g.setColour(juce::Colour(0xfffff1e2));
    g.setFont(11.0f);
    g.drawText("Sample Glitch", 8, 32, 120, 12, juce::Justification::centredLeft, false);
    char pads_run[48];
    std::snprintf(pads_run, sizeof(pads_run), "P%d  P1%sP2%s %d",
                  focus + 1,
                  engine_.pads[0].clip.playing ? ">" : ".",
                  engine_.pads[1].clip.playing ? ">" : ".",
                  int(engine_.clock.tempo()));
    g.setColour(juce::Colour(0xffcbbba8));
    g.drawText(pads_run, 140, 32, 172, 12, juce::Justification::centredRight, false);

    draw_waveform(g, 8, 46, 304, 54);

    // Mid brown/grey = envelope graph / filter sweep / play+loop status.
    draw_mid_status(g, pad, page);

    g.setColour(juce::Colour(0xffa89888));
    g.setFont(9.0f);
    auto sample = pad.sample_ptr();
    char meta[96];
    std::snprintf(meta, sizeof(meta), "P%d %s  ·  %s",
                  focus + 1, sample ? sample->name.c_str() : "empty",
                  engine_.status_text().c_str());
    g.drawText(meta, 8, 180, 304, 12, juce::Justification::centredLeft, false);

    // Knob strip = live values for active page only.
    char k1[40], k2[40], k3[40];
    switch (page) {
    case sg::PadPage::Mix:
        std::snprintf(k1, sizeof(k1), "Level\n%.2f", double(pad.level));
        std::snprintf(k2, sizeof(k2), "Delay\n%.2f", double(voice.delay_mix));
        std::snprintf(k3, sizeof(k3), "Reverb\n%.2f", double(voice.reverb_mix));
        break;
    case sg::PadPage::Envs:
        if (shift) {
            std::snprintf(k1, sizeof(k1), "Shape\n%s", sg::amp_mode_name(voice.amp_mode));
            std::snprintf(k2, sizeof(k2), "Sustain\n%.0f%%", double(voice.amp_sustain * 100.f));
            std::snprintf(k3, sizeof(k3), "Release\n%dms", int(voice.amp_release_ms));
        } else {
            std::snprintf(k1, sizeof(k1), "Attack\n%dms", int(voice.amp_attack_ms));
            std::snprintf(k2, sizeof(k2), "Decay\n%dms", int(voice.amp_decay_ms));
            std::snprintf(k3, sizeof(k3), "Sustain\n%.0f%%", double(voice.amp_sustain * 100.f));
        }
        break;
    case sg::PadPage::Pitch:
        if (shift) {
            std::snprintf(k1, sizeof(k1), "PEnvAmt\n%+.0fst", double(voice.pitch_env_amount));
            std::snprintf(k2, sizeof(k2), "PEnvMs\n%dms", int(voice.pitch_env_decay_ms));
            std::snprintf(k3, sizeof(k3), "PEnv\n%s", sg::pitch_env_name(voice.pitch_env_mode));
        } else {
            std::snprintf(k1, sizeof(k1), "Semi\n%+.0fst", double(voice.transpose_semitones));
            std::snprintf(k2, sizeof(k2), "Fine\n%+.0fc", double(voice.fine_cents));
            std::snprintf(k3, sizeof(k3), "Octave\n%+.0f", double(voice.octave));
        }
        break;
    case sg::PadPage::Launch:
        std::snprintf(k1, sizeof(k1), "Level\n%.2f", double(pad.level));
        std::snprintf(k2, sizeof(k2), "SmplLoop\n%s", sg::loop_mode_name(voice.loop_mode));
        std::snprintf(k3, sizeof(k3), "Quant\n%s",
                      pad.use_global_quant ? "GLOBAL" : sg::quant_name(pad.launch_quant));
        break;
    case sg::PadPage::Filter:
        std::snprintf(k1, sizeof(k1), "Cutoff\n%.0f%%", double(voice.filter_base * 100.f));
        std::snprintf(k2, sizeof(k2), "Reso\n%.0f%%", double(voice.filter_reso * 100.f));
        std::snprintf(k3, sizeof(k3), "EnvDepth\n%.0f%%", double(voice.filter_amount * 100.f));
        break;
    case sg::PadPage::FiltEnv:
        std::snprintf(k1, sizeof(k1), "FAtk\n%dms", int(voice.filter_attack_ms));
        std::snprintf(k2, sizeof(k2), "FDec\n%dms", int(voice.filter_decay_ms));
        std::snprintf(k3, sizeof(k3), "Shape\n%s", sg::filter_mode_name(voice.filter_mode));
        break;
    case sg::PadPage::Chop:
        std::snprintf(k1, sizeof(k1), "Start\n%.3f", double(voice.start));
        std::snprintf(k2, sizeof(k2), "End\n%.3f", double(voice.end));
        std::snprintf(k3, sizeof(k3), "SmplLoop\n%s", sg::loop_mode_name(voice.loop_mode));
        break;
    case sg::PadPage::Trim:
    default:
        if (shift) {
            std::snprintf(k1, sizeof(k1), "ZoomS\n%.0f%%", double(pad.zoom_start * 100.f));
            std::snprintf(k2, sizeof(k2), "ZoomE\n%.0f%%", double(pad.zoom_end * 100.f));
            std::snprintf(k3, sizeof(k3), "ZoomL\n%.0f%%", double(pad.zoom_loop * 100.f));
        } else {
            std::snprintf(k1, sizeof(k1), "Start\n%.3f", double(voice.start));
            std::snprintf(k2, sizeof(k2), "End\n%.3f", double(voice.end));
            std::snprintf(k3, sizeof(k3), "LoopPt\n%.3f%s", double(voice.loop_point),
                          engine_.loop_lock.load() ? "*" : "");
        }
        break;
    }
    draw_knob_strip(g, k1, k2, k3);
}

void SampleGlitchApp::draw_project(juce::Graphics& g) {
    draw_soft_labels(g, "SAVE", "LOAD", "NEW", -1);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.setFont(18.0f);
    g.drawText("PROJECT", 8, 28, 200, 22, juce::Justification::centredLeft, false);
    g.setFont(12.0f);
    g.setColour(juce::Colour(0xffa8b4c8));
    g.drawText("Shift+Pad16 only  ·  Pad FX unassigned", 8, 54, 300, 16,
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xfff2ebe0));
    g.drawText("B1  Save  →  MPG/projects/glitch2pad.txt", 8, 86, 304, 18,
               juce::Justification::centredLeft, false);
    g.drawText("B2  Load project", 8, 110, 304, 18, juce::Justification::centredLeft, false);
    g.drawText("B3  New project (demos; clips keep flags)", 8, 134, 304, 18,
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xffa8b4c8));
    g.setFont(11.0f);
    g.drawText("Shift+Sample Select = SAVE SAMPLE to MPG/samples/", 8, 170, 304, 16,
               juce::Justification::centredLeft, false);
    g.drawText(engine_.status_text(), 8, 200, 304, 14, juce::Justification::centredLeft, false);
}

void SampleGlitchApp::draw_browser(juce::Graphics& g) {
    draw_soft_labels(g, "UP\n*.*", "ENTER\n*.*", "LOAD\n*.*", -1);
    g.setColour(juce::Colour(0xfffff1e2));
    g.setFont(14.0f);
    g.drawText("Sample Select", 8, 26, 160, 16, juce::Justification::centredLeft, false);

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
    if (!engine_.browser_root.empty() && folder.rfind(engine_.browser_root, 0) == 0)
        shown = folder.size() == engine_.browser_root.size()
            ? std::string("Samples")
            : std::string("Samples/") + folder.substr(engine_.browser_root.size() + 1);
    else if (!engine_.card.card_top.empty() && folder.rfind(engine_.card.card_top, 0) == 0)
        shown = folder.size() == engine_.card.card_top.size()
            ? std::string("Samples")
            : folder.substr(engine_.card.card_top.size() + 1);
    char title[96];
    std::snprintf(title, sizeof(title), "%s  →  Pad %d",
                  shown.empty() ? "Samples" : shown.c_str(),
                  engine_.focused.load() + 1);
    g.setColour(juce::Colour(0xfff0a030));
    g.setFont(11.0f);
    g.drawText(title, 8, 44, 304, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xffa89888));
    g.setFont(10.0f);
    g.drawText("Samples/ only  ·  wheel scroll=preview  click=enter/load  ·  B1 up",
               8, 58, 304, 12, juce::Justification::centredLeft, false);

    const int row_h = 14;
    const int top = 74;
    const int visible = 9;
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
        g.setColour(sel ? juce::Colour(0xffe8f0ea)
                        : (e.is_folder ? juce::Colour(0xffc4ddcf) : juce::Colour(0xff9bb0a4)));
        juce::String label = (e.is_folder ? "[ ] " : "    ") + juce::String(e.name);
        g.drawText(label, 10, top + row * row_h, 300, row_h, juce::Justification::centredLeft, false);
    }
    if (entries.empty()) {
        g.setColour(juce::Colour(0xff9bb0a4));
        g.drawText("No audio here — demos stay loaded. Drop WAV/AIFF under Samples/",
                   10, 120, 300, 40, juce::Justification::centredLeft, true);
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
