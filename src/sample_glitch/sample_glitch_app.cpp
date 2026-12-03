// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_glitch_app.h"
#include "drivers/card_share.h"
#include "runtime/screen.h"
#include "surface/controls.h"
#include "surface/leds.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <string>

namespace {
// Top strip on every page. Soft chips used to start at y=2 (bottom y=30).
// The bar takes that 2px margin plus 2px off the chip so content under the
// chips stays where it was.
constexpr int k_transport_bar_h = 6;
constexpr int k_soft_bottom = 30;
} // namespace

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
    // Tap Tempo overlay latches wheel in any mode (Ash).
    if (engine_.tempo_overlay.load()) {
        engine_.nudge_tempo_from_wheel(delta, engine_.shift.load());
        return;
    }
    auto page = sg::PadPage(engine_.page.load());
    // Project save: wheel scrolls the name keyboard, or Overwrite / Save As.
    if (page == sg::PadPage::Project && engine_.save_prompt() != sg::SavePrompt::None) {
        engine_.save_wheel(delta);
        return;
    }
    // Browser first — never fall through to pitch nudge. No Shift+wheel vol (Ash).
    if (page == sg::PadPage::Browser) {
        engine_.browser_move(delta);
        return;
    }
    // Pad FX: wheel scrolls effect catalog (assign on click).
    if (page == sg::PadPage::PadFx) {
        engine_.nudge_pad_fx_catalog(delta);
        return;
    }
    // Seq: wheel scrolls steps/notes (Shift held or not). Lock value = Shift+K2 (Ash).
    if (page == sg::PadPage::Sequencer || engine_.in_seq_mode()) {
        if (sixteen_levels_held_) {
            engine_.nudge_seq_zoom(delta > 0 ? 1 : -1);
            return;
        }
        engine_.move_seq_cursor(delta);
        return;
    }
    if (page == sg::PadPage::Global) {
        engine_.clock.nudge_tempo(float(delta));
        return;
    }
    // Chop: wheel does not pitch and does not scroll slices (Ash) — pad press
    // selects/edits the slice that pad owns.
    if (page == sg::PadPage::Chop || engine_.in_chop_mode()) {
        engine_.set_status("CHOP — press pad to select slice");
        return;
    }
    // Sample mode: pitch nudge on focused pad.
    engine_.nudge_edit(2, float(delta));
}

