// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_glitch_app.h"
#include "drivers/card_share.h"
#include "runtime/screen.h"
#include "surface/controls.h"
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
    session().push_exit.store(false);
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
    // Seq (and Perform-with-seq-intent after Shift): step cursor — never modulo-by-zero.
    if (page == sg::PadPage::Sequencer) {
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
    // Perform / Edit: pitch nudge on focused pad (safe empty sample).
    engine_.nudge_edit(2, float(delta));
}

void SampleGlitchApp::handle_wheel_press() {
    // TEMP: total no-op aside from a lock-free status toast.
    // sample-base exits to stock when push is unclaimed; our Seq toggle path
    // was also unsafe. Re-enable note-enter later once hardware is stable.
    engine_.set_status("wheel push disabled");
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
            // syncing is on SurfaceEvent (startup absolute CCs), not SurfaceInput.
            handle_control(SurfaceControl(event.input.index), event.input, event.syncing);
            return;
        }
        if (event.pad < 0) return;

        unsigned kind = event.midi.status & 0xf0;
        if (kind == 0x90 && event.midi.value) {
            if (engine_.shift.load() && event.pad >= 0 && event.pad < int(sg::k_num_pads)) {
                // Shift+pad: focus + cycle Perform → Seq → Edit. Never stops clips.
                engine_.focused.store(event.pad);
                auto page = sg::cycle_focus_page(sg::PadPage(engine_.page.load()));
                if (page == sg::PadPage::Sequencer) {
                    engine_.enter_sequencer_page();
                } else if (page == sg::PadPage::SampleEdit) {
                    engine_.enter_edit_page();
                } else {
                    engine_.page.store(uint8_t(page));
                    engine_.set_status(std::string(engine_.pad(event.pad).name) + " "
                        + sg::page_label(page));
                }
                return;
            }
            // Seq page: pad press = note entry (toggle step at cursor on that pad's lane).
            if (sg::PadPage(engine_.page.load()) == sg::PadPage::Sequencer
                && event.pad < int(sg::k_num_pads)) {
                engine_.seq_pad_note_entry(event.pad, event.midi.value / 127.0f);
                return;
            }
            engine_.pad_press(event.pad, event.midi.value / 127.0f);
        } else if (kind == 0x80 || kind == 0x90) {
            if (sg::PadPage(engine_.page.load()) != sg::PadPage::Sequencer)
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
    if (!pressed) return;

    using B = SurfaceButton;
    auto page = sg::PadPage(engine_.page.load());

    switch (button) {
    case B::SampleSelect:
        engine_.open_browser();
        break;
    case B::Sample:
        engine_.page.store(uint8_t(page == sg::PadPage::Global ? sg::PadPage::Perform : sg::PadPage::Global));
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
        engine_.clock.nudge_tempo(0); // keep; wheel while holding would be better — nudge via Plus
        engine_.set_status("BPM " + std::to_string(int(engine_.clock.tempo())));
        break;
    case B::Plus:
        if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(1.f);
        else if (page == sg::PadPage::Sequencer) {
            // Length edit moves to Shift+Plus later; Plus steps the cursor as a wheel backup.
            engine_.move_seq_cursor(1);
        } else if (page == sg::PadPage::Browser) engine_.browser_move(1);
        else engine_.clock.cycle_global_quant(1);
        break;
    case B::Minus:
        if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(-1.f);
        else if (page == sg::PadPage::Sequencer) {
            engine_.move_seq_cursor(-1);
        } else if (page == sg::PadPage::Browser) engine_.browser_move(-1);
        else engine_.clock.cycle_global_quant(-1);
        break;
    case B::Loop:
        // Edit (or Shift): sample loop mode. Else: pad launch mode.
        // Both are real / audible — shown on-screen with labels.
        if (page == sg::PadPage::SampleEdit || engine_.shift.load())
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
    case B::Erase:
        if (page == sg::PadPage::Sequencer) {
            auto& c = engine_.focus().clip;
            c.ensure_length(c.safe_length());
            for (unsigned i = 0; i < c.safe_length(); ++i) c.steps[i] = {};
            engine_.clamp_seq_cursor();
            engine_.set_status("lane cleared");
        }
        break;
    case B::TopLeft: // BACK
        if (page == sg::PadPage::Browser) engine_.browser_up();
        else engine_.page.store(uint8_t(sg::PadPage::Perform));
        break;
    case B::TopMiddle:
        if (page == sg::PadPage::Browser) engine_.browser_activate();
        else if (page == sg::PadPage::Sequencer) engine_.toggle_step_at_cursor();
        else engine_.focus().use_global_quant = !engine_.focus().use_global_quant;
        break;
    case B::TopRight:
        engine_.open_browser();
        break;
    case B::PadBank:
        engine_.focused.store((engine_.focused.load() + 1) % int(sg::k_num_pads));
        break;
    case B::Seq:
        engine_.enter_sequencer_page();
        break;
    case B::Chop:
        engine_.enter_edit_page();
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
    // Startup absolute CC replies are not user moves — apply volume only.
    if (syncing) {
        knobs_synced_ = true;
        return;
    }
    knobs_synced_ = true;
    if (control == SurfaceControl::Wheel) {
        handle_wheel_scroll(input.delta);
        return;
    }
    auto& voice = engine_.focus().voice;
    if (control == SurfaceControl::K1) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_tempo(40.f + t * 200.f);
        } else if (page == sg::PadPage::SampleEdit) {
            // Amp loop env: snappy (~5ms) → slow pump (~400ms). Audible on clip hits.
            voice.amp_mode = sg::AmpEnvMode::LoopAd;
            voice.amp_loop_ms = 5.f + t * 395.f;
            if (voice.filter_mode == sg::FilterEnvMode::Off)
                voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_loop_ms = voice.amp_loop_ms * 1.4f;
            engine_.focus().sync_edit_to_voice();
        } else {
            // Perform / Seq: micro start chop.
            voice.start = t;
            engine_.focus().sync_edit_to_voice();
        }
    } else if (control == SurfaceControl::K2) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_global_quant(sg::LaunchQuant(std::min(5, int(t * 6.f))));
        } else if (page == sg::PadPage::SampleEdit) {
            // Looping filter: cutoff + strong move (hear while clip plays).
            voice.filter_mode = sg::FilterEnvMode::LoopAd;
            voice.filter_base = t;
            voice.filter_amount = 0.55f + (1.f - std::fabs(t - 0.5f) * 2.f) * 0.4f;
            if (voice.filter_loop_ms < 5.f) voice.filter_loop_ms = 90.f;
            engine_.focus().sync_edit_to_voice();
        } else {
            // Perform / Seq: micro end chop.
            voice.end = t;
            engine_.focus().sync_edit_to_voice();
        }
    } else if (control == SurfaceControl::K3) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Sequencer) {
            const unsigned len = engine_.focus().clip.safe_length();
            engine_.set_seq_cursor(int(t * float(std::max(1u, len) - 1)));
        } else {
            // Perform + Edit: extreme pitch ±72 st (aliasing intentional).
            voice.transpose_semitones = (t - 0.5f) * 144.f;
            engine_.focus().sync_edit_to_voice();
        }
    } else if (control == SurfaceControl::Fader) {
        engine_.focus().level = input.value / 127.f;
        engine_.focus().sync_edit_to_voice();
    }
}

