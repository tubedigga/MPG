// SPDX-License-Identifier: AGPL-3.0-only
// Sample Glitch — 2-pad clip cell app on sample-base.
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
    void draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3);
    void draw_soft_labels(juce::Graphics& g, const char* b1, const char* b2, const char* b3,
                          int active_col);
    void draw_browser(juce::Graphics& g);
    void draw_global(juce::Graphics& g);
    void draw_project(juce::Graphics& g);
    void draw_waveform(juce::Graphics& g, int x, int y, int w, int h);

    sg::Engine engine_;
    juce::Typeface::Ptr font_;
    std::atomic<uint64_t> last_card_returns_ {0};
    bool knobs_synced_ = false;
    // Stock SAMPLE: hold 16 LEVELS + encoder selects a scale — we use hold + wheel = Seq zoom.
    bool sixteen_levels_held_ = false;
    // Chord: Erase+Seq clears focused lane (Ash).
    bool erase_held_ = false;
    bool seq_held_ = false;
    // Hold SAMPLE + pad = select without triggering (stock).
    bool sample_held_ = false;
    // Pad note-on debounce — hardware sometimes double-fires a single hit.
    int last_pad_note_ = -1;
    uint64_t last_pad_note_ns_ = 0;
};