void SampleGlitchApp::handle_wheel_press() {
    // Project save: click enters the highlighted letter, or commits Overwrite / Save As.
    if (sg::PadPage(engine_.page.load()) == sg::PadPage::Project
        && engine_.save_prompt() != sg::SavePrompt::None) {
        engine_.save_click();
        return;
    }
    // Browser: wheel click enters folder or commits focused file to focused pad.
    if (sg::PadPage(engine_.page.load()) == sg::PadPage::Browser) {
        engine_.browser_activate();
        return;
    }
    // Pad FX: wheel click assigns catalog FX into selected slot.
    if (sg::PadPage(engine_.page.load()) == sg::PadPage::PadFx) {
        engine_.assign_pad_fx_from_catalog();
        return;
    }
    // SEQ first — always. Lock param (incl. AutoChop) must never eat wheel-click;
    // Shift+click still toggles notes so a lock can be set without releasing Shift
    // (Ash PR #25). Chop overlay / sample_sub Chop are irrelevant here.
    if (engine_.in_seq_mode() || sg::PadPage(engine_.page.load()) == sg::PadPage::Sequencer) {
        engine_.seq_wheel_click(engine_.shift.load());
        return;
    }
    // Not SEQ: Chop mode does not use wheel click for slice select (pads do).
    if (engine_.in_chop_mode()) {
        engine_.set_status("CHOP — press pad to select slice");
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

            // Hold Mute + pad = quantized audio mute/unmute (does not stop sequence).
            if (mute_held_ && event.pad >= 0 && event.pad < int(sg::k_num_pads)) {
                engine_.toggle_pad_audio_mute(event.pad);
                return;
            }

            // Erase + pad (Ash):
            //   Chop   → erase that pad's chop marker only (sample stays)
            //   SEQ    → clear that pad's sequence notes (sample/params stay)
            //   SAMPLE → clear that pad's sample assignment (sequence stays)
            // No launch/trigger. Beats copy paste / Shift+pad / pad press.
            if (erase_held_ && event.pad >= 0 && event.pad < int(sg::k_num_pads)) {
                if (engine_.in_chop_mode() && engine_.in_sample_mode()) {
                    engine_.erase_chop_for_pad(event.pad);
                    return;
                }
                if (!engine_.is_overlay_page()) {
                    if (engine_.in_seq_mode()) {
                        engine_.clear_pad_lane(event.pad);
                        return;
                    }
                    if (engine_.in_sample_mode()) {
                        engine_.clear_pad_sample(event.pad);
                        return;
                    }
                }
            }

            // Shift+Erase latches copy; release Shift, then next pad pastes.
            // Must beat Shift+pad shortcuts and launch/trigger (Ash).
            if (engine_.copy_armed() && event.pad >= 0 && event.pad < int(sg::k_num_pads)) {
                engine_.paste_copy_to(event.pad);
                return;
            }

            // Hold Pad FX + pad: stay on this Pad FX page and focus that pad's
            // inserts. No launch/stop/retrigger. Beats Shift+pad shortcuts
            // (half/double and the rest). Bare pad (no hold) → sample one-shot.
            if (sg::pad_fx_hold_selects(pad_fx_hold_, event.pad)) {
                engine_.select_pad_fx(event.pad);
                sg::pad_fx_hold_consumed_pad(pad_fx_hold_);
                return;
            }

            if (engine_.shift.load() && event.pad >= 0) {
                // Ash: Shift+pad = ONLY stock shortcuts — never start/stop.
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
                case 12: // PAD 13 TRIM TO START–END (RAM; library safe)
                    engine_.trim_sample_to_region();
                    return;
                case 15: // PAD 16 PROJECT
                    engine_.enter_project_page();
                    return;
                default:
                    return;
                }
            }

            // Chop overlay: pads assign/select/play slices of the focused sample only.
            // Do not launch normal clip/sample hits while Chop is active (Ash).
            if (engine_.in_chop_mode() && engine_.in_sample_mode()) {
                engine_.chop_pad_press(event.pad);
                return;
            }

            if (event.pad >= int(sg::k_num_pads)) return;

            // Route: Pad FX → sample one-shot; SAMPLE → sample; SEQ only → clip
            // toggle; Browser/Global/Project → leave sequences alone (Ash).
            // Never fall through overlays into pad_press (was launching clips
            // from Pad FX).
            const auto route = sg::pad_press_action(
                sg::PadPage(engine_.page.load()),
                sg::PrimaryMode(engine_.primary.load()));

            if (route == sg::PadPressAction::SampleOneShot) {
                // Hold SAMPLE + pad = select without trigger (SAMPLE page only).
                if (sample_held_ && engine_.in_sample_mode() && !engine_.is_overlay_page()) {
                    engine_.select_pad(event.pad);
                    return;
                }
                engine_.pad_press_sample(event.pad, event.midi.value / 127.0f);
                return;
            }

            if (route == sg::PadPressAction::SeqToggle) {
                // Hold SEQ + pad = select without launch/stop (Ash).
                // Record latch writes notes; bare pad launches/stops.
                if (seq_held_) {
                    engine_.select_pad(event.pad);
                    return;
                }
                if (engine_.auto_record.load()) {
                    engine_.live_record_pad_note(event.pad, event.midi.value / 127.0f);
                    return;
                }
                engine_.pad_press(event.pad, event.midi.value / 127.0f);
                return;
            }

            // Browser / Global / Project: ignore bare pad (sequences untouched).
            return;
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
        const bool was = engine_.shift.load();
        engine_.shift.store(pressed);
        if (pressed && !was && engine_.in_seq_mode()
            && sg::PadPage(engine_.page.load()) != sg::PadPage::Browser) {
            seq_shift_locks_ = true;
            seq_shift_k3_last_ = -1; // seed on first Shift+K3 move
            engine_.begin_seq_shift_locks();
        } else if (!pressed && was) {
            seq_shift_k3_last_ = -1;
            if (seq_shift_locks_) {
                seq_shift_locks_ = false;
                engine_.end_seq_shift_locks();
            } else if (sg::PadPage(engine_.page.load()) == sg::PadPage::Browser
                       && sg::PrimaryMode(engine_.browser_return_primary.load())
                              == sg::PrimaryMode::Seq) {
                // Shift gesture accidentally opened Sample Select — leave browser.
                engine_.browser_back();
            }
        }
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
        // Naming a project: Erase deletes the last character (Shift+Erase clears).
        if (engine_.save_prompt() == sg::SavePrompt::Name) {
            if (engine_.shift.load()) engine_.save_clear_name();
            else engine_.save_erase_char();
            return;
        }
        // Shift+Erase latches copy; release Shift, then pad pastes (Ash).
        // Bare Erase+SEQ clears lane; Erase+knob clears that param's automation.
        if (engine_.shift.load()) {
            engine_.arm_copy();
            return;
        }
        if (seq_held_) {
            engine_.clear_focused_lane();
            return;
        }
        engine_.set_status(
            "Erase+pad = sample/notes · Erase+SEQ = lane · Erase+knob = auto · Shift+Erase = copy");
        return;
    }
    if (button == SurfaceButton::Seq) {
        // Track hold for SEQ+pad select-without-launch (Ash; mirrors SAMPLE+pad).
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
    if (button == SurfaceButton::PadFx) {
        // Hold Pad FX + pad = select that pad's FX without launch/stop (Ash).
        // Short press still opens or closes the editor. Close waits for release
        // so a hold can pick a pad and stay on the same slots/params/mix page.
        const bool on = sg::PadPage(engine_.page.load()) == sg::PadPage::PadFx;
        if (sg::pad_fx_button_edge(pad_fx_hold_, on, pressed))
            engine_.enter_pad_fx_page();
        return;
    }
    if (!pressed) return;

    using B = SurfaceButton;
    auto page = sg::PadPage(engine_.page.load());
    const bool shift = engine_.shift.load();

    switch (button) {
    case B::SampleSelect:
        // While SEQ Shift-lock session: never open browser (Ash accidental Select).
        if (seq_shift_locks_ || (shift && engine_.in_seq_mode())) {
            engine_.set_status("SEQ locks — release Shift (Sample Select blocked)");
            break;
        }
        if (shift) engine_.save_focused_sample();
        else engine_.open_browser();
        break;
    case B::Sample:
        // Handled above (press/release for hold+pad select).
        break;
    case B::Play:
        // Resumes pads that were launched before Stop (Ash).
        engine_.start_clock();
        break;
    case B::Stop:
        // Keeps launch arm; Play restores those pads without re-hitting (Ash).
        engine_.stop_clock();
        break;
    case B::TapTempo:
        // Shift+Tap = metronome on/off (confirm). Bare Tap = tempo overlay (Ash).
        if (shift) {
            engine_.toggle_metronome();
            break;
        }
        engine_.toggle_tempo_overlay();
        break;
    case B::Plus:
        // Name screen: −/+ moves between characters (even while Shift selects capitals).
        if (page == sg::PadPage::Project && engine_.save_prompt() == sg::SavePrompt::Name) {
            engine_.save_move_char(1);
            break;
        }
        // Stock Shift++ = redo (never cycles SEQ lock params — Ash).
        if (shift) {
            engine_.redo();
            break;
        }
        if (page == sg::PadPage::PadFx) engine_.reorder_pad_fx_slot(1);
        else if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(1.f);
        else if (engine_.in_seq_mode()) engine_.move_seq_cursor(1);
        else if (page == sg::PadPage::Browser) engine_.browser_move(1);
        else engine_.clock.cycle_global_quant(1);
        break;
    case B::Minus:
        if (page == sg::PadPage::Project && engine_.save_prompt() == sg::SavePrompt::Name) {
            engine_.save_move_char(-1);
            break;
        }
        // Stock Shift+− = undo (incl. SEQ).
        if (shift) {
            engine_.undo();
            break;
        }
        if (page == sg::PadPage::PadFx) engine_.reorder_pad_fx_slot(-1);
        else if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(-1.f);
        else if (engine_.in_seq_mode()) engine_.move_seq_cursor(-1);
        else if (page == sg::PadPage::Browser) engine_.browser_move(-1);
        else engine_.clock.cycle_global_quant(-1);
        break;
    case B::Loop:
        // SEQ Shift+Loop = jump zoom onto brace (Ash). SAMPLE Shift+Loop = reverse
        // (stock; unclaimed on SAMPLE — Loop alone still cycles One-shot/Fwd/Ping).
        // Pad play mode (ONE SHOT / NOTE ON) is Shift+Chop — not LOOP.
        if (shift && engine_.in_seq_mode()) {
            engine_.reveal_seq_brace();
            break;
        }
        if (shift) {
            engine_.toggle_sample_reverse(engine_.focused.load());
            break;
        }
        engine_.cycle_sample_loop(engine_.focused.load());
        break;
    case B::Mute:
        // Hold Mute = modifier. Release = normal pads. Does not stop sequences.
        mute_held_ = pressed;
        if (pressed) engine_.set_status("MUTE + pad · B2=Mute All");
        break;
    case B::TopLeft: // B1
        // Save prompt: B1 cancels. Project menu: B1 opens Save (never writes yet).
        if (page == sg::PadPage::Project && engine_.save_prompt() != sg::SavePrompt::None) {
            engine_.save_cancel();
            break;
        }
        // Browser: Soft B1 = up one folder; exit only at Sample Library root.
        if (page == sg::PadPage::PadFx) {
            auto& pfx = engine_.focus();
            if (pfx.fx_view == sg::PadFxView::Slots) {
                pfx.fx_slot = uint8_t((pfx.fx_slot + 1u) % sg::k_insert_slots);
                engine_.set_status(std::string("slot ") + std::to_string(int(pfx.fx_slot) + 1));
            }
            engine_.set_pad_fx_view(sg::PadFxView::Slots);
        }
        else if (page == sg::PadPage::Chop) {
            // Soft B1 = chop x2 equal slices: 2→4→8→16 (Ash).
            engine_.chop_equal_double();
        }
        else if (page == sg::PadPage::Browser) engine_.browser_back();
        else if (engine_.erase_auto_param.load() >= 0) engine_.cancel_erase_auto();
        else if (page == sg::PadPage::Project) engine_.begin_save();
        else if (engine_.in_seq_mode()) {
            if (shift) engine_.apply_seq_shift_soft(0);
            else engine_.apply_seq_soft(0);
        } else if (shift) engine_.apply_sample_shift_soft(0);
        else engine_.apply_sample_soft(0);
        break;
    case B::TopMiddle: // B2
        // Name screen: B2 deletes the last character. Shift+B2 clears the name.
        if (page == sg::PadPage::Project && engine_.save_prompt() == sg::SavePrompt::Name) {
            if (shift) engine_.save_clear_name();
            else engine_.save_erase_char();
            break;
        }
        if (page == sg::PadPage::Project && engine_.save_prompt() == sg::SavePrompt::Overwrite)
            break;
        // Mute held: performance Mute All (quantized audio mute).
        if (mute_held_) {
            engine_.mute_all_pads();
            break;
        }
        if (page == sg::PadPage::PadFx) engine_.set_pad_fx_view(sg::PadFxView::Params);
        else if (page == sg::PadPage::Chop) {
            // Soft B2 = chop /2 equal slices: 16→8→4→2 (Ash).
            engine_.chop_equal_halve();
        }
        else if (page == sg::PadPage::Browser) engine_.browser_back();
        else if (engine_.erase_auto_param.load() >= 0) engine_.confirm_erase_auto();
        else if (page == sg::PadPage::Project) engine_.load_project();
        else if (engine_.in_seq_mode()) {
            if (shift) engine_.apply_seq_shift_soft(1);
            else engine_.apply_seq_soft(1);
        } else if (shift) engine_.apply_sample_shift_soft(1);
        else engine_.apply_sample_soft(1);
        break;
    case B::TopRight: // B3
        if (page == sg::PadPage::Project && engine_.save_prompt() != sg::SavePrompt::None) {
            engine_.save_commit();
            break;
        }
        if (page == sg::PadPage::PadFx) engine_.set_pad_fx_view(sg::PadFxView::Mixer);
        else if (page == sg::PadPage::Chop) {
            // Soft B3 = erase all chops on focused pad (never the sample) (Ash).
            engine_.clear_all_chops();
        }
        else if (page == sg::PadPage::Project) engine_.new_project();
        else if (page == sg::PadPage::Browser) engine_.browser_back();
        else if (engine_.erase_auto_param.load() >= 0) engine_.cancel_erase_auto();
        else if (engine_.in_seq_mode()) {
            if (shift) engine_.apply_seq_shift_soft(2);
            else engine_.apply_seq_soft(2);
        } else if (shift) engine_.apply_sample_shift_soft(2);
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
        // Press and release are handled above (hold + pad select, short-press toggle).
        break;
    case B::KnobFx:
        // Stock global send — leave unimplemented for now (never jump to Amp).
        engine_.set_status("Knob FX = global send (unimplemented)");
        break;
    case B::NoteRepeat:
        engine_.double_speed();
        break;
    case B::SampleRecord:
        if (seq_shift_locks_ || (shift && engine_.in_seq_mode())) {
            engine_.set_status("SEQ locks — release Shift");
            break;
        }
        engine_.open_browser();
        engine_.set_status("SAMPLE REC → import (record DSP not in slice)");
        break;
    case B::SeqRecord:
        // Record arms note+auto write; never stops clips (Ash).
        engine_.toggle_auto_record();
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
    // Wheel must work even during position-request sync (delta 0 is ignored inside).
    if (control == SurfaceControl::Wheel) {
        knobs_synced_ = true;
        handle_wheel_scroll(input.delta);
        return;
    }
    if (syncing) {
        knobs_synced_ = true;
        return;
    }
    knobs_synced_ = true;

    // Browser: right knob (K3) = preview volume — no Shift (Ash).
    if (page == sg::PadPage::Browser) {
        if (control == SurfaceControl::K3)
            engine_.set_preview_volume(input.value / 127.f);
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
        // While a clip runs, keep playhead locks (Ash: decay record must not
        // strip AutoStart and restart the sample).
        engine_.live_push_focus();
    };
    auto set_start = [&](float t) {
        voice.start = std::clamp(t, 0.f, 1.f);
        if (engine_.loop_lock.load()) voice.loop_point = voice.start;
        // Moving start pulls loop into [start, end] (via clamp_trim_markers).
        push_live();
    };
    auto set_end = [&](float t) {
        voice.end = std::clamp(t, 0.f, 1.f);
        // Moving end pulls loop into [start, end] — never leave loop past end.
        push_live();
    };
    auto auto_for_knob = [&](SurfaceControl c) -> int {
        // Map active page + knob → AutoParam, or -1 if not recorded.
        if (page == sg::PadPage::Trim || page == sg::PadPage::Chop) {
            if (c == SurfaceControl::K1) return int(sg::AutoStart);
            if (c == SurfaceControl::K2) return int(sg::AutoEnd);
            if (c == SurfaceControl::K3 && page == sg::PadPage::Trim) return int(sg::AutoLoop);
            return -1;
        }
        if (page == sg::PadPage::Envs) {
            if (shift) {
                if (c == SurfaceControl::K2) return int(sg::AutoAmpSus);
                if (c == SurfaceControl::K3) return int(sg::AutoAmpRel);
                return -1;
            }
            if (c == SurfaceControl::K1) return int(sg::AutoAmpAtk);
            if (c == SurfaceControl::K2) return int(sg::AutoAmpDec);
            if (c == SurfaceControl::K3) return int(sg::AutoAmpSus);
            return -1;
        }
        if (page == sg::PadPage::Pitch && !shift) {
            if (c == SurfaceControl::K1) return int(sg::AutoPitch);
            if (c == SurfaceControl::K2) return int(sg::AutoFine);
            if (c == SurfaceControl::K3) return int(sg::AutoOct);
            return -1;
        }
        if (page == sg::PadPage::PadFx) {
            // Params + Mixer views: knobs write insert A/B/C (automatable).
            if (pad.fx_view == sg::PadFxView::Params || pad.fx_view == sg::PadFxView::Mixer) {
                if (c == SurfaceControl::K1) return int(sg::AutoFxA);
                if (c == SurfaceControl::K2) return int(sg::AutoFxB);
                if (c == SurfaceControl::K3) return int(sg::AutoFxC);
            }
            return -1;
        }
        if (page == sg::PadPage::Filter) {
            // CUT / RES / TYPE — all automatable; type never moves cutoff (Ash).
            if (c == SurfaceControl::K1) return int(sg::AutoFiltCut);
            if (c == SurfaceControl::K2) return int(sg::AutoFiltReso);
            if (c == SurfaceControl::K3) return int(sg::AutoFiltType);
            return -1;
        }
        if (page == sg::PadPage::FiltEnv) {
            if (c == SurfaceControl::K1) return int(sg::AutoFiltAtk);
            if (c == SurfaceControl::K2) return int(sg::AutoFiltDec);
            // Shape not automated; Shift depth = AutoFiltAmt.
            return -1;
        }
        return -1;
    };
    auto value_for_auto = [&](sg::AutoParam ap) -> float {
        switch (ap) {
        case sg::AutoStart: return voice.start;
        case sg::AutoEnd: return voice.end;
        case sg::AutoLoop: return voice.loop_point;
        case sg::AutoAmpAtk: return voice.amp_attack_ms;
        case sg::AutoAmpDec: return voice.amp_decay_ms;
        case sg::AutoAmpSus: return voice.amp_sustain;
        case sg::AutoAmpRel: return voice.amp_release_ms;
        case sg::AutoPitch: return voice.transpose_semitones;
        case sg::AutoFine: return voice.fine_cents;
        case sg::AutoOct: return voice.octave;
        case sg::AutoFiltCut: return voice.filter_base;
        case sg::AutoFiltReso: return voice.filter_reso;
        case sg::AutoFiltType: return float(voice.filter_type);
        case sg::AutoFiltAmt: return voice.filter_amount;
        case sg::AutoFiltAtk: return voice.filter_attack_ms;
        case sg::AutoFiltDec: return voice.filter_decay_ms;
        case sg::AutoFiltSus: return voice.filter_sustain;
        case sg::AutoFxA: return pad.inserts[pad.fx_slot % sg::k_insert_slots].a;
        case sg::AutoFxB: return pad.inserts[pad.fx_slot % sg::k_insert_slots].b;
        case sg::AutoFxC: return pad.inserts[pad.fx_slot % sg::k_insert_slots].c;
        default: return 0.f;
        }
    };
    auto record_if = [&](SurfaceControl c) {
        const int ap = auto_for_knob(c);
        if (ap < 0) return;
        engine_.record_auto(sg::AutoParam(ap), value_for_auto(sg::AutoParam(ap)));
    };
    // Snapshot undo BEFORE pad-voice mutation so Shift+− restores pre-gesture
    // pitch / defaults, not a half-written knob tick (Ash).
    auto arm_auto_undo = [&](SurfaceControl c) {
        if (!engine_.auto_record.load()) return;
        if (auto_for_knob(c) < 0) return;
        engine_.ensure_undo_point("automation");
    };

    // Stock Erase+knob: clear that parameter's automation (mid-screen toast).
    if (erase_held_ && (control == SurfaceControl::K1 || control == SurfaceControl::K2
                         || control == SurfaceControl::K3)) {
        const int ap = auto_for_knob(control);
        if (ap >= 0) engine_.request_erase_auto(sg::AutoParam(ap));
        else engine_.flash_confirm("no automation");
        return;
    }

    // Pad FX: knobs never touch SEQ brace / sample start-end (Ash).
    // Slots = no-op; Params/Mixer = insert A/B/C (or slot wet) only.
    if (page == sg::PadPage::PadFx
        && (control == SurfaceControl::K1 || control == SurfaceControl::K2
            || control == SurfaceControl::K3)) {
        if (pad.fx_view == sg::PadFxView::Slots) {
            // Catalog/slots page — knobs are not effect functions here.
            return;
        }
        arm_auto_undo(control);
        float t = input.value / 127.f;
        auto& slot = pad.inserts[pad.fx_slot % sg::k_insert_slots];
        if (pad.fx_view == sg::PadFxView::Mixer) {
            // Mixer: K1–K3 = wet (a) for slots 1–3; Shift+K1 = slot 4.
            unsigned si = 0;
            if (control == SurfaceControl::K1) si = shift ? 3u : 0u;
            else if (control == SurfaceControl::K2) si = 1u;
            else si = 2u;
            pad.inserts[si % sg::k_insert_slots].a = t;
            const auto prev = pad.fx_slot;
            pad.fx_slot = uint8_t(si % sg::k_insert_slots);
            engine_.record_auto(sg::AutoFxA, t);
            pad.fx_slot = prev;
            engine_.set_status(std::string("slot ") + std::to_string(int(si) + 1) + " wet");
            return;
        }
        if (control == SurfaceControl::K1) slot.a = t;
        else if (control == SurfaceControl::K2) slot.b = t;
        else slot.c = t;
        record_if(control);
        engine_.set_status("Pad FX param");
        return;
    }

    // Send page (after Mix): K1 type, K2/K3 parameters. Shift edits send 2.
    // Mix knobs stay the per-pad send amounts — they are not edited here.
    if (page == sg::PadPage::Sends
        && (control == SurfaceControl::K1 || control == SurfaceControl::K2
            || control == SurfaceControl::K3)) {
        const unsigned which = shift ? 1u : 0u;
        auto& bus = engine_.sends[which];
        const float t = input.value / 127.f;
        const int knob = control == SurfaceControl::K1 ? 0
            : control == SurfaceControl::K2 ? 1 : 2;
        if (knob == 0) bus.set_type(sg::send_type_from_unit(t));
        else if (knob == 1) bus.set_b(t);
        else bus.set_c(t);
        const char* na = "—";
        const char* nb = "—";
        const char* nc = "—";
        sg::insert_fx_knob_names(bus.type_now(), na, nb, nc);
        const char* what = knob == 0 ? sg::insert_fx_name(bus.type_now())
            : knob == 1 ? nb : nc;
        (void)na;
        engine_.set_status(std::string("Send ") + (which ? "2 " : "1 ") + what);
        return;
    }

    // Stock Shift+K secondaries (Trim zoom S/E only — no zoom-loop knob) (Ash).
    if (!seq_mode && shift && page != sg::PadPage::Global && page != sg::PadPage::PadFx
        && (control == SurfaceControl::K1 || control == SurfaceControl::K2
            || control == SurfaceControl::K3)) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Trim || page == sg::PadPage::Chop) {
            if (control == SurfaceControl::K1) {
                pad.zoom_start = t;
                engine_.set_status("Zoom start");
                return;
            }
            if (control == SurfaceControl::K2) {
                pad.zoom_end = t;
                engine_.set_status("Zoom end");
                return;
            }
            // K3 Shift on Trim: no zoom-level / loop-zoom (Ash).
            return;
        }
        if (page == sg::PadPage::Envs) {
            if (control == SurfaceControl::K1) {
                // Shift+K1 = discrete amp shape across full encoder travel (Ash).
                // Absolute map like Pitch Env Drop/Loop/Off — not incremental cycle.
                voice.amp_mode = sg::amp_mode_from_unit(t);
                push_live();
                engine_.set_status(std::string("Amp ") + sg::amp_mode_name(voice.amp_mode));
                return;
            }
            if (control == SurfaceControl::K2) {
                arm_auto_undo(control);
                voice.amp_sustain = t;
                push_live();
                engine_.record_auto(sg::AutoAmpSus, voice.amp_sustain);
                engine_.set_status("Sustain");
                return;
            }
            if (control == SurfaceControl::K3) {
                arm_auto_undo(control);
                voice.amp_release_ms = 5.f + t * 900.f;
                push_live();
                engine_.record_auto(sg::AutoAmpRel, voice.amp_release_ms);
                engine_.set_status("Release");
                return;
            }
        }
        if (page == sg::PadPage::Pitch || page == sg::PadPage::PitchEnv
            || page == sg::PadPage::Launch) {
            // One Tune page: Shift = pitch-env amount / ms / mode (drop, loop, off) — Ash.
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
                const float ms = 5.f + t * 495.f;
                voice.pitch_env_decay_ms = ms;
                voice.pitch_env_loop_ms = ms;
                push_live();
                engine_.set_status("PitchEnv ms");
                return;
            }
            if (control == SurfaceControl::K3) {
                // 0..1 → drop / loop / off
                const int sel = std::clamp(int(t * 2.999f), 0, 2);
                if (sel == 0) voice.pitch_env_mode = sg::PitchEnvMode::Decay;
                else if (sel == 1) voice.pitch_env_mode = sg::PitchEnvMode::Loop;
                else voice.pitch_env_mode = sg::PitchEnvMode::Off;
                if (voice.pitch_env_mode != sg::PitchEnvMode::Off
                    && std::fabs(voice.pitch_env_amount) < 0.5f)
                    voice.pitch_env_amount = 12.f;
                push_live();
                engine_.set_status(std::string("PitchEnv ") + sg::pitch_env_name(voice.pitch_env_mode));
                return;
            }
        }
        if (page == sg::PadPage::Filter) {
            // Ash: Shift does nothing on Filter page 1 (CUT/RES/TYPE only).
            return;
        }
        if (page == sg::PadPage::FiltEnv) {
            // Shift: sustain / release / depth (Ash).
            if (control == SurfaceControl::K1) {
                voice.filter_sustain = t;
                push_live();
                engine_.record_auto(sg::AutoFiltSus, voice.filter_sustain);
                engine_.set_status("FiltEnv sustain");
                return;
            }
            if (control == SurfaceControl::K2) {
                voice.filter_release_ms = 5.f + t * 900.f;
                push_live();
                engine_.set_status("FiltEnv release");
                return;
            }
            if (control == SurfaceControl::K3) {
                voice.filter_amount = t;
                if (t < 0.02f) {
                    voice.filter_mode = sg::FilterEnvMode::Off;
                } else if (voice.filter_mode == sg::FilterEnvMode::Off) {
                    voice.filter_mode = sg::FilterEnvMode::Adsr;
                }
                push_live();
                engine_.record_auto(sg::AutoFiltAmt, voice.filter_amount);
                engine_.set_status(t < 0.02f ? "FiltEnv depth OFF" : "FiltEnv depth");
                return;
            }
        }
        // Fall through for other Shift+K on pages without a dedicated secondary.
    }

    if (control == SurfaceControl::K1) {
        arm_auto_undo(control);
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_tempo(40.f + t * 200.f);
            return;
        }
        if (seq_mode) {
            // Shift+K1 = PARAM SELECT (lock param). Release → brace start (Ash).
            if (shift) {
                engine_.set_lock_param_from_knob(t);
                return;
            }
            if (seq_tool == sg::SeqSub::Brace || seq_tool == sg::SeqSub::Grid
                || seq_tool == sg::SeqSub::Zoom) {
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
            set_start(t);
            break;
        case sg::PadPage::Chop:
            // Edit selected slice start (pad-owned); not whole-sample pitch/trim.
            engine_.set_chop_edge(false, t);
            break;
        case sg::PadPage::Mix:
            pad.level = t;
            push_live();
            break;
        case sg::PadPage::Envs:
            // Attack only — never force amp_mode (env loop stays independent).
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
        case sg::PadPage::PitchEnv:
            // Pitch Env page dropped — legacy maps to Tune semi.
            voice.transpose_semitones = (t - 0.5f) * 24.f;
            push_live();
            break;
        case sg::PadPage::Launch:
            // Play dropped — legacy maps to Tune semi.
            voice.transpose_semitones = (t - 0.5f) * 24.f;
            push_live();
            break;
        case sg::PadPage::Filter:
            voice.filter_base = t;
            push_live();
            engine_.set_status("Cutoff");
            break;
        case sg::PadPage::FiltEnv:
            // Attack. Depth lives on Shift+K3 (Ash).
            if (voice.filter_mode == sg::FilterEnvMode::Off
                && voice.filter_amount > 0.02f)
                voice.filter_mode = sg::FilterEnvMode::Adsr;
            voice.filter_attack_ms = 0.5f + t * 400.f;
            push_live();
            break;
        default:
            set_start(t);
            break;
        }
        record_if(control);
    } else if (control == SurfaceControl::K2) {
        arm_auto_undo(control);
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_global_quant(sg::LaunchQuant(std::min(5, int(t * 6.f))));
            return;
        }
        if (seq_mode) {
            // Shift+K2 = write lock value on hover step. Release → brace end (Ash).
            if (shift) {
                engine_.set_lock_value_from_unit(t);
                return;
            }
            if (seq_tool == sg::SeqSub::Brace || seq_tool == sg::SeqSub::Grid
                || seq_tool == sg::SeqSub::Zoom) {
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
            set_end(t);
            break;
        case sg::PadPage::Chop:
            engine_.set_chop_edge(true, t);
            break;
        case sg::PadPage::Mix:
            // Send amount into shared send 1 (default Delay). 0 = dry, 1 = full send.
            voice.delay_mix = t;
            push_live();
            engine_.set_status(std::string(sg::insert_fx_name(engine_.sends[0].type_now()))
                               + " send");
            break;
        case sg::PadPage::Envs:
            voice.amp_decay_ms = 5.f + t * 900.f;
            push_live();
            engine_.set_status("Decay");
            break;
        case sg::PadPage::Pitch:
            voice.fine_cents = (t - 0.5f) * 200.f; // ±100 c
            push_live();
            engine_.set_status("Fine");
            break;
        case sg::PadPage::PitchEnv:
            // Pitch Env page dropped — legacy maps to Tune fine.
            voice.fine_cents = (t - 0.5f) * 200.f;
            push_live();
            break;
        case sg::PadPage::Launch:
            // Play dropped — legacy maps to Tune fine.
            voice.fine_cents = (t - 0.5f) * 200.f;
            push_live();
            break;
        case sg::PadPage::Filter:
            voice.filter_reso = t;
            push_live();
            engine_.set_status("Resonance");
            break;
        case sg::PadPage::FiltEnv:
            // Decay only — release is Shift+K2 (Ash).
            if (voice.filter_mode == sg::FilterEnvMode::Off
                && voice.filter_amount > 0.02f)
                voice.filter_mode = sg::FilterEnvMode::Adsr;
            voice.filter_decay_ms = 5.f + t * 800.f;
            voice.filter_loop_ms = 15.f + t * 485.f;
            push_live();
            break;
        default:
            set_end(t);
            break;
        }
        record_if(control);
    } else if (control == SurfaceControl::K3) {
        arm_auto_undo(control);
        float t = input.value / 127.f;
        if (seq_mode) {
            // Shift+K3 = ROTATE brace notes (Ash). Release → Zoom again.
            // Left (value↓) = earlier; right (value↑) = later; one step per detent.
            if (shift) {
                const int v = int(input.value);
                if (seq_shift_k3_last_ < 0) {
                    seq_shift_k3_last_ = v;
                    return;
                }
                const int d = v - seq_shift_k3_last_;
                if (d == 0) return;
                seq_shift_k3_last_ = v;
                // MIDI↑ → later (−); MIDI↓ → earlier (+).
                engine_.rotate_brace(-d);
                return;
            }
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
            // Loop point only — never latches sample LoopMode (Loop button owns that).
            // Clamp into [start, end] (push_live → clamp_trim_markers); not free 0..1.
            voice.loop_point = t;
            if (engine_.loop_lock.load()) voice.loop_point = voice.start;
            push_live();
            break;
        case sg::PadPage::Chop: {
            // K3 = equal split continuous 2..16 (Ash: not capped at 8 / not 2/4/8 only).
            const unsigned n = unsigned(std::clamp(int(t * 14.999f) + 2, 2, 16));
            engine_.equal_chop_split(n);
            break;
        }
        case sg::PadPage::Mix:
            // Send amount into shared send 2 (default Reverb).
            voice.reverb_mix = t;
            push_live();
            engine_.set_status(std::string(sg::insert_fx_name(engine_.sends[1].type_now()))
                               + " send");
            break;
        case sg::PadPage::Envs:
            // K3 = Sustain. Release = Shift+K3. Shape = Shift+K1 (env loop independent).
            voice.amp_sustain = t;
            voice.amp_loop_ms = 5.f + t * 395.f; // kept for legacy step-lock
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
        case sg::PadPage::PitchEnv:
            // Pitch Env page dropped — legacy maps to Tune octave.
            voice.octave = std::clamp(std::round((t - 0.5f) * 12.f), -6.f, 6.f);
            push_live();
            break;
        case sg::PadPage::Launch:
            // Play dropped — legacy maps to Tune octave.
            voice.octave = std::clamp(std::round((t - 0.5f) * 12.f), -6.f, 6.f);
            push_live();
            break;
        case sg::PadPage::Filter: {
            // K3 = filter type suite (LP/HP/BP/NOTCH) — recordable; never moves cutoff.
            voice.filter_type = sg::clamp_filter_type(
                int(t * float(int(sg::FilterType::Count) - 1) + 0.5f));
            push_live();
            engine_.record_auto(sg::AutoFiltType, float(voice.filter_type));
            engine_.set_status(std::string("Filter ") + sg::filter_type_name(voice.filter_type));
            break;
        }
        case sg::PadPage::FiltEnv: {
            // K3 = env shape. Depth is Shift+K3. Never touch cutoff.
            const int shape = std::clamp(int(t * 3.999f), 0, 3);
            voice.filter_mode = sg::FilterEnvMode(shape);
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
        record_if(control);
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
    lights.button(SurfaceButton::SeqRecord,
                  engine_.auto_record.load() ? ButtonLight::Bright : ButtonLight::Dim);
    const bool pad_fx_on = sg::PadPage(engine_.page.load()) == sg::PadPage::PadFx;
    lights.button(SurfaceButton::PadFx, pad_fx_on ? ButtonLight::Bright : ButtonLight::Dim);
    lights.button(SurfaceButton::KnobFx, ButtonLight::Dim); // global send unimplemented
    lights.button(SurfaceButton::TapTempo,
                  engine_.tempo_overlay.load() ? ButtonLight::Bright : ButtonLight::Dim);
    // Chop LED lit while Chop overlay is active (Ash).
    lights.button(SurfaceButton::Chop,
                  engine_.in_chop_mode() ? ButtonLight::Bright : ButtonLight::Dim);
    // Mute LED only while held — Off on release (Ash: stuck Dim looked like mute-on).
    lights.button(SurfaceButton::Mute,
                  mute_held_ ? ButtonLight::Bright : ButtonLight::Off);

    // Pad Bank A only — all 16 pads live here (Ash). Light bank A; dim the rest.
    for (unsigned bank = 0; bank < surface_bank_lights; ++bank)
        lights.bank(bank, bank == 0);
    lights.button(SurfaceButton::PadBank, ButtonLight::Dim);

    // Focused pad = clearly bright; unfocused = dim — edit target must be obvious (Ash).
    // Chop overlay: light pads that own slices; selected / playing brighter.
    const int focus_i = engine_.focused.load();
    const bool chop_on = engine_.in_chop_mode();
    const auto& chop_src = engine_.focus();
    for (unsigned pad = 0; pad < surface_pad_lights; ++pad) {
        if (pad >= sg::k_num_pads) { lights.pad(pad, Rgb {}); continue; }
        const auto& p = engine_.pads[pad];
        const bool focus = int(pad) == focus_i;
        Rgb c {};
        if (chop_on) {
            const int slice = chop_src.slice_for_pad(int(pad));
            const bool assigned = slice >= 0;
            const bool selected = assigned && slice == chop_src.chop_selected;
            const bool playing = assigned && chop_src.voices[sg::k_clip_voices].active()
                && selected;
            const bool lazy_seed = chop_src.chop_lazy_armed && assigned;
            if (playing || (lazy_seed && selected))
                c = Rgb {255, 120, 40}; // playing / lazy source
            else if (selected)
                c = Rgb {255, 210, 70}; // editing this slice
            else if (assigned)
                c = Rgb {90, 160, 255}; // owns a chop
            else
                c = Rgb {12, 12, 16}; // empty in overlay
        } else if (p.audio_muted.load())
            c = focus ? Rgb {72, 72, 88} : Rgb {16, 16, 20}; // muted; focus still readable
        else if (p.held)
            c = focus ? Rgb {255, 95, 115} : Rgb {90, 28, 38};
        else if (p.clip.playing)
            c = focus ? Rgb {255, 195, 55} : Rgb {64, 40, 10}; // play orange, focus brighter
        else if (focus)
            c = Rgb {190, 225, 255}; // bright edit focus
        else if (p.has_sample())
            c = Rgb {16, 12, 22}; // dim loaded, not focused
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
    return "app=sample_glitch pads=" + std::to_string(int(sg::k_num_pads))
        + " bpm=" + std::to_string(int(engine_.clock.tempo()))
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
    // FUI wave well — black + white (Ash ui-refs).
    g.setColour(juce::Colours::black);
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colours::white);
    g.drawRect(x, y, w, h, 1);
    const auto& pad = engine_.focus();
    auto sample = pad.sample_ptr();
    if (!sample || sample->mono.empty() || w <= 2) return;
    const auto& data = sample->mono;
    const size_t n = data.size();
    // Display-only live params: if start/end (etc.) are automated on the playhead
    // step, markers follow that — no audio cost / no second playhead (Ash).
    sg::VoiceParams viz = pad.voice;
    if (pad.clip.playing) {
        const unsigned step = pad.clip.step_index;
        if (step < pad.clip.safe_length())
            viz = sg::apply_step_locks(pad.voice, pad.clip.steps[step]);
    }
    // Shift+K1 = zoom start, Shift+K2 = zoom end — no zoom-level knob (Ash).
    // Keep the marker being zoomed on-screen (don't park it past the window edge).
    const float zs = std::clamp(pad.zoom_start, 0.f, 1.f);
    const float ze = std::clamp(pad.zoom_end, 0.f, 1.f);
    const float z = std::max(zs, ze);
    const float span = std::max(0.05f, 1.f - z * 0.92f);
    const float lo = std::min(viz.start, viz.end);
    const float hi = std::max(viz.start, viz.end);
    float view0 = 0.f;
    if (hi - lo <= span * 0.88f) {
        // Both markers fit — center on the region with a little padding.
        const float mid = 0.5f * (lo + hi);
        view0 = std::clamp(mid - span * 0.5f, 0.f, 1.f - span);
    } else if (ze > zs + 1e-4f) {
        // Zooming end harder: pin end near the right of the window.
        const float right = std::min(1.f, hi + span * 0.06f);
        view0 = std::clamp(right - span, 0.f, 1.f - span);
    } else if (zs > ze + 1e-4f) {
        // Zooming start harder: pin start near the left of the window.
        const float left = std::max(0.f, lo - span * 0.06f);
        view0 = std::clamp(left, 0.f, 1.f - span);
    } else {
        // Equal zoom but region wider than span — keep both edges as close as possible.
        const float mid = 0.5f * (lo + hi);
        view0 = std::clamp(mid - span * 0.5f, 0.f, 1.f - span);
    }
    const float view1 = view0 + span;
    const int mid = y + h / 2;
    g.setColour(juce::Colours::white);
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
    g.setColour(juce::Colour(sg::k_marker_start_argb)); // sample start — green
    g.drawVerticalLine(x_at(viz.start), float(y), float(y + h));
    g.setColour(juce::Colour(sg::k_marker_end_argb)); // sample end — red
    g.drawVerticalLine(x_at(viz.end), float(y), float(y + h));
    g.setColour(juce::Colours::white); // loop
    g.drawVerticalLine(x_at(viz.loop_point), float(y + 2), float(y + h - 2));
    // Chop markers + selected-slice highlight (Ash: pad press shows which chop).
    if (pad.chop_count > 0) {
        if (pad.chop_selected >= 0 && unsigned(pad.chop_selected) < pad.chop_count) {
            float a = 0.f, b = 1.f;
            pad.chop_bounds(unsigned(pad.chop_selected), a, b);
            const int x0 = x_at(a);
            const int x1 = x_at(b);
            g.setColour(juce::Colour(0x55ff4500));
            g.fillRect(x0, y, std::max(1, x1 - x0), h);
        }
        g.setColour(juce::Colour(0xffff4500));
        for (unsigned i = 0; i < pad.chop_count; ++i) {
            const int cx = x_at(pad.chops[i]);
            const bool sel = int(i) == pad.chop_selected;
            g.setColour(sel ? juce::Colours::white : juce::Colour(0xffff4500));
            g.drawVerticalLine(cx, float(y), float(y + h));
            if (i < 9) {
                char num[4];
                std::snprintf(num, sizeof(num), "%u", i + 1);
                g.setFont(sel ? 11.0f : 9.0f);
                g.setColour(juce::Colours::white);
                g.drawSingleLineText(num, cx + 2, y + 10);
                g.setColour(juce::Colour(0xffff4500));
            }
        }
    }
}

void SampleGlitchApp::draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3) {
    draw_soft_labels(g, b1, b2, b3, -1, 0.f);
}

void SampleGlitchApp::draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2,
                                       const char* b3, int active_col, float font_pt) {
    // FUI soft chips — bright white on black; active = orange underline (Ash ui-refs).
    // Sit just under the transport bar. Chip bottom stays at y=30.
    const int soft_y = k_transport_bar_h;
    const int chip_h = k_soft_bottom - soft_y;
    const char* labels[3] = {b1, b2, b3};
    for (int i = 0; i < 3; ++i) {
        const float x = 8.f + float(i) * 104.f;
        const bool on = active_col == i;
        g.setColour(juce::Colours::black);
        g.fillRect(x, float(soft_y), 96.f, float(chip_h));
        g.setColour(juce::Colours::white);
        g.drawRect(x, float(soft_y), 96.f, float(chip_h), 1.f);
        if (on) {
            g.setColour(juce::Colour(0xffff4500));
            g.fillRect(x + 8.f, float(soft_y + chip_h - 3), 80.f, 2.f);
        }
        g.setColour(juce::Colours::white);
        const float pt = font_pt > 0.f ? font_pt : (on ? 11.0f : 10.0f);
        g.setFont(pt);
        g.drawFittedText(labels[i], int(x) + 2, soft_y + 1, 92, chip_h - 2,
                         juce::Justification::centred, 2);
    }
}

