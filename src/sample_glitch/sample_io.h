// SPDX-License-Identifier: AGPL-3.0-only
// WAV + AIFF (PCM) loaders for Sample Glitch. Service / offline thread only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sg {

struct LoadedSample {
    std::string path;
    std::string name;
    unsigned sample_rate = 44100;
    std::vector<float> mono; // interleaved stereo collapsed to mono
    std::string error;
    bool ok() const { return error.empty() && !mono.empty(); }
};

LoadedSample load_audio_file(const std::string& path);
LoadedSample synth_demo(const std::string& kind, unsigned sample_rate = 44100);

// Write mono float PCM as 16-bit WAV (service / offline thread only).
bool write_wav_mono(const std::string& path, const std::vector<float>& mono, unsigned sample_rate,
                    std::string& error);

} // namespace sg