void SampleGlitchApp::lights(SurfaceLights& lights, Clock::time_point) {
    for (unsigned pad = 0; pad < 16; ++pad) {
        if (pad >= sg::k_num_pads) { lights.pad(pad, Rgb {}); continue; }
        const auto& p = engine_.pads[pad];
        Rgb c {};
        if (p.held) c = Rgb {0, 140, 110};
        else if (p.clip.playing) c = Rgb {180, 90, 20};
        else if (int(pad) == engine_.focused.load()) c = Rgb {40, 60, 90};
        else if (p.has_sample()) c = Rgb {20, 35, 40};
        lights.pad(pad, c);
    }
}

void SampleGlitchApp::service(Hardware&) {
    // Stay off the card while lent to a computer.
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
        + " page=" + std::to_string(int(engine_.page.load()));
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
        engine_.focused.store(std::clamp(n, 0, int(sg::k_num_pads) - 1));
        return "OK focus";
    }
    return {};
}

void SampleGlitchApp::draw_waveform(juce::Graphics& g, int x, int y, int w, int h) {
    g.setColour(juce::Colour(0xff15201c));
    g.fillRect(x, y, w, h);
    const auto& pad = engine_.focus();
    auto sample = pad.sample_ptr(); // atomic pin — no UAF if service swaps mid-draw
    if (!sample || sample->mono.empty() || w <= 2) return;
    const auto& data = sample->mono;
    const size_t n = data.size();
    const int mid = y + h / 2;
    g.setColour(juce::Colour(0xff3d8f7a));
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
    // Start / end braces
    int sx = x + int(pad.voice.start * (w - 1));
    int ex = x + int(pad.voice.end * (w - 1));
    g.setColour(juce::Colour(0xffe8c56a));
    g.drawVerticalLine(sx, float(y), float(y + h));
    g.drawVerticalLine(ex, float(y), float(y + h));
}