void SampleGlitchApp::draw_sample_column_chips(juce::Graphics& g) {
    // Soft chips = page names. Hold Shift: momentary Loop Lock / Normalize under
    // B1/B2 (real secondaries). Filter (B3) stays unchanged — leave Filter alone.
    const int active_col = int(engine_.soft_active_col.load() % 3u);
    if (sg::SampleSub(engine_.sample_sub.load()) == sg::SampleSub::Chop) {
        // Chop ops only — large readable labels, no EQ branding / junk glyphs (Ash).
        draw_soft_labels(g, "x2", "/2", "CLR", -1, 16.0f);
        return;
    }
    char c0[24], c1[24], c2[24];
    sg::format_sample_column_chip(c0, sizeof(c0), 0, engine_.soft_col0.load());
    sg::format_sample_column_chip(c1, sizeof(c1), 1, engine_.soft_col1.load());
    sg::format_sample_column_chip(c2, sizeof(c2), 2, engine_.soft_col2.load());
    if (engine_.shift.load()) {
        // Momentary while Shift held — reflect Loop Lock state; Normalize label.
        std::snprintf(c0, sizeof(c0), "LpLock\n%s",
                      engine_.loop_lock.load() ? "ON" : "OFF");
        std::snprintf(c1, sizeof(c1), "NORM\n");
        // c2 (Filter / FiltEnv) left as page chip — Ash: do not change Filter.
    }
    draw_soft_labels(g, c0, c1, c2, active_col);
}

