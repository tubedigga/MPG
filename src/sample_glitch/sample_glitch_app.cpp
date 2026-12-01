// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_glitch_app.h"
#include "drivers/card_share.h"
#include "runtime/screen.h"
#include "surface/controls.h"
#include <algorithm>
#include <cmath>
#include <exception>
#include <string>

SampleGlitchApp::SampleGlitchApp() = default;

void SampleGlitchApp::audio_opened(const AudioFormat& format) {
    engine_.audio_opened(format.rate ? format.rate : audio_rate);
}

void SampleGlitchApp::render(const AudioBlock&, AudioBlock& output) {
    float mix[audio_frames * 2];
    engine_.render(mix, audio_frames);
    for (unsigned i = 0; i < audio_frames * 2; ++i)
        output[i] = int32_t(std::clamp(mix[i], -0.95f, 0.95f) * 2147483647.0f);
}

bool SampleGlitchApp::claims_wheel_push() const {
    auto page = sg::PadPage(engine_.page.load());
    return page == sg::PadPage::Sequencer || page == sg::PadPage::SampleEdit;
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
    auto page = sg::PadPage(engine_.page.load());
    if (page == sg::PadPage::Sequencer || page == sg::PadPage::SampleEdit) {
        // Ash: scroll to step, press wheel to enter/toggle note.
        engine_.page.store(uint8_t(sg::PadPage::Sequencer));
        engine_.toggle_step_at_cursor();
        const int step = engine_.seq_cursor_clamped();
        const bool on = engine_.focus().clip.step_at(unsigned(step)).on;
        engine_.set_status(std::string(on ? "step on " : "step off ") + std::to_string(step + 1));
    }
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
                // Shift+pad: focus + cycle Perform → Seq → Edit (Seq first for note entry).
                engine_.focused.store(event.pad);
                auto page = sg::cycle_focus_page(sg::PadPage(engine_.page.load()));
                engine_.page.store(uint8_t(page));
                engine_.clamp_seq_cursor();
                const char* label = page == sg::PadPage::SampleEdit ? "edit"
                    : page == sg::PadPage::Sequencer ? "seq"
                    : "perform";
                engine_.set_status(engine_.pad(event.pad).name + " " + label);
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
        else if (page == sg::PadPage::Sequencer) engine_.double_length();
        else if (page == sg::PadPage::Browser) engine_.browser_move(1);
        else engine_.clock.cycle_global_quant(1);
        break;
    case B::Minus:
        if (page == sg::PadPage::Global) engine_.clock.nudge_tempo(-1.f);
        else if (page == sg::PadPage::Sequencer) engine_.half_length();
        else if (page == sg::PadPage::Browser) engine_.browser_move(-1);
        else engine_.clock.cycle_global_quant(-1);
        break;
    case B::Loop:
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
        engine_.page.store(uint8_t(sg::PadPage::Sequencer));
        engine_.clamp_seq_cursor();
        engine_.set_status("seq note entry");
        break;
    case B::Chop:
        engine_.page.store(uint8_t(sg::PadPage::SampleEdit));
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
    if (control == SurfaceControl::K1) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) engine_.clock.set_tempo(40.f + t * 200.f);
        else engine_.focus().voice.start = t;
    } else if (control == SurfaceControl::K2) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::Global) {
            engine_.clock.set_global_quant(sg::LaunchQuant(std::min(5, int(t * 6.f))));
        } else engine_.focus().voice.end = t;
    } else if (control == SurfaceControl::K3) {
        float t = input.value / 127.f;
        if (page == sg::PadPage::SampleEdit)
            engine_.focus().voice.transpose_semitones = (t - 0.5f) * 48.f; // ±24 mild default range; wheel for more
        else if (page == sg::PadPage::Sequencer) {
            const unsigned len = engine_.focus().clip.safe_length();
            engine_.set_seq_cursor(int(t * float(std::max(1u, len) - 1)));
        } else
            engine_.focus().voice.amp_loop_ms = 10.f + t * 390.f;
        engine_.focus().sync_edit_to_voice();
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
    auto& pad = engine_.focus();
    const int focus = engine_.focused.load();

    g.setColour(juce::Colour(0xffe8f0ea));
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(18)));
    g.drawText("Sample Glitch", 8, 4, 180, 18, juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(12)));
    g.setColour(juce::Colour(0xff9bb0a4));
    juce::String header = "P" + juce::String(focus + 1) + "  "
        + juce::String(int(engine_.clock.tempo())) + "bpm  q:"
        + sg::quant_name(engine_.clock.global_quant()) + (pad.use_global_quant ? "G" : "P");
    g.drawText(header, 160, 4, 152, 18, juce::Justification::centredRight, false);

    draw_waveform(g, 8, 26, 304, 70);

    g.setColour(juce::Colour(0xffc8d8ce));
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(11)));
    auto sample = pad.sample_ptr();
    juce::String edit = (sample ? juce::String(sample->name) : "empty")
        + "  st " + juce::String(pad.voice.start, 2)
        + " en " + juce::String(pad.voice.end, 2)
        + "  " + juce::String(pad.voice.transpose_semitones, 1) + "st";
    g.drawText(edit, 8, 98, 304, 14, juce::Justification::centredLeft, false);

    juce::String mode = juce::String(sg::launch_name(pad.launch_mode))
        + "  loop " + juce::String(int(pad.voice.loop_mode))
        + "  envL " + juce::String(int(pad.voice.amp_loop_ms)) + "ms";
    g.drawText(mode, 8, 112, 304, 14, juce::Justification::centredLeft, false);

    // One-lane clip sequencer
    const int lane_y = 132;
    const int lane_h = 36;
    g.setColour(juce::Colour(0xff101816));
    g.fillRect(8, lane_y, 304, lane_h);
    const unsigned len = std::max(1u, pad.clip.length);
    const unsigned show = std::min(len, 32u);
    const float step_w = 304.f / float(show);
    for (unsigned i = 0; i < show; ++i) {
        const bool on = pad.clip.steps[i].on;
        const bool cur = int(i) == engine_.seq_cursor_clamped();
        const bool play = pad.clip.playing && pad.clip.step_index == i;
        g.setColour(play ? juce::Colour(0xffd4893a)
                         : on ? juce::Colour(0xff2f8f74)
                              : juce::Colour(0xff1a2a24));
        g.fillRect(8 + int(i * step_w) + 1, lane_y + 4, std::max(2, int(step_w) - 2), lane_h - 8);
        if (cur) {
            g.setColour(juce::Colour(0xffe8f0ea));
            g.drawRect(8 + int(i * step_w), lane_y + 2, std::max(3, int(step_w)), lane_h - 4, 1);
        }
    }

    g.setColour(juce::Colour(0xff8fa399));
    g.setFont(juce::Font(juce::FontOptions(font_).withHeight(11)));
    juce::String lane = "lane " + juce::String(int(len))
        + (page == sg::PadPage::Sequencer
               ? "  wheel=step  press=enter  pad=note  (−/+) len"
               : "  Shift+pad → seq note entry");
    if (pad.clip.playing) lane += "  PLAYING";
    if (pad.clip.muted) lane += "  MUTE";
    g.drawText(lane, 8, 172, 304, 14, juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xff6f857c));
    g.drawText(engine_.status_text(), 8, 190, 304, 14, juce::Justification::centredLeft, false);
    g.drawText("Shift+pad seq · wheel step/press enter · LOOP mode · Perform: wheel push stock",
               8, 210, 304, 20, juce::Justification::centredLeft, false);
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
    g.drawText("K1 tempo · K2 quant · −/+ · PLAY/STOP · SAMPLE back", 8, 140, 304, 40,
               juce::Justification::centredLeft, true);
    g.drawText("Pads latch to master clock; lane lengths wrap independently.", 8, 180, 304, 30,
               juce::Justification::centredLeft, true);
}

void SampleGlitchApp::draw(juce::Graphics& g) {
    if (!font_) font_ = load_typeface();
    g.fillAll(juce::Colour(0xff0c1210));
    auto page = sg::PadPage(engine_.page.load());
    if (page == sg::PadPage::Browser) draw_browser(g);
    else if (page == sg::PadPage::Global) draw_global(g);
    else draw_pad_page(g);
}