void SampleGlitchApp::draw_pad_page(juce::Graphics& g) {
    auto page = sg::PadPage(engine_.page.load());
    const int focus = std::clamp(engine_.focused.load(), 0, int(sg::k_num_pads) - 1);
    const auto& pad = engine_.pads[size_t(focus)];
    const auto& voice = pad.voice;
    const char* mode = sg::page_label(page);

    // Prefer float setFont on the Seq redraw path — avoid FontOptions churn while wheel-scrolling.
    g.setColour(juce::Colour(0xffe8f0ea));
    g.setFont(16.0f);
    g.drawText("Sample Glitch", 8, 4, 140, 18, juce::Justification::centredLeft, false);

    // Obvious mode badge (Ash: Shift+pad cycle was unreadable).
    const int badge_x = 150;
    g.setColour(page == sg::PadPage::Sequencer ? juce::Colour(0xff2f8f74)
                : page == sg::PadPage::SampleEdit ? juce::Colour(0xffc4a35a)
                : juce::Colour(0xff3a4a44));
    g.fillRoundedRectangle(float(badge_x), 3.f, 100.f, 20.f, 3.f);
    g.setColour(juce::Colour(0xffe8f0ea));
    g.setFont(14.0f);
    g.drawText(mode, badge_x, 3, 100, 20, juce::Justification::centred, false);

    g.setFont(11.0f);
    g.setColour(juce::Colour(0xff9bb0a4));
    char header[40];
    std::snprintf(header, sizeof(header), "P%d %dbpm", focus + 1, int(engine_.clock.tempo()));
    g.drawText(header, 252, 4, 60, 18, juce::Justification::centredRight, false);

    // Seq: skip heavy waveform; show live playhead hint. Edit/Perform: waveform + chop braces.
    if (page != sg::PadPage::Sequencer)
        draw_waveform(g, 8, 26, 304, 56);
    else {
        g.setColour(juce::Colour(0xff15201c));
        g.fillRect(8, 26, 304, 56);
        g.setFont(20.0f);
        g.setColour(juce::Colour(0xffe8f0ea));
        g.drawText("SEQ", 8, 30, 120, 24, juce::Justification::centredLeft, false);
        g.setFont(12.0f);
        g.setColour(juce::Colour(0xff8fa399));
        g.drawText(pad.clip.playing ? "clip PLAYING — notes live" : "stopped — pad launches clip",
                   100, 34, 210, 18, juce::Justification::centredLeft, false);
        g.setFont(11.0f);
        g.drawText("pad=note · wheel=step · orange=playhead", 8, 56, 304, 16,
                   juce::Justification::centredLeft, false);
    }

    // Discoverable chop / loop / launch row (Ash: empty screen had no affordances).
    g.setFont(11.0f);
    g.setColour(juce::Colour(0xffc8d8ce));
    auto sample = pad.sample_ptr();
    char meta[96];
    std::snprintf(meta, sizeof(meta), "%s  |  LAUNCH %s  |  LOOP %s",
                  sample ? sample->name.c_str() : "empty",
                  sg::launch_name(pad.launch_mode),
                  sg::loop_mode_name(voice.loop_mode));
    g.drawText(meta, 8, 86, 304, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xffc4a35a));
    if (page == sg::PadPage::SampleEdit) {
        g.drawText("CHOP page  ·  LOOP btn = sample loop  ·  Shift+LOOP also",
                   8, 100, 304, 14, juce::Justification::centredLeft, false);
    } else {
        g.drawText("CHOP→EDIT  ·  LOOP=launch  ·  Shift+LOOP=sample loop",
                   8, 100, 304, 14, juce::Justification::centredLeft, false);
    }

    // Snapshot lane state to locals — no live concurrent mutation during fill.
    const unsigned raw_len = pad.clip.length;
    const unsigned len = (raw_len == 0 || raw_len > sg::k_max_steps) ? 16u : raw_len;
    const unsigned show = std::min(len, 16u); // fewer rects = less JUCE work on wheel redraw
    const int cursor = engine_.seq_cursor_clamped();
    const unsigned play_step = pad.clip.step_index;
    bool step_on[16] {};
    for (unsigned i = 0; i < show; ++i) step_on[i] = pad.clip.steps[i].on;

    const int lane_y = 118;
    const int lane_h = 34;
    g.setColour(juce::Colour(0xff101816));
    g.fillRect(8, lane_y, 304, lane_h);
    const float step_w = 304.f / float(show);
    for (unsigned i = 0; i < show; ++i) {
        const bool cur = int(i) == cursor;
        const bool play = pad.clip.playing && play_step == i;
        // Live playhead (orange) flashes as the clip advances — not a static grid.
        g.setColour(play ? juce::Colour(0xffffb040)
                         : step_on[i] ? juce::Colour(0xff2f8f74)
                                      : juce::Colour(0xff1a2a24));
        g.fillRect(8 + int(i * step_w) + 1, lane_y + 4, std::max(2, int(step_w) - 2), lane_h - 8);
        if (play) {
            g.setColour(juce::Colour(0xffffe0a0));
            g.drawRect(8 + int(i * step_w), lane_y + 1, std::max(3, int(step_w)), lane_h - 2, 2);
        } else if (cur) {
            g.setColour(juce::Colour(0xffe8f0ea));
            g.drawRect(8 + int(i * step_w), lane_y + 2, std::max(3, int(step_w)), lane_h - 4, 1);
        }
    }

    g.setColour(juce::Colour(0xff8fa399));
    char lane[80];
    if (pad.clip.playing)
        std::snprintf(lane, sizeof(lane), "playhead %u/%u  edit@%d  wheel/-/+",
                      (play_step % len) + 1, len, cursor + 1);
    else
        std::snprintf(lane, sizeof(lane), "lane %u  cursor %d/%u  wheel/-/+",
                      len, cursor + 1, len);
    g.drawText(lane, 8, 154, 304, 12, juce::Justification::centredLeft, false);

    // Labeled knobs + current values — never unlabeled (Ash). Pitch shows ±72 range.
    char k1[44], k2[44], k3[44];
    if (page == sg::PadPage::SampleEdit) {
        std::snprintf(k1, sizeof(k1), "K1 AmpEnv %dms", int(voice.amp_loop_ms));
        std::snprintf(k2, sizeof(k2), "K2 Filt %.2f", double(voice.filter_base));
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.0fst", double(voice.transpose_semitones));
    } else if (page == sg::PadPage::Sequencer) {
        std::snprintf(k1, sizeof(k1), "K1 Start %.2f", double(voice.start));
        std::snprintf(k2, sizeof(k2), "K2 End %.2f", double(voice.end));
        std::snprintf(k3, sizeof(k3), "K3 Step %d", cursor + 1);
    } else {
        std::snprintf(k1, sizeof(k1), "K1 Start %.2f", double(voice.start));
        std::snprintf(k2, sizeof(k2), "K2 End %.2f", double(voice.end));
        std::snprintf(k3, sizeof(k3), "K3 Pitch %+.0fst", double(voice.transpose_semitones));
    }
    g.setColour(juce::Colour(0xff1a2822));
    g.fillRect(8, 168, 304, 28);
    g.setFont(10.0f);
    g.setColour(juce::Colour(0xffe8f0ea));
    g.drawText(k1, 10, 170, 100, 12, juce::Justification::centredLeft, false);
    g.drawText(k2, 112, 170, 100, 12, juce::Justification::centredLeft, false);
    g.drawText(k3, 214, 170, 96, 12, juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xff8fa399));
    if (page == sg::PadPage::SampleEdit) {
        char sub[96];
        std::snprintf(sub, sizeof(sub), "env %s  filt %s/%dms  pitch±72  wheel±1st",
                      sg::amp_mode_name(voice.amp_mode),
                      sg::filter_mode_name(voice.filter_mode),
                      int(voice.filter_loop_ms));
        g.drawText(sub, 10, 182, 300, 12, juce::Justification::centredLeft, false);
    } else {
        g.drawText("Fader=level  ·  K3 pitch ±72st  ·  Shift+pad keeps playing",
                   10, 182, 300, 12, juce::Justification::centredLeft, false);
    }

    g.setColour(juce::Colour(0xff6f857c));
    g.setFont(10.0f);
    g.drawText(engine_.status_text(), 8, 200, 304, 12, juce::Justification::centredLeft, false);
    g.drawText("delay/reverb params are stubs · amp/filter/loop are real", 8, 214, 304, 12,
               juce::Justification::centredLeft, false);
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
    // Show path relative to card when possible.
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
    g.drawText("−/+ tempo/quant · PLAY/STOP · SAMPLE back · pads keep lanes", 8, 184, 304, 30,
               juce::Justification::centredLeft, true);
}

void SampleGlitchApp::draw(juce::Graphics& g) {
    // Never let a draw fault kill the process (SAMPLE reboot). Prefer a blank frame.
    try {
        if (!font_) font_ = load_typeface();
        g.fillAll(juce::Colour(0xff0c1210));
        auto page = sg::PadPage(engine_.page.load());
        if (page == sg::PadPage::Browser) draw_browser(g);
        else if (page == sg::PadPage::Global) draw_global(g);
        else draw_pad_page(g);
    } catch (const std::exception& e) {
        g.fillAll(juce::Colour(0xff0c1210));
        g.setColour(juce::Colour(0xffff6666));
        g.drawSingleLineText(juce::String("draw err: ") + e.what(), 8, 24);
    } catch (...) {
        g.fillAll(juce::Colour(0xff0c1210));
    }
}