void SampleGlitchApp::draw_knob_strip(juce::Graphics& g, const char* k1, const char* k2,
                                      const char* k3) {
    // FUI knob strip — white labels always visible (Ash: Params not Shift-only).
    const int y = 196;
    const char* vals[3] = {k1, k2, k3};
    for (int i = 0; i < 3; ++i) {
        const float x = 6.f + float(i) * 106.f;
        g.setColour(juce::Colours::black);
        g.fillRect(x, float(y), 100.f, 36.f);
        g.setColour(juce::Colours::white);
        g.drawRect(x, float(y), 100.f, 36.f, 1.f);
        g.fillRect(x, float(y), 100.f, 2.f);
        g.setColour(juce::Colours::white);
        g.setFont(13.0f);
        g.drawFittedText(vals[i], int(x) + 2, y + 3, 96, 30,
                         juce::Justification::centred, 2);
    }
}

void SampleGlitchApp::draw_adsr_graph(juce::Graphics& g, int x, int y, int w, int h,
                                      float a_ms, float d_ms, float sustain, float r_ms) {
    g.setColour(juce::Colour(0xff0c121c));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xff2a3648));
    g.drawRect(x, y, w, h, 1);
    a_ms = std::max(1.f, a_ms);
    d_ms = std::max(1.f, d_ms);
    r_ms = std::max(1.f, r_ms);
    sustain = std::clamp(sustain, 0.f, 1.f);
    const float sustain_ms = 100.f;
    const float total = a_ms + d_ms + sustain_ms + r_ms;
    auto X = [&](float ms) { return float(x) + float(w - 1) * (ms / total); };
    auto Y = [&](float lvl) { return float(y + h - 3) - float(h - 6) * std::clamp(lvl, 0.f, 1.f); };
    juce::Path path;
    path.startNewSubPath(X(0.f), Y(0.f));
    path.lineTo(X(a_ms), Y(1.f));
    path.lineTo(X(a_ms + d_ms), Y(sustain));
    path.lineTo(X(a_ms + d_ms + sustain_ms), Y(sustain));
    path.lineTo(X(total), Y(0.f));
    g.setColour(juce::Colour(0xfff5d000)); // amp yellow
    g.strokePath(path, juce::PathStrokeType(2.2f));
    g.setColour(juce::Colour(0xff8aa0b8));
    g.setFont(11.0f);
    g.drawText("A", int(X(a_ms * 0.5f)) - 5, y + h - 14, 12, 12, juce::Justification::centred, false);
    g.drawText("D", int(X(a_ms + d_ms * 0.5f)) - 5, y + h - 14, 12, 12, juce::Justification::centred, false);
    g.drawText("S", int(X(a_ms + d_ms + sustain_ms * 0.5f)) - 5, y + 2, 12, 12, juce::Justification::centred, false);
    g.drawText("R", int(X(a_ms + d_ms + sustain_ms + r_ms * 0.5f)) - 5, y + h - 14, 12, 12,
               juce::Justification::centred, false);
}

void SampleGlitchApp::draw_pitch_env_graph(juce::Graphics& g, int x, int y, int w, int h,
                                           float a_ms, float d_ms, float sustain, float amount,
                                           bool looping) {
    g.setColour(juce::Colour(0xff0c121c));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xff2a3648));
    g.drawRect(x, y, w, h, 1);
    a_ms = std::max(1.f, a_ms);
    d_ms = std::max(1.f, d_ms);
    sustain = std::clamp(sustain, 0.f, 1.f);
    const float sustain_ms = looping ? 60.f : 120.f;
    const float total = a_ms + d_ms + sustain_ms;
    auto X = [&](float ms) { return float(x) + float(w - 1) * (ms / total); };
    auto Y = [&](float lvl) { return float(y + h - 3) - float(h - 6) * std::clamp(lvl, 0.f, 1.f); };
    juce::Path path;
    path.startNewSubPath(X(0.f), Y(0.f));
    path.lineTo(X(a_ms), Y(1.f));
    path.lineTo(X(a_ms + d_ms), Y(sustain));
    path.lineTo(X(total), Y(sustain));
    if (looping) {
        // Hint retrigger back toward attack for loop mode.
        path.lineTo(X(total), Y(0.f));
    }
    g.setColour(juce::Colour(0xff3b82f6)); // pitch blue
    g.strokePath(path, juce::PathStrokeType(2.4f));
    g.setColour(juce::Colour(0xff8aa0b8));
    g.setFont(11.0f);
    g.drawText("A", int(X(a_ms * 0.5f)) - 5, y + h - 14, 12, 12, juce::Justification::centred, false);
    g.drawText("D", int(X(a_ms + d_ms * 0.5f)) - 5, y + h - 14, 12, 12, juce::Justification::centred, false);
    g.drawText("S", int(X(a_ms + d_ms + sustain_ms * 0.5f)) - 5, y + 2, 12, 12,
               juce::Justification::centred, false);
    char amt[24];
    std::snprintf(amt, sizeof(amt), "%+.0fst%s", double(amount), looping ? " ·LOOP" : "");
    g.setColour(juce::Colour(0xffe8eef8));
    g.setFont(12.0f);
    g.drawText(amt, x + 4, y + 2, w - 8, 14, juce::Justification::centredRight, false);
}

