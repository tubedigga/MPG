// SPDX-License-Identifier: AGPL-3.0-only
// Sample Glitch — 16-pad Bank A clip cell app on sample-base.
#pragma once
#include "runtime/app.h"
#include "sample_glitch/engine.h"
#include <atomic>

class SampleGlitchApp : public App {
public:
    SampleGlitchApp();

    void render(const AudioBlock& input, AudioBlock& output) override;
    void audio_opened(const AudioFormat& format) override;
    void surface(const SurfaceEvent& event) override;
    void lights(SurfaceLights& lights, Clock::time_point now) override;
    void draw(juce::Graphics& g) override;
    void service(Hardware& hardware) override;
    std::string status() const override;
    std::string command_names() const override;
    std::string command(const std::string& action, const std::string& argument, Hardware&) override;
    // Always claim wheel push — sample-base otherwise exits to stock on press
    // (Ash: boot + wheel press looked like a SAMPLE reboot).
    bool claims_wheel_push() const override { return true; }

private:
    void handle_button(SurfaceButton button, bool pressed);
    void handle_control(SurfaceControl control, const SurfaceInput& input, bool syncing);
    void handle_wheel_scroll(int delta);
    void handle_wheel_press();
    void draw_sample_mode(juce::Graphics& g);
    void draw_seq_mode(juce::Graphics& g);
    // One solid orange transport bar at the top of every page.
    void draw_transport_bar(juce::Graphics& g);
    // Soft page labels sit under physical B1/B2/B3 at the TOP of the screen.
    void draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3);
    void draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3,
                          int active_col, float font_pt = 0.f);
    void draw_sample_column_chips(juce::Graphics& g); // labeled columns + three-dot cues
    // Knob strip = three live value columns above the physical knobs (bottom).
    void draw_knob_strip(juce::Graphics& g, const char* k1, const char* k2, const char* k3);
    void draw_mid_status(juce::Graphics& g, const sg::PadCell& pad, sg::PadPage page);
    void draw_adsr_graph(juce::Graphics& g, int x, int y, int w, int h,
                         float a_ms, float d_ms, float sustain, float r_ms);
    // Pitch env mid viz: A/D/S only (no R). Optional loop marker in caption.
    void draw_pitch_env_graph(juce::Graphics& g, int x, int y, int w, int h,
                              float a_ms, float d_ms, float sustain, float amount,
                              bool looping);
    // Filter page 1 mid: frequency-response style curve for type/cut/reso.
    void draw_filter_curve(juce::Graphics& g, int x, int y, int w, int h,
                           sg::FilterType type, float cutoff01, float reso);
    void draw_mixer_vu(juce::Graphics& g, int x, int y, int w, int h);
    void draw_cleared_banner(juce::Graphics& g);
    void draw_browser(juce::Graphics& g);
    void draw_global(juce::Graphics& g);
    void draw_project(juce::Graphics& g);
    void draw_pad_fx(juce::Graphics& g); // Pad FX insert editor (FUI white-on-black)
    void draw_tempo_overlay(juce::Graphics& g); // Tap Tempo mid latch (any mode)
    void draw_confirm_overlay(juce::Graphics& g); // Shift+pad commit toast (~1.5s)
    void draw_waveform(juce::Graphics& g, int x, int y, int w, int h);

    sg::Engine engine_;
    juce::Typeface::Ptr font_;
    std::atomic<uint64_t> last_card_returns_ {0};
    bool knobs_synced_ = false;
    // Stock SAMPLE: hold 16 LEVELS + encoder selects a scale — we use hold + wheel = Seq zoom.
    bool sixteen_levels_held_ = false;
    // Chord: Erase+Seq / Erase+pad — SEQ clears notes; SAMPLE clears sample (Ash).
    bool erase_held_ = false;
    // Hold SEQ + pad = select sequence without launch/stop (Ash; mirrors SAMPLE).
    bool seq_held_ = false;
    // Hold SAMPLE + pad = select without triggering (stock).
    bool sample_held_ = false;
    // Hold Pad FX + pad = select that pad's FX (no launch/stop). Short press toggles
    // the editor; bare pad on Pad FX = sample one-shot (never clip launch).
    sg::PadFxHoldGesture pad_fx_hold_ {};
    // Hold Mute + pad = audio mute/unmute (sequence keeps running).
    bool mute_held_ = false;
    // SEQ Shift lock session: block accidental Sample Select → browser.
    bool seq_shift_locks_ = false;
    int seq_shift_k3_last_ = -1; // Shift+K3 rotate: last MIDI for detent steps
    // Pad note-on debounce — hardware sometimes double-fires a single hit.
    int last_pad_note_ = -1;
    uint64_t last_pad_note_ns_ = 0;
};
