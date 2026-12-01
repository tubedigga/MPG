// SPDX-License-Identifier: AGPL-3.0-only
// Offline tools the SD boot and device.py require before stopping stock.
#include "sample_glitch/tools.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <optional>

namespace {

void little(std::ostream& out, unsigned value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.put(char((value >> (8 * i)) & 0xff));
}

int self_test(const std::string& wav_path) {
    constexpr unsigned rate = 44100;
    constexpr unsigned frames = rate; // 1 s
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

    double phase = 0;
    float peak = 0;
    for (unsigned i = 0; i < frames; ++i) {
        const float env = (i < 2000) ? i / 2000.0f : (i > frames - 4000) ? (frames - i) / 4000.0f : 1.0f;
        const float s = float(std::sin(phase)) * 0.2f * env;
        peak = std::max(peak, std::abs(s));
        phase += 2.0 * 3.141592653589793 * 220.0 / rate;
        if (phase > 2.0 * 3.141592653589793) phase -= 2.0 * 3.141592653589793;
        const int16_t pcm = int16_t(s * 32767.0f);
        little(file, uint16_t(pcm), 2);
        little(file, uint16_t(pcm), 2);
    }
    std::cout << "SELF_TEST peak=" << peak << '\n';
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