void SampleGlitchApp::draw_filter_curve(juce::Graphics& g, int x, int y, int w, int h,
                                        sg::FilterType type, float cutoff01, float reso) {
    g.setColour(juce::Colour(0xff0c121c));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xff2a3648));
    g.drawRect(x, y, w, h, 1);
    cutoff01 = std::clamp(cutoff01, 0.f, 1.f);
    reso = std::clamp(reso, 0.f, 1.f);
    const float peak = 1.f + 1.6f * reso;
    juce::Path path;
    bool started = false;
    for (int i = 0; i < w; ++i) {
        const float f = float(i) / float(std::max(1, w - 1)); // 0..1 log-ish axis
        const float d = f - cutoff01;
        float mag = 1.f;
        switch (type) {
        case sg::FilterType::HighPass:
            mag = f < cutoff01 ? std::clamp(f / std::max(0.02f, cutoff01), 0.f, 1.f) : 1.f;
            if (std::fabs(d) < 0.08f) mag *= peak;
            break;
        case sg::FilterType::BandPass:
            mag = std::exp(-22.f * d * d) * peak;
            break;
        case sg::FilterType::Notch:
            mag = 1.f - std::exp(-35.f * d * d) * (0.55f + 0.4f * reso);
            break;
        case sg::FilterType::LowPass:
        default:
            mag = f > cutoff01
                ? std::clamp(1.f - (f - cutoff01) / std::max(0.08f, 1.f - cutoff01), 0.f, 1.f)
                : 1.f;
            if (std::fabs(d) < 0.08f) mag *= peak;
            break;
        }
        mag = std::clamp(mag, 0.f, peak);
        const float px = float(x + i);
        const float py = float(y + h - 3) - float(h - 6) * (mag / peak);
        if (!started) {
            path.startNewSubPath(px, py);
            started = true;
        } else path.lineTo(px, py);
    }
    g.setColour(juce::Colour(0xff22c55e));
    g.strokePath(path, juce::PathStrokeType(2.2f));
    // Cutoff marker.
    const int cx = x + int(float(w - 1) * cutoff01);
    g.setColour(juce::Colour(0xff3b82f6));
    g.drawVerticalLine(cx, float(y + 2), float(y + h - 2));
}

void SampleGlitchApp::draw_mixer_vu(juce::Graphics& g, int x, int y, int w, int h) {
    g.setColour(juce::Colour(0xff141c28));
    g.fillRoundedRectangle(float(x), float(y), float(w), float(h), 4.f);
    g.setColour(juce::Colour(0xff22c55e));
    g.fillRect(x, y, 4, h);
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const int meter_w = (w - 36) / int(sg::k_num_pads);
    for (int i = 0; i < int(sg::k_num_pads); ++i) {
        const float lvl = std::clamp(engine_.pads[size_t(i)].level, 0.f, 1.f);
        const float peak = std::clamp(engine_.pad_peak[size_t(i)].load(), 0.f, 1.f);
        const int mx = x + 16 + i * (meter_w + 8);
        g.setColour(i == focus ? juce::Colour(0xffe8eef8) : juce::Colour(0xff8aa0b8));
        g.setFont(12.0f);
        char lab[8];
        std::snprintf(lab, sizeof(lab), "P%d", i + 1);
        g.drawText(lab, mx, y + 4, meter_w, 14, juce::Justification::centred, false);
        // Level fader track
        g.setColour(juce::Colour(0xff0c121c));
        g.fillRect(mx + meter_w / 2 - 6, y + 22, 12, h - 44);
        g.setColour(juce::Colour(0xffff8c28));
        const int fh = int(float(h - 44) * lvl);
        g.fillRect(mx + meter_w / 2 - 6, y + 22 + (h - 44) - fh, 12, fh);
        // VU peak
        g.setColour(juce::Colour(0xff0c121c));
        g.fillRect(mx + meter_w / 2 + 10, y + 22, 8, h - 44);
        const int ph = int(float(h - 44) * peak);
        g.setColour(peak > 0.85f ? juce::Colour(0xffef4444)
                    : peak > 0.6f ? juce::Colour(0xfff5d000)
                                  : juce::Colour(0xff22c55e));
        g.fillRect(mx + meter_w / 2 + 10, y + 22 + (h - 44) - ph, 8, ph);
        g.setColour(juce::Colour(0xff8aa0b8));
        g.setFont(10.0f);
        char pct[16];
        std::snprintf(pct, sizeof(pct), "%.0f%%", double(lvl * 100.f));
        g.drawText(pct, mx, y + h - 18, meter_w, 14, juce::Justification::centred, false);
    }
}

void SampleGlitchApp::draw_cleared_banner(juce::Graphics& /*g*/) {
    // Retired: Erase+knob clear now uses flash_confirm mid-screen toast (Ash).
    // Top white text sat under chop markers / soft chips and was unreadable.
}

void SampleGlitchApp::draw_mid_status(juce::Graphics& g, const sg::PadCell& pad, sg::PadPage page) {
    // Mid = status / graph only — never a duplicate knob dump. No brown/pink wells.
    // Use playhead step locks for automated knobs (display-only; no env-modulated cutoff).
    sg::VoiceParams voice = pad.voice;
    if (pad.clip.playing) {
        const unsigned step = pad.clip.step_index;
        if (step < pad.clip.safe_length())
            voice = sg::apply_step_locks(pad.voice, pad.clip.steps[step]);
    }

    if (page == sg::PadPage::Sends) {
        const bool shift = engine_.shift.load();
        const unsigned active = shift ? 1u : 0u;
        g.setColour(juce::Colours::black);
        g.fillRect(8, 48, 304, 140);
        g.setColour(juce::Colours::white);
        g.drawRect(8, 48, 304, 140, 1);
        g.fillRect(8, 48, 4, 140);
        for (unsigned i = 0; i < 2; ++i) {
            const int y = 64 + int(i) * 48;
            const auto ty = engine_.sends[i].type_now();
            if (i == active) {
                g.setColour(juce::Colour(0xffff4500));
                g.fillRect(20, y + 22, 88, 2);
            }
            g.setColour(juce::Colours::white);
            g.setFont(16.0f);
            char row[48];
            std::snprintf(row, sizeof(row), "SEND %u", i + 1);
            g.drawText(row, 20, y, 100, 22, juce::Justification::centredLeft, false);
            g.setFont(18.0f);
            g.drawText(sg::insert_fx_name(ty), 130, y, 170, 22,
                       juce::Justification::centredRight, false);
        }
        g.setFont(12.0f);
        g.setColour(juce::Colours::white);
        g.drawText(shift ? "Shift — knobs edit send 2" : "Knobs edit send 1  ·  Shift = send 2",
                   16, 164, 288, 16, juce::Justification::centred, false);
        return;
    }

    if (page == sg::PadPage::Mix) {
        draw_mixer_vu(g, 8, 78, 304, 110);
        if (engine_.auto_record.load()) {
            g.setColour(juce::Colour(0xffff4500));
            g.setFont(11.0f);
            g.drawText("REC", 270, 80, 38, 12, juce::Justification::centredRight, false);
        }
        return;
    }

    if (page == sg::PadPage::Chop) {
        // Wave owns the page; show chop count / selected slice / lazy hint.
        g.setColour(juce::Colours::white);
        g.setFont(11.0f);
        char chop_lab[48];
        if (pad.chop_lazy_armed)
            std::snprintf(chop_lab, sizeof(chop_lab), "lazy… %u", pad.chop_count);
        else if (pad.chop_selected >= 0 && pad.chop_count > 0)
            std::snprintf(chop_lab, sizeof(chop_lab), "slice %d/%u",
                          pad.chop_selected + 1, pad.chop_count);
        else if (pad.chop_count > 0)
            std::snprintf(chop_lab, sizeof(chop_lab), "%u chops", pad.chop_count);
        else
            std::snprintf(chop_lab, sizeof(chop_lab), "pad=lazy");
        g.drawText(chop_lab, 180, 48, 130, 14, juce::Justification::centredRight, false);
        if (engine_.auto_record.load()) {
            g.setColour(juce::Colour(0xffff4500));
            g.setFont(10.0f);
            g.drawText("REC", 280, 62, 30, 12, juce::Justification::centredRight, false);
        }
        return;
    }

    if (page == sg::PadPage::Trim) {
        // Single current sample-loop mode only — never sticky launch ONE SHOT under it.
        g.setColour(juce::Colours::black);
        g.fillRect(8, 156, 304, 28);
        g.setColour(juce::Colours::white);
        g.drawRect(8, 156, 304, 28, 1);
        g.setFont(16.0f);
        g.drawText(sg::loop_mode_name(voice.loop_mode), 16, 158, 220, 24,
                   juce::Justification::centredLeft, false);
        if (engine_.auto_record.load()) {
            g.setColour(juce::Colour(0xffff4500));
            g.setFont(12.0f);
            g.drawText("REC AUTO", 210, 160, 90, 20, juce::Justification::centredRight, false);
        }
        return;
    }

    if (page == sg::PadPage::Pitch || page == sg::PadPage::PitchEnv
        || page == sg::PadPage::Launch) {
        // Tune: wave above (draw_sample_mode, same rect as Filter) + pitch-env
        // graph in this well (Ash). Never SEM/FIN/OCT dump.
        g.setColour(juce::Colours::black);
        g.fillRect(8, 100, 304, 90);
        g.setColour(juce::Colours::white);
        g.drawRect(8, 100, 304, 90, 1);
        g.fillRect(8, 100, 4, 90);
        draw_pitch_env_graph(g, 16, 106, 292, 62,
                             voice.pitch_env_attack_ms, voice.pitch_env_decay_ms,
                             voice.pitch_env_sustain, voice.pitch_env_amount,
                             voice.pitch_env_mode == sg::PitchEnvMode::Loop);
        g.setColour(juce::Colours::white);
        g.setFont(14.0f);
        g.drawText(sg::pitch_env_name(voice.pitch_env_mode), 16, 170, 292, 16,
                   juce::Justification::centred, false);
        return;
    }

    if (page == sg::PadPage::Filter) {
        // Page 1: wave above (draw_sample_mode) + filter curve mid (Ash).
        // CUT = filter_base only — never live env-modulated cutoff.
        g.setColour(juce::Colours::black);
        g.fillRect(8, 100, 304, 90);
        g.setColour(juce::Colours::white);
        g.drawRect(8, 100, 304, 90, 1);
        g.fillRect(8, 100, 4, 90);
        draw_filter_curve(g, 16, 106, 292, 62,
                          voice.filter_type, voice.filter_base, voice.filter_reso);
        g.setColour(juce::Colours::white);
        g.setFont(14.0f);
        g.drawText(sg::filter_type_name(voice.filter_type), 16, 170, 292, 16,
                   juce::Justification::centred, false);
        return;
    }

    if (page == sg::PadPage::FiltEnv) {
        // Page 2: filter envelope like Amp (Ash).
        g.setColour(juce::Colours::black);
        g.fillRect(8, 100, 304, 90);
        g.setColour(juce::Colours::white);
        g.drawRect(8, 100, 304, 90, 1);
        g.fillRect(8, 100, 4, 90);
        draw_adsr_graph(g, 16, 106, 292, 62,
                        voice.filter_attack_ms, voice.filter_decay_ms,
                        voice.filter_sustain, voice.filter_release_ms);
        g.setColour(juce::Colours::white);
        g.setFont(14.0f);
        g.drawText(sg::filter_mode_name(voice.filter_mode), 16, 170, 292, 16,
                   juce::Justification::centred, false);
        return;
    }

    g.setColour(juce::Colours::black);
    g.fillRect(8, 100, 304, 90);
    g.setColour(juce::Colours::white);
    g.drawRect(8, 100, 304, 90, 1);
    g.fillRect(8, 100, 4, 90);

    if (page == sg::PadPage::Envs) {
        draw_adsr_graph(g, 16, 106, 292, 62,
                        voice.amp_attack_ms, voice.amp_decay_ms,
                        voice.amp_sustain, voice.amp_release_ms);
        g.setColour(juce::Colours::white);
        g.setFont(14.0f);
        g.drawText(sg::amp_mode_name(voice.amp_mode), 16, 170, 292, 16,
                   juce::Justification::centred, false);
        return;
    }

    // Fallback: current sample-loop mode only — never dual-lit launch under it.
    g.setColour(juce::Colours::white);
    g.setFont(20.0f);
    g.drawText(sg::loop_mode_name(voice.loop_mode), 18, 130, 280, 28,
               juce::Justification::centred, false);
    if (engine_.auto_record.load()) {
        g.setColour(juce::Colour(0xffff4500));
        g.setFont(12.0f);
        g.drawText("REC AUTO", 230, 104, 78, 14, juce::Justification::centredRight, false);
    }
}

