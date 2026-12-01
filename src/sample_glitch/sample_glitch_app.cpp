// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_glitch_app.h"
#include "runtime/screen.h"
#include <algorithm>
#include <cmath>

void SampleGlitchApp::render(const AudioBlock&, AudioBlock& output) {
    std::array<float, 16> target;
    for (unsigned pad = 0; pad < 16; ++pad)
        target[pad] = loudness[pad].load(std::memory_order_relaxed);
    for (unsigned frame = 0; frame < audio_frames; ++frame) {
        float sample = 0;
        for (unsigned pad = 0; pad < 16; ++pad) {
            auto& voice = voices[pad];
            voice.level += (target[pad] - voice.level) * 0.002f;
            if (voice.level < 1e-5f) continue;
            // Pad 1 ≈ A3; pad 2 a fifth up for the 2-pad slice feel.
            const double hz = (pad == 0) ? 220.0 : (pad == 1) ? 330.0
                : 220.0 * std::exp2(pad / 12.0);
            sample += float(std::sin(6.283185307179586 * voice.phase)) * voice.level * 0.12f;
            voice.phase += hz / audio_rate;
            voice.phase -= std::floor(voice.phase);
        }
        output[2 * frame] = output[2 * frame + 1] =
            int32_t(std::clamp(sample, -0.9f, 0.9f) * 2147483647.0f);
    }
}

void SampleGlitchApp::surface(const SurfaceEvent& event) {
    if (event.pad < 0) return;
    unsigned kind = event.midi.status & 0xf0;
    if (kind == 0x90 && event.midi.value)
        loudness[size_t(event.pad)].store(event.midi.value / 127.0f);
    else if (kind == 0x80 || kind == 0x90)
        loudness[size_t(event.pad)].store(0);
}

void SampleGlitchApp::lights(SurfaceLights& lights, Clock::time_point) {
    uint32_t held = session().held.load();
    for (unsigned pad = 0; pad < 16; ++pad) {
        // Highlight the two-pad vertical slice (pads 1–2) in a cooler teal.
        const bool on = held & (1u << pad);
        if (!on) { lights.pad(pad, Rgb {}); continue; }
        lights.pad(pad, (pad < 2) ? Rgb {0, 110, 90} : Rgb {40, 40, 70});
    }
}

void SampleGlitchApp::draw(juce::Graphics& g) {
    if (!font) font = load_typeface();
    const int pad = session().last_pad.load();
    g.fillAll(juce::Colour(0xff0c1210));
    g.setColour(juce::Colour(0xffe8f0ea));
    g.setFont(juce::Font(juce::FontOptions(font).withHeight(28)));
    g.drawText("Sample Glitch", 12, 36, 296, 36, juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions(font).withHeight(16)));
    g.drawText("2-pad clip architecture — hardware proof", 12, 76, 296, 22,
               juce::Justification::centredLeft, false);
    g.drawText(pad >= 0
                   ? ("Pad " + juce::String(pad + 1) + "  vel " + juce::String(session().velocity.load()))
                   : "Hit pad 1 or 2",
               12, 112, 296, 22, juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(0xff7a9088));
    g.drawText("Wheel push → stock", 12, 205, 296, 22, juce::Justification::centredLeft, false);
}
