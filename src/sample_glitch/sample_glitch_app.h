// SPDX-License-Identifier: AGPL-3.0-only
// Sample Glitch — first App on sample-base (2-pad vertical slice scaffold).
// Chassis: keremimo/sample-base. Not pygame. Not EPICYCLE.
#pragma once
#include "runtime/app.h"
#include <array>
#include <atomic>

// Hardware-proof / scaffold app: Hello on the SAMPLE display; pads 1–2
// (and the rest) play short sine tones. Wheel push returns to stock
// (runtime default). Build against sample-base as a submodule — see
// docs/sample-autorun-path.md. Until that binary is built on a Mac with
// Docker, packaging/sd-root ships upstream sample-base --app starter.
class SampleGlitchApp : public App {
public:
    void render(const AudioBlock& input, AudioBlock& output) override;
    void surface(const SurfaceEvent& event) override;
    void lights(SurfaceLights& lights, Clock::time_point now) override;
    void draw(juce::Graphics& g) override;

private:
    std::array<std::atomic<float>, 16> loudness {};
    struct Voice { double phase = 0; float level = 0; };
    std::array<Voice, 16> voices {};
    juce::Typeface::Ptr font;
};