void SampleGlitchApp::draw_seq_mode(juce::Graphics& g) {
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    const int armed = engine_.lock_step.load(std::memory_order_relaxed);
    const auto lock_ap = engine_.current_lock_param();
    const juce::Colour lock_col(sg::auto_param_argb(lock_ap));
    const juce::Colour note_col(0xffffffff); // FUI: notes white; orange reserved for REC/FX
    const auto shape = engine_.current_lock_shape();

    // Soft B1–B3 = lock shapes over brace (brace/zoom stay on knobs).
    const bool shift_locks = engine_.shift.load();
    char b1[28], b2[20], b3[20];
    std::snprintf(b1, sizeof(b1), "%s", sg::lock_shape_chip(shape));
    std::snprintf(b2, sizeof(b2), "x2\nRES");
    std::snprintf(b3, sizeof(b3), "/2\nRES");
    draw_soft_labels(g, b1, b2, b3, shift_locks ? 0 : -1);

    const unsigned raw_len = pad.clip.length;
    const unsigned len = (raw_len == 0 || raw_len > sg::k_max_steps) ? 32u : raw_len;
    const int zoom = engine_.seq_zoom_clamped();
    const int view = engine_.seq_view_clamped();
    const unsigned show = unsigned(std::min(zoom, int(len)));
    const int cursor = engine_.seq_cursor_clamped();
    const unsigned brace_a = pad.clip.safe_loop_start();
    const unsigned brace_b = pad.clip.safe_loop_end();

    // FUI lock bar: white on black; SEQ chip orange only if REC (Ash).
    g.setColour(juce::Colours::black);
    g.fillRect(8, 32, 304, 22);
    g.setColour(juce::Colours::white);
    g.drawRect(8, 32, 304, 22, 1);
    if (engine_.auto_record.load()) {
        g.setColour(juce::Colour(0xffff4500));
        g.fillRect(10, 35, 40, 16);
        g.setColour(juce::Colours::black);
    } else {
        g.setColour(juce::Colours::white);
        g.drawRect(10, 35, 40, 16, 1);
        g.setColour(juce::Colours::white);
    }
    g.setFont(11.0f);
    g.drawText("SEQ", 10, 35, 40, 16, juce::Justification::centred, false);

    float lock_v = 0.f;
    if (cursor >= 0 && cursor < int(pad.clip.safe_length()))
        lock_v = sg::seq_step_auto_value(pad.clip.steps[size_t(cursor)], lock_ap, pad.voice);
    char lock_val[32];
    sg::format_auto_param_value(lock_val, sizeof(lock_val), lock_ap, lock_v);

    // Shift held: large param name next to SEQ so selection is obvious (Ash).
    // Value lives on K2 label while Shift; brace labels return on release.
    if (shift_locks) {
        g.setColour(lock_col);
        g.setFont(18.0f);
        g.drawText(sg::auto_param_lock_label(lock_ap), 56, 32, 250, 22,
                   juce::Justification::centredLeft, false);
    } else {
        g.setColour(lock_col);
        g.setFont(13.0f);
        g.drawText(sg::auto_param_lock_label(lock_ap), 56, 33, 148, 20,
                   juce::Justification::centredLeft, false);
        g.setColour(juce::Colours::white);
        g.setFont(18.0f);
        g.drawText(lock_val, 200, 32, 108, 22, juce::Justification::centredRight, false);
    }

    const int lane_y = 56;
    const int lane_h = 134;
    g.setColour(juce::Colours::black);
    g.fillRect(8, lane_y, 304, lane_h);
    g.setColour(juce::Colours::white);
    g.drawRect(8, lane_y, 304, lane_h, 1);
    const float step_w = 304.f / float(std::max(1u, show));
    const int slot_h = lane_h - 12;
    for (unsigned i = 0; i < show; ++i) {
        const unsigned abs = unsigned(view) + i;
        if (abs >= len) break;
        const auto& st = pad.clip.steps[abs];
        const bool on = st.on;
        const bool in_br = abs >= brace_a && abs <= brace_b;
        const bool cur = int(abs) == cursor;
        const bool is_armed = armed >= 0 && abs == unsigned(armed);
        const bool has_this_lock = st.has_auto(lock_ap);
        juce::Colour fill = in_br ? juce::Colour(0xff1a1a1a) : juce::Colour(0xff0a0a0a);
        int bar_h = on ? slot_h : 4;
        // Lock curves stay drawn without Shift (Ash). Shift only edits.
        // Always reflect note on/off — AutoChop (and any lock) must not hide
        // wheel-click toggles behind a lock-coloured bar (Ash PR #25).
        if (has_this_lock) {
            const float unit = sg::auto_param_to_unit(
                lock_ap, sg::seq_step_auto_value(st, lock_ap, pad.voice));
            bar_h = std::max(3, int(float(slot_h) * std::clamp(unit, 0.05f, 1.f)));
            if (on) fill = lock_col;
            else {
                // Empty step with a lock value (K2/shape on empty): ghost the bar
                // so wheel-click adding/removing the note stays obvious.
                bar_h = std::max(3, bar_h / 3);
                fill = lock_col.withMultipliedAlpha(in_br ? 0.28f : 0.16f);
            }
        } else if (shift_locks) {
            const float unit = sg::auto_param_to_unit(
                lock_ap, sg::seq_step_auto_value(st, lock_ap, pad.voice));
            bar_h = std::max(3, int(float(slot_h) * std::clamp(unit, 0.05f, 1.f)));
            if (on) fill = note_col;
            else fill = lock_col.withMultipliedAlpha(in_br ? 0.35f : 0.18f);
        } else if (on) {
            fill = note_col;
        }
        const int bx = 8 + int(i * step_w) + 1;
        const int bw = std::max(2, int(step_w) - 2);
        const int by = lane_y + 6 + (slot_h - bar_h);
        g.setColour(fill);
        g.fillRect(bx, by, bw, bar_h);
        if (is_armed) {
            g.setColour(juce::Colour(0xff3b82f6));
            g.drawRect(8 + int(i * step_w), lane_y + 2, std::max(3, int(step_w)), lane_h - 4, 2);
        } else if (cur) {
            g.setColour(juce::Colour(0xff38bdf8));
            g.drawRect(8 + int(i * step_w), lane_y + 3, std::max(3, int(step_w)), lane_h - 6, 2);
        }
    }
    // SEQ loop brace: start green, end red (Ash).
    if (brace_a >= unsigned(view) && brace_a < unsigned(view) + show) {
        int x = 8 + int(float(brace_a - unsigned(view)) * step_w);
        g.setColour(juce::Colour(sg::k_marker_start_argb));
        g.drawVerticalLine(x, float(lane_y), float(lane_y + lane_h));
    }
    if (brace_b >= unsigned(view) && brace_b < unsigned(view) + show) {
        int x = 8 + int(float(brace_b - unsigned(view) + 1) * step_w) - 1;
        g.setColour(juce::Colour(sg::k_marker_end_argb));
        g.drawVerticalLine(x, float(lane_y), float(lane_y + lane_h));
    }
    // Vertical playhead over notes: scrolls/loops inside brace start–end for the
    // focused pad. Yellow, not the blue edit/lock bounding box. Top orange bar stays.
    {
        const unsigned brace_len = pad.clip.brace_length();
        const float abs_step = sg::brace_playhead_step(
            engine_.clock.sample_pos(), engine_.clock.samples_per_beat(), brace_a, brace_len);
        const float x_f = 8.f + (abs_step - float(view)) * step_w;
        constexpr float lane_l = 8.f;
        constexpr float lane_r = 8.f + 304.f;
        if (x_f >= lane_l - 1.f && x_f <= lane_r + 1.f) {
            const int px = int(std::lround(double(x_f)));
            const int clamped = std::clamp(px, 8, 8 + 304 - 2);
            g.setColour(juce::Colour(sg::k_seq_playhead_argb));
            g.fillRect(clamped, lane_y + 1, 2, lane_h - 2);
        }
    }

    if (engine_.auto_record.load()) {
        g.setColour(juce::Colour(0xffef4444));
        g.setFont(11.0f);
        g.drawText("REC", 280, 52, 32, 12, juce::Justification::centredRight, false);
    }

    char k1[40], k2[40], k3[40];
    if (shift_locks) {
        // Shift: K1 = PARAM SELECT, K2 = value, K3 = ROTATE (Ash).
        std::snprintf(k1, sizeof(k1), "PARAM\nSELECT");
        std::snprintf(k2, sizeof(k2), "%s", lock_val);
        std::snprintf(k3, sizeof(k3), "ROTATE");
    } else {
        std::snprintf(k1, sizeof(k1), "BraceStart %u", brace_a + 1);
        std::snprintf(k2, sizeof(k2), "BraceEnd %u", brace_b + 1);
        std::snprintf(k3, sizeof(k3), "Zoom %d", zoom);
    }
    draw_knob_strip(g, k1, k2, k3);
}

