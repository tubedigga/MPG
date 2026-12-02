// SPDX-License-Identifier: AGPL-3.0-only
// Offline tools the SD boot and device.py require before stopping stock.
#include "sample_glitch/tools.h"
#include "sample_glitch/engine.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <optional>
#include <vector>

namespace {

void little(std::ostream& out, unsigned value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.put(char((value >> (8 * i)) & 0xff));
}

int self_test(const std::string& wav_path) {
    constexpr unsigned rate = 44100;
    constexpr unsigned frames = rate; // 1 s
    sg::Engine engine;
    engine.audio_opened(rate);
    // Boot is blank — load demos explicitly, then SAMPLE-audition them.
    // pad_press is SEQ clip launch only; empty clips stay silent after PR #22.
    engine.queue_demo_if_empty();
    engine.service_loads();
    engine.pad_press_sample(0, 1.f);
    engine.pad_press_sample(1, 0.9f);

    std::ofstream file(wav_path, std::ios::binary);
    if (!file) {
        std::cerr << "sample-glitch: cannot create " << wav_path << '\n';
        return 1;
    }
    file.write("RIFF", 4);
    little(file, 36 + frames * 4, 4);
    file.write("WAVEfmt ", 8);
    little(file, 16, 4);
    little(file, 1, 2);
    little(file, 2, 2);
    little(file, rate, 4);
    little(file, rate * 4, 4);
    little(file, 4, 2);
    little(file, 16, 2);
    file.write("data", 4);
    little(file, frames * 4, 4);

    float peak = 0;
    std::vector<float> block(256);
    unsigned written = 0;
    while (written < frames) {
        const unsigned n = std::min(128u, frames - written);
        engine.render(block.data(), n);
        for (unsigned i = 0; i < n; ++i) {
            float s = block[2 * i];
            peak = std::max(peak, std::abs(s));
            const int16_t pcm = int16_t(std::clamp(s, -1.f, 1.f) * 32767.0f);
            little(file, uint16_t(pcm), 2);
            little(file, uint16_t(pcm), 2);
        }
        written += n;
    }
    std::cout << "SELF_TEST peak=" << peak << " app=sample_glitch\n";
    if (!file.good() || peak < 0.01f) {
        std::cerr << "sample-glitch: self-test failed\n";
        return 1;
    }
    return 0;
}

} // namespace

std::optional<int> run_sample_glitch_tool(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--self-test") == 0) return self_test(argv[2]);
    return std::nullopt;
}