void SampleGlitchApp::draw_sample_mode(juce::Graphics& g) {
    auto page = sg::PadPage(engine_.page.load());
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    // Live display voice: merge playhead step locks so automated knobs show live values
    // (markers/knob strip only — not a second audio path) (Ash).
    sg::VoiceParams voice = pad.voice;
    if (pad.clip.playing) {
        const unsigned step = pad.clip.step_index;
        if (step < pad.clip.safe_length())
            voice = sg::apply_step_locks(pad.voice, pad.clip.steps[step]);
    }
    const bool shift = engine_.shift.load();

    draw_sample_column_chips(g);

    g.setColour(juce::Colour(0xffe8eef8));
    g.setFont(12.0f);
    char pads_run[48];
    std::snprintf(pads_run, sizeof(pads_run), "P%d  %d bpm", focus + 1, int(engine_.clock.tempo()));
    g.drawText(pads_run, 8, 32, 304, 14, juce::Justification::centredLeft, false);

    // Trim/Chop: big wave. Filter: wave top + curve mid. Tune: same wave above
    // the pitch-env graph. Mix: shrink for VU. FiltEnv: envelope graph owns mid.
    if (page == sg::PadPage::Chop) {
        draw_waveform(g, 8, 48, 304, 140); // chops later; wave owns the page now
    } else if (page == sg::PadPage::Trim) {
        draw_waveform(g, 8, 48, 304, 100);
    } else if (page == sg::PadPage::Filter) {
        draw_waveform(g, 8, 48, 304, 48); // Filter page 1 — wave above curve
    } else if (page == sg::PadPage::Mix) {
        draw_waveform(g, 8, 48, 304, 26);
    } else if (page == sg::PadPage::Sends) {
        // Send editor owns the middle.
    } else if (page == sg::PadPage::Pitch || page == sg::PadPage::PitchEnv
               || page == sg::PadPage::Launch) {
        // Same band Filter uses above its curve. Pitch-env graph stays in the well.
        draw_waveform(g, 8, 48, 304, 48);
    } else if (page == sg::PadPage::FiltEnv) {
        // envelope graph owns mid
    } else {
        draw_waveform(g, 8, 48, 304, 48);
    }
    draw_mid_status(g, pad, page);

    // Knob strip = large abbreviated labels + values (once; not also in mid).
    char k1[40], k2[40], k3[40];
    switch (page) {
    case sg::PadPage::Mix:
        std::snprintf(k1, sizeof(k1), "LVL\n%.2f", double(pad.level));
        std::snprintf(k2, sizeof(k2), "%s\n%.2f",
                      sg::insert_fx_chip(engine_.sends[0].type_now()),
                      double(voice.delay_mix));
        std::snprintf(k3, sizeof(k3), "%s\n%.2f",
                      sg::insert_fx_chip(engine_.sends[1].type_now()),
                      double(voice.reverb_mix));
        break;
    case sg::PadPage::Sends: {
        const unsigned which = shift ? 1u : 0u;
        const auto ty = engine_.sends[which].type_now();
        const char* na = "—";
        const char* nb = "—";
        const char* nc = "—";
        sg::insert_fx_knob_names(ty, na, nb, nc);
        std::snprintf(k1, sizeof(k1), "TYPE\n%s", sg::insert_fx_name(ty));
        std::snprintf(k2, sizeof(k2), "%s\n%.0f%%", nb,
                      double(engine_.sends[which].b_now() * 100.f));
        std::snprintf(k3, sizeof(k3), "%s\n%.0f%%", nc,
                      double(engine_.sends[which].c_now() * 100.f));
        (void)na;
        break;
    }
    case sg::PadPage::Envs:
        if (shift) {
            // Same string as under the ADSR graph — was ENV AD / ENV FULL vs ENV LOOP*.
            std::snprintf(k1, sizeof(k1), "%s", sg::amp_mode_name(voice.amp_mode));
            std::snprintf(k2, sizeof(k2), "SUS\n%.0f%%", double(voice.amp_sustain * 100.f));
            std::snprintf(k3, sizeof(k3), "REL\n%dms", int(voice.amp_release_ms));
        } else {
            std::snprintf(k1, sizeof(k1), "ATK\n%dms", int(voice.amp_attack_ms));
            std::snprintf(k2, sizeof(k2), "DEC\n%dms", int(voice.amp_decay_ms));
            std::snprintf(k3, sizeof(k3), "SUS\n%.0f%%", double(voice.amp_sustain * 100.f));
        }
        break;
    case sg::PadPage::Pitch:
    case sg::PadPage::PitchEnv: // legacy → Tune
    case sg::PadPage::Launch:   // legacy → Tune
        // One Tune page: default SEM/FIN/OCT; Shift = amount / ms / mode (Ash).
        // Values only above knobs — mid is the pitch-env graph.
        if (shift) {
            const float ms = voice.pitch_env_mode == sg::PitchEnvMode::Loop
                ? voice.pitch_env_loop_ms : voice.pitch_env_decay_ms;
            std::snprintf(k1, sizeof(k1), "AMT\n%+.0f", double(voice.pitch_env_amount));
            std::snprintf(k2, sizeof(k2), "MS\n%dms", int(ms));
            std::snprintf(k3, sizeof(k3), "MODE\n%s", sg::pitch_env_name(voice.pitch_env_mode));
        } else {
            std::snprintf(k1, sizeof(k1), "SEM\n%+.0f", double(voice.transpose_semitones));
            std::snprintf(k2, sizeof(k2), "FIN\n%+.0f", double(voice.fine_cents));
            std::snprintf(k3, sizeof(k3), "OCT\n%+.0f", double(voice.octave));
        }
        break;
    case sg::PadPage::Filter:
        // Page 1: cutoff / resonance / type — Shift does nothing (Ash).
        std::snprintf(k1, sizeof(k1), "CUT\n%.0f%%", double(voice.filter_base * 100.f));
        std::snprintf(k2, sizeof(k2), "RES\n%.0f%%", double(voice.filter_reso * 100.f));
        std::snprintf(k3, sizeof(k3), "TYPE\n%s", sg::filter_type_name(voice.filter_type));
        break;
    case sg::PadPage::FiltEnv:
        // Page 2: A/D/shape; Shift = sustain / release / depth (Ash).
        if (shift) {
            std::snprintf(k1, sizeof(k1), "SUS\n%.0f%%", double(voice.filter_sustain * 100.f));
            std::snprintf(k2, sizeof(k2), "REL\n%dms", int(voice.filter_release_ms));
            std::snprintf(k3, sizeof(k3), "DEP\n%.0f%%", double(voice.filter_amount * 100.f));
        } else {
            std::snprintf(k1, sizeof(k1), "ATK\n%dms", int(voice.filter_attack_ms));
            std::snprintf(k2, sizeof(k2), "DEC\n%dms", int(voice.filter_decay_ms));
            std::snprintf(k3, sizeof(k3), "SHP\n%s", sg::filter_mode_name(voice.filter_mode));
        }
        break;
    case sg::PadPage::Chop: {
        float a = voice.start, b = voice.end;
        if (pad.chop_selected >= 0 && pad.chop_count > 0)
            pad.chop_bounds(unsigned(pad.chop_selected), a, b);
        else if (pad.chop_count > 0)
            pad.chop_bounds(0, a, b);
        std::snprintf(k1, sizeof(k1), "ST\n%.2f", double(a));
        std::snprintf(k2, sizeof(k2), "EN\n%.2f", double(b));
        std::snprintf(k3, sizeof(k3), "N\n%u",
                      pad.chop_count >= 2 ? pad.chop_count : 0u);
        break;
    }
    case sg::PadPage::Trim:
    default:
        // Shift: zoom start / zoom end only — no zoom-level knob (Ash).
        if (shift) {
            std::snprintf(k1, sizeof(k1), "ZS\n%.0f%%", double(pad.zoom_start * 100.f));
            std::snprintf(k2, sizeof(k2), "ZE\n%.0f%%", double(pad.zoom_end * 100.f));
            std::snprintf(k3, sizeof(k3), "LP\n%.2f%s", double(voice.loop_point),
                          engine_.loop_lock.load() ? "*" : "");
        } else {
            std::snprintf(k1, sizeof(k1), "ST\n%.2f", double(voice.start));
            std::snprintf(k2, sizeof(k2), "EN\n%.2f", double(voice.end));
            std::snprintf(k3, sizeof(k3), "LP\n%.2f%s", double(voice.loop_point),
                          engine_.loop_lock.load() ? "*" : "");
        }
        break;
    }
    draw_knob_strip(g, k1, k2, k3);
}

void SampleGlitchApp::draw_project(juce::Graphics& g) {
    const auto prompt = engine_.save_prompt();
    if (prompt == sg::SavePrompt::Name) {
        draw_soft_labels(g, "CANCEL", "BACK", "DO IT", -1);
        g.setColour(juce::Colours::white);
        g.setFont(16.0f);
        g.drawText("NAME", 8, 34, 200, 18, juce::Justification::centredLeft, false);

        const std::string name = engine_.save_name();
        const unsigned cur = engine_.save_cursor();
        const int cell = 16;
        const int name_y = 58;
        g.setFont(14.0f);
        for (unsigned i = 0; i <= name.size() && i <= sg::k_project_name_max; ++i) {
            const int x = 8 + int(i) * cell;
            const bool on = i == cur;
            if (on) {
                g.setColour(juce::Colour(0xffff4500));
                g.fillRect(x, name_y, cell - 2, 20);
                g.setColour(juce::Colours::black);
            } else {
                g.setColour(juce::Colours::white);
            }
            if (i < name.size()) {
                const char glyph[2] = {name[i], '\0'};
                g.drawText(glyph, x, name_y, cell - 2, 20, juce::Justification::centred, false);
            } else if (on) {
                g.drawText("_", x, name_y, cell - 2, 20, juce::Justification::centred, false);
            }
        }

        char window[16] = {};
        int highlight = 0;
        engine_.save_glyph_window(window, 11, highlight);
        const int key_y = 96;
        const int key_w = 26;
        const int key_x0 = 8;
        g.setFont(15.0f);
        for (int i = 0; i < 11; ++i) {
            const int x = key_x0 + i * key_w;
            if (i == highlight) {
                g.setColour(juce::Colours::white);
                g.fillRect(x, key_y, key_w - 3, 26);
                g.setColour(juce::Colours::black);
            } else {
                g.setColour(juce::Colour(0xffa8b4c8));
                g.drawRect(float(x), float(key_y), float(key_w - 3), 26.f, 1.f);
                g.setColour(juce::Colours::white);
            }
            const char glyph[2] = {window[i], '\0'};
            g.drawText(glyph, x, key_y, key_w - 3, 26, juce::Justification::centred, false);
        }
        g.setColour(juce::Colour(0xffa8b4c8));
        g.setFont(11.0f);
        g.drawText("wheel = letter    click = enter    Shift = capitals", 8, 132, 304, 14,
                   juce::Justification::centredLeft, false);
        g.drawText("- / + moves onto a letter    B2 deletes the last", 8, 148, 304, 14,
                   juce::Justification::centredLeft, false);
        g.drawText("click on a letter already in the name replaces it", 8, 164, 304, 14,
                   juce::Justification::centredLeft, false);
        g.setColour(juce::Colours::white);
        g.drawText(engine_.status_text(), 8, 186, 304, 14, juce::Justification::centredLeft, false);
        return;
    }
    if (prompt == sg::SavePrompt::Overwrite) {
        draw_soft_labels(g, "CANCEL", "", "DO IT", -1);
        g.setColour(juce::Colours::white);
        g.setFont(16.0f);
        g.drawText("SAVE", 8, 36, 200, 18, juce::Justification::centredLeft, false);
        g.setFont(12.0f);
        g.setColour(juce::Colour(0xffa8b4c8));
        const std::string named = engine_.project_name().empty() ? std::string("this project")
                                                                  : engine_.project_name();
        g.drawText(named, 8, 58, 304, 16, juce::Justification::centredLeft, false);
        const bool overwrite = engine_.save_choice() == sg::SaveChoice::Overwrite;
        auto box = [&](int x, const char* label, bool on) {
            if (on) {
                g.setColour(juce::Colours::white);
                g.fillRect(x, 88, 140, 36);
                g.setColour(juce::Colours::black);
            } else {
                g.setColour(juce::Colour(0xffa8b4c8));
                g.drawRect(float(x), 88.f, 140.f, 36.f, 1.f);
                g.setColour(juce::Colours::white);
            }
            g.setFont(13.0f);
            g.drawText(label, x, 88, 140, 36, juce::Justification::centred, false);
        };
        box(8, "OVERWRITE", overwrite);
        box(160, "SAVE AS", !overwrite);
        g.setColour(juce::Colour(0xffa8b4c8));
        g.setFont(11.0f);
        g.drawText("wheel left / right    click commits", 8, 136, 304, 14,
                   juce::Justification::centredLeft, false);
        g.drawText("Save As opens the name, already filled in", 8, 152, 304, 14,
                   juce::Justification::centredLeft, false);
        g.setColour(juce::Colours::white);
        g.drawText(engine_.status_text(), 8, 186, 304, 14, juce::Justification::centredLeft, false);
        return;
    }

    draw_soft_labels(g, "SAVE", "LOAD", "NEW", -1);
    g.setColour(juce::Colours::white);
    g.setFont(18.0f);
    g.drawText("PROJECT", 8, 36, 200, 22, juce::Justification::centredLeft, false);
    g.setFont(13.0f);
    g.drawText("B1  Save", 8, 70, 304, 18, juce::Justification::centredLeft, false);
    g.drawText("B2  Load project", 8, 94, 304, 18, juce::Justification::centredLeft, false);
    g.drawText("B3  New project — blank pads", 8, 118, 304, 18,
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xffa8b4c8));
    g.setFont(11.0f);
    g.drawText("Save asks for a name, or overwrite / save as.", 8, 150, 304, 14,
               juce::Justification::centredLeft, false);
    g.drawText("New project clears notes, samples, and settings.", 8, 166, 304, 14,
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colours::white);
    g.drawText(engine_.status_text(), 8, 190, 304, 14, juce::Justification::centredLeft, false);
}

void SampleGlitchApp::draw_browser(juce::Graphics& g) {
    // Full-screen readable list. No Up/Enter/Load soft chrome — wheel navigates.
    // Soft B1 Back climbs folders; exits only at Sample Library root.
    std::string folder;
    std::vector<sg::BrowserEntry> entries;
    int cursor = 0;
    {
        std::lock_guard<std::mutex> guard(engine_.browser_lock);
        folder = engine_.browser_folder;
        entries = engine_.browser_entries;
        cursor = engine_.browser_cursor.load();
    }
    // Soft B1 Back chip + path under Sample Library.
    draw_soft_labels(g, "BACK", "", "", 0);
    std::string shown = "Sample Library";
    if (!engine_.browser_root.empty() && folder.rfind(engine_.browser_root, 0) == 0
        && folder.size() > engine_.browser_root.size())
        shown = std::string("Sample Library/") + folder.substr(engine_.browser_root.size() + 1);

    g.setColour(juce::Colour(0xffe8eef8));
    g.setFont(14.0f);
    char title[96];
    std::snprintf(title, sizeof(title), "%s  ·  Pad %d",
                  shown.c_str(), engine_.focused.load() + 1);
    g.drawText(title, 8, 32, 304, 18, juce::Justification::centredLeft, false);

    // Wheel-click assign flash: sample name + "assign to pad N" (Ash).
    const int assign_pad = engine_.assign_banner_pad.load();
    bool show_assign = false;
    if (assign_pad > 0) {
        const uint64_t set_ns = engine_.assign_banner_ns.load();
        const auto now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        constexpr uint64_t k_flash_ns = 1600ull * 1000ull * 1000ull;
        if (now_ns >= set_ns && now_ns - set_ns <= k_flash_ns) show_assign = true;
        else engine_.assign_banner_pad.store(0);
    }
    if (show_assign) {
        g.setColour(juce::Colour(0xcc0a0e14));
        g.fillRoundedRectangle(16.f, 78.f, 288.f, 64.f, 5.f);
        g.setColour(juce::Colour(0xffff8c28));
        g.drawRoundedRectangle(16.f, 78.f, 288.f, 64.f, 5.f, 2.f);
        g.setColour(juce::Colour(0xffe8eef8));
        g.setFont(16.0f);
        g.drawText(engine_.assign_banner_name.data(), 24, 84, 272, 24,
                   juce::Justification::centred, false);
        g.setFont(14.0f);
        g.setColour(juce::Colour(0xffff8c28));
        char asg[40];
        std::snprintf(asg, sizeof(asg), "assign to pad %d", assign_pad);
        g.drawText(asg, 24, 112, 272, 22, juce::Justification::centred, false);
    } else {
        const int row_h = 20;
        const int top = 52;
        const int visible = 6;
        int start = std::max(0, cursor - visible / 2);
        if (start + visible > int(entries.size()))
            start = std::max(0, int(entries.size()) - visible);
        for (int row = 0; row < visible; ++row) {
            int idx = start + row;
            if (idx >= int(entries.size())) break;
            const auto& e = entries[size_t(idx)];
            const bool sel = idx == cursor;
            const int y = top + row * row_h;
            if (sel) {
                g.setColour(juce::Colour(0xffff8c28));
                g.fillRect(4, y, 312, row_h);
                g.setColour(juce::Colour(0xff0a0e14));
            } else {
                g.setColour(e.is_folder ? juce::Colour(0xff38bdf8) : juce::Colour(0xff8aa0b8));
            }
            g.setFont(sel ? 15.0f : 14.0f);
            juce::String label = (e.is_folder ? (e.name == ".." ? ".." : std::string("/ ") + e.name)
                                             : std::string("  ") + e.name);
            g.drawText(label, 10, y, 300, row_h, juce::Justification::centredLeft, false);
        }
        if (entries.empty()) {
            g.setColour(juce::Colour(0xff8aa0b8));
            g.setFont(14.0f);
            g.drawText("Empty — add WAV/AIFF under Sample Library/", 10, 100, 300, 40,
                       juce::Justification::centredLeft, true);
        }
    }

    char k3[40];
    std::snprintf(k3, sizeof(k3), "preview volume\n%d%%",
                  int(engine_.preview_volume.load() * 100.f));
    draw_knob_strip(g, "—", "—", k3);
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

void SampleGlitchApp::draw_pad_fx(juce::Graphics& g) {
    // FUI white-on-black (docs/ui-refs/) — SampQOL-style layout, refine later.
    g.fillAll(juce::Colours::black);
    const auto& pad = engine_.focus();
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto view = pad.fx_view;
    const int active = view == sg::PadFxView::Slots ? 0
        : view == sg::PadFxView::Params ? 1 : 2;

    draw_soft_labels(g,
                     active == 0 ? "SLOTS\n*.." : "SLOTS\n...",
                     active == 1 ? "PARAMS\n.*." : "PARAMS\n...",
                     active == 2 ? "MIX\n..*" : "MIX\n...",
                     active);

    g.setColour(juce::Colours::white);
    g.setFont(12.0f);
    char head[48];
    std::snprintf(head, sizeof(head), "PAD_FX // P%d // SLOT_%d",
                  focus + 1, int(pad.fx_slot) + 1);
    g.drawText(head, 8, 34, 304, 14, juce::Justification::centredLeft, false);
    g.drawRect(8, 50, 304, 1);

    if (view == sg::PadFxView::Slots) {
        // Slots page: no knob boxes — catalog runs to the bottom; slots spread (Ash).
        constexpr int area_top = 56;
        constexpr int area_bottom = screen_height - 4; // 236 on 320×240
        constexpr int area_h = area_bottom - area_top;
        constexpr int slot_box_h = 36;
        constexpr int n_slots = int(sg::k_insert_slots);
        // Even vertical gaps around the four slot rows.
        const int slot_gap = (area_h - n_slots * slot_box_h) / (n_slots + 1);
        for (unsigned i = 0; i < sg::k_insert_slots; ++i) {
            const bool sel = i == pad.fx_slot;
            const int y = area_top + slot_gap + int(i) * (slot_box_h + slot_gap);
            g.setColour(juce::Colours::white);
            if (sel) g.drawRect(8, y, 148, slot_box_h, 1);
            else {
                // Corner brackets
                g.drawLine(8, y, 16, y, 1.f);
                g.drawLine(8, y, 8, y + 6, 1.f);
                g.drawLine(155, y, 147, y, 1.f);
                g.drawLine(155, y + slot_box_h, 147, y + slot_box_h, 1.f);
                g.drawLine(8, y + slot_box_h, 8, y + slot_box_h - 6, 1.f);
                g.drawLine(155, y + slot_box_h, 155, y + slot_box_h - 6, 1.f);
            }
            char line[40];
            std::snprintf(line, sizeof(line), "%d // %s", int(i) + 1,
                          sg::insert_fx_chip(pad.inserts[i].type));
            g.setFont(sel ? 14.0f : 13.0f);
            g.drawText(line, 14, y + (slot_box_h - 16) / 2, 136, 16,
                       juce::Justification::centredLeft, false);
        }

        g.setColour(juce::Colours::white);
        g.drawRect(164, area_top, 148, area_h, 1);
        g.setFont(11.0f);
        g.drawText("CATALOG", 168, area_top + 2, 140, 12, juce::Justification::centredLeft, false);
        const int cat = sg::insert_fx_catalog_index(sg::insert_fx_from_raw(
            uint8_t(std::clamp(pad.fx_catalog, 0, 255))));
        const int cat_n = int(sg::k_insert_fx_catalog_count);
        const int list_top = area_top + 16;
        const int list_h = area_bottom - list_top - 2;
        const int row_h = std::max(12, list_h / cat_n);
        for (int i = 0; i < cat_n; ++i) {
            const int y = list_top + i * row_h;
            if (y + row_h > area_bottom) break;
            const auto fx = sg::insert_fx_catalog_at(unsigned(i));
            if (i == cat) {
                // FX highlight — orange-red on black (never black-on-black) (Ash).
                g.setColour(juce::Colour(0xffff4500));
                g.fillRect(168, y, 140, row_h);
                g.setColour(juce::Colours::black);
                g.setFont(12.0f);
                g.drawText(sg::insert_fx_name(fx), 170, y, 136, row_h,
                           juce::Justification::centredLeft, false);
            } else {
                g.setColour(juce::Colours::white);
                g.setFont(12.0f);
                g.drawText(sg::insert_fx_name(fx), 170, y, 136, row_h,
                           juce::Justification::centredLeft, false);
            }
        }
        // Hint sits under the soft header on the left margin of the catalog edge.
        g.setColour(juce::Colour(0xff8aa0b8));
        g.setFont(9.0f);
        g.drawText("wheel · click · B1 · +/−", 8, area_bottom - 10, 148, 10,
                   juce::Justification::centredLeft, false);
        return;
    }

    if (view == sg::PadFxView::Params) {
        const auto& slot = pad.inserts[pad.fx_slot % sg::k_insert_slots];
        g.setFont(18.0f);
        g.drawText(sg::insert_fx_name(slot.type), 8, 60, 304, 22,
                   juce::Justification::centred, false);
        g.setFont(11.0f);
        g.drawText("params automatable · RECORD while clip plays", 8, 88, 304, 12,
                   juce::Justification::centred, false);
        // Simple FUI bars for A/B/C
        auto bar = [&](int y, float v, const char* lab) {
            g.drawText(lab, 8, y, 40, 14, juce::Justification::centredLeft, false);
            g.drawRect(52, y + 2, 240, 10, 1);
            g.fillRect(52, y + 2, int(240.f * std::clamp(v, 0.f, 1.f)), 10);
        };
        const char *na, *nb, *nc;
        sg::insert_fx_knob_names(slot.type, na, nb, nc);
        bar(110, slot.a, na);
        bar(132, slot.b, nb);
        bar(154, slot.c, nc);
        char k1[32], k2[32], k3[32];
        std::snprintf(k1, sizeof(k1), "%s\n%.0f%%", na, double(slot.a * 100.f));
        std::snprintf(k2, sizeof(k2), "%s\n%.0f%%", nb, double(slot.b * 100.f));
        std::snprintf(k3, sizeof(k3), "%s\n%.0f%%", nc, double(slot.c * 100.f));
        draw_knob_strip(g, k1, k2, k3);
        return;
    }

    // Mixer view — wet per slot.
    g.setFont(14.0f);
    g.drawText("INSERT_MIX", 8, 58, 304, 16, juce::Justification::centredLeft, false);
    for (unsigned i = 0; i < sg::k_insert_slots; ++i) {
        const int y = 80 + int(i) * 22;
        char lab[24];
        std::snprintf(lab, sizeof(lab), "%d %s", int(i) + 1,
                      sg::insert_fx_chip(pad.inserts[i].type));
        g.setFont(11.0f);
        g.drawText(lab, 8, y, 70, 14, juce::Justification::centredLeft, false);
        g.drawRect(80, y + 2, 220, 10, 1);
        g.fillRect(80, y + 2, int(220.f * std::clamp(pad.inserts[i].a, 0.f, 1.f)), 10);
    }
    char k1[32], k2[32], k3[32];
    std::snprintf(k1, sizeof(k1), "S1\n%.0f%%", double(pad.inserts[0].a * 100.f));
    std::snprintf(k2, sizeof(k2), "S2\n%.0f%%", double(pad.inserts[1].a * 100.f));
    std::snprintf(k3, sizeof(k3), "S3\n%.0f%%", double(pad.inserts[2].a * 100.f));
    draw_knob_strip(g, k1, k2, k3);
}

void SampleGlitchApp::draw_tempo_overlay(juce::Graphics& g) {
    // Mid-screen latch — large BPM; wheel / Shift+wheel fine (Ash).
    if (!engine_.tempo_overlay.load()) return;
    g.setColour(juce::Colour(0xcc0a0e14));
    g.fillRoundedRectangle(24.f, 70.f, 272.f, 90.f, 6.f);
    g.setColour(juce::Colour(0xffff8c28));
    g.drawRoundedRectangle(24.f, 70.f, 272.f, 90.f, 6.f, 2.f);
    g.setColour(juce::Colour(0xffe8eef8));
    g.setFont(36.0f);
    char bpm[24];
    std::snprintf(bpm, sizeof(bpm), "%.1f", double(engine_.clock.tempo()));
    g.drawText(bpm, 24, 78, 272, 44, juce::Justification::centred, false);
    g.setFont(12.0f);
    g.setColour(juce::Colour(0xff8aa0b8));
    g.drawText("BPM  ·  wheel  ·  Shift+wheel fine  ·  Tap again = close",
               24, 128, 272, 20, juce::Justification::centred, false);
}

void SampleGlitchApp::draw_confirm_overlay(juce::Graphics& g) {
    // Mid-screen toast: Metro / Shift+pad / erase-auto / undo / redo (Ash).
    // Opaque fill so orange chop markers cannot bleed through the text.
    const uint64_t set_ns = engine_.confirm_ns.load();
    if (set_ns == 0) return;
    const auto now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    constexpr uint64_t k_flash_ns = 1500ull * 1000ull * 1000ull;
    if (now_ns < set_ns || now_ns - set_ns > k_flash_ns) {
        engine_.confirm_ns.store(0);
        return;
    }
    if (engine_.confirm_text[0] == '\0') return;
    // ~half of tempo overlay (272×90 → 200×48), no alert border.
    constexpr float w = 200.f, h = 48.f;
    const float x = (320.f - w) * 0.5f;
    const float y = 96.f;
    g.setColour(juce::Colour(0xf00a0e14)); // nearly opaque — chops must not obscure
    g.fillRoundedRectangle(x, y, w, h, 5.f);
    g.setColour(juce::Colours::white);
    g.setFont(16.0f);
    g.drawText(engine_.confirm_text.data(), int(x), int(y), int(w), int(h),
               juce::Justification::centred, false);
}

void SampleGlitchApp::draw_transport_bar(juce::Graphics& g) {
    // Master-clock orange bar at the top of every page (kept). SEQ also draws a
    // yellow vertical playhead over the note grid. Phase comes from the clock
    // inside the focused pad's loop brace — not from clip.playing, so edits,
    // stop, and retrigger cannot hide it. Fill grows across the region and wraps.
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& clip = engine_.pads[size_t(focus)].clip;
    const float frac = sg::brace_transport_fraction(
        engine_.clock.sample_pos(), engine_.clock.samples_per_beat(), clip.brace_length());
    int w = g.getClipBounds().getWidth();
    if (w <= 0) w = 320;
    // Solid orange track stays readable on black when the fill is empty (region start).
    // The brighter fill is the position inside the loop.
    g.setColour(juce::Colour(0xffc25012));
    g.fillRect(0, 0, w, k_transport_bar_h);
    int fill_w = int(std::lround(double(w) * double(std::clamp(frac, 0.f, 1.f))));
    if (fill_w < 0) fill_w = 0;
    if (fill_w > w) fill_w = w;
    if (fill_w > 0) {
        g.setColour(juce::Colour(0xffff8c28));
        g.fillRect(0, 0, fill_w, k_transport_bar_h);
    }
}

void SampleGlitchApp::draw(juce::Graphics& g) {
    try {
        if (!font_) font_ = load_typeface();
        auto page = sg::PadPage(engine_.page.load());
        // FUI: bright white on black across SAMPLE/SEQ/Pad FX (Ash ui-refs).
        g.fillAll(juce::Colours::black);
        if (page == sg::PadPage::PadFx) {
            draw_pad_fx(g);
        } else if (page == sg::PadPage::Browser) {
            draw_browser(g);
        } else if (page == sg::PadPage::Global) {
            draw_global(g);
        } else if (page == sg::PadPage::Project) {
            draw_project(g);
        } else if (engine_.in_seq_mode() || page == sg::PadPage::Sequencer) {
            draw_seq_mode(g);
        } else {
            draw_sample_mode(g);
        }
        draw_tempo_overlay(g); // any mode
        draw_confirm_overlay(g);
        draw_cleared_banner(g);
    } catch (const std::exception& e) {
        g.fillAll(juce::Colours::black);
        g.setColour(juce::Colour(0xffff4500));
        g.drawSingleLineText(juce::String("draw err: ") + e.what(), 8, 24);
    } catch (...) {
        g.fillAll(juce::Colours::black);
    }
    // After page paints (some call fillAll) so the bar stays on top of every page.
    draw_transport_bar(g);
}
