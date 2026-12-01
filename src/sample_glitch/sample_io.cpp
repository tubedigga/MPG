// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_io.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <filesystem>

namespace sg {
namespace {

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) { return uint32_t(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24)); }
uint16_t rd16be(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
uint32_t rd32be(const uint8_t* p) { return uint32_t((p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]); }

std::vector<uint8_t> read_all(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open"; return {}; }
    in.seekg(0, std::ios::end);
    auto n = in.tellg();
    if (n <= 0 || n > 80 * 1024 * 1024) { error = "bad size"; return {}; }
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> data(static_cast<size_t>(n), uint8_t{0});
    in.read(reinterpret_cast<char*>(data.data()), n);
    if (!in) { error = "read failed"; return {}; }
    return data;
}

void pcm_to_mono(const uint8_t* raw, size_t bytes, unsigned channels, unsigned width,
                 bool big_endian, bool is_float, std::vector<float>& mono, std::string& error) {
    if (!channels || !width || bytes < width * channels) { error = "empty pcm"; return; }
    const size_t frame_bytes = size_t(width) * channels;
    const size_t frames = bytes / frame_bytes;
    mono.resize(frames);
    for (size_t i = 0; i < frames; ++i) {
        float sum = 0;
        for (unsigned c = 0; c < channels; ++c) {
            const uint8_t* s = raw + i * frame_bytes + c * width;
            float v = 0;
            if (is_float && width == 4) {
                uint32_t bits = big_endian ? rd32be(s) : rd32(s);
                std::memcpy(&v, &bits, 4);
            } else if (width == 1) {
                v = (int(s[0]) - 128) / 128.0f;
            } else if (width == 2) {
                int16_t n = big_endian ? int16_t(rd16be(s)) : int16_t(rd16(s));
                v = n / 32768.0f;
            } else if (width == 3) {
                int32_t n;
                if (big_endian) n = int32_t((s[0] << 24) | (s[1] << 16) | (s[2] << 8)) >> 8;
                else n = int32_t((s[2] << 24) | (s[1] << 16) | (s[0] << 8)) >> 8;
                v = n / 8388608.0f;
            } else if (width == 4) {
                int32_t n = big_endian ? int32_t(rd32be(s)) : int32_t(rd32(s));
                v = float(double(n) / 2147483648.0);
            }
            sum += v;
        }
        mono[i] = sum / float(channels);
    }
}

LoadedSample load_wav(const std::vector<uint8_t>& data, const std::string& path) {
    LoadedSample out;
    out.path = path;
    out.name = std::filesystem::path(path).filename().string();
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) || std::memcmp(data.data() + 8, "WAVE", 4)) {
        out.error = "not wav";
        return out;
    }
    size_t i = 12;
    unsigned channels = 0, rate = 0, bits = 0, format = 0;
    const uint8_t* pcm = nullptr;
    size_t pcm_bytes = 0;
    while (i + 8 <= data.size()) {
        const char* id = reinterpret_cast<const char*>(data.data() + i);
        uint32_t size = rd32(data.data() + i + 4);
        size_t payload = i + 8;
        if (payload + size > data.size()) break;
        if (!std::memcmp(id, "fmt ", 4) && size >= 16) {
            format = rd16(data.data() + payload);
            channels = rd16(data.data() + payload + 2);
            rate = rd32(data.data() + payload + 4);
            bits = rd16(data.data() + payload + 14);
        } else if (!std::memcmp(id, "data", 4)) {
            pcm = data.data() + payload;
            pcm_bytes = size;
        }
        i = payload + size + (size & 1);
    }
    if (!pcm || !channels || !rate || !bits) { out.error = "wav missing chunks"; return out; }
    if (format != 1 && format != 3) { out.error = "wav format unsupported"; return out; }
    out.sample_rate = rate;
    pcm_to_mono(pcm, pcm_bytes, channels, bits / 8, false, format == 3, out.mono, out.error);
    return out;
}

LoadedSample load_aiff(const std::vector<uint8_t>& data, const std::string& path) {
    LoadedSample out;
    out.path = path;
    out.name = std::filesystem::path(path).filename().string();
    if (data.size() < 12 || std::memcmp(data.data(), "FORM", 4)) { out.error = "not aiff"; return out; }
    const bool aifc = !std::memcmp(data.data() + 8, "AIFC", 4);
    const bool aiff = !std::memcmp(data.data() + 8, "AIFF", 4);
    if (!aiff && !aifc) { out.error = "not aiff"; return out; }

    size_t i = 12;
    unsigned channels = 0, frames = 0, bits = 0, rate = 0;
    bool is_float = false;
    const uint8_t* pcm = nullptr;
    size_t pcm_bytes = 0;
    while (i + 8 <= data.size()) {
        const char* id = reinterpret_cast<const char*>(data.data() + i);
        uint32_t size = rd32be(data.data() + i + 4);
        size_t payload = i + 8;
        if (payload + size > data.size()) break;
        if (!std::memcmp(id, "COMM", 4) && size >= 18) {
            channels = rd16be(data.data() + payload);
            frames = rd32be(data.data() + payload + 2);
            bits = rd16be(data.data() + payload + 6);
            // 80-bit SANE float rate at +8
            const uint8_t* e = data.data() + payload + 8;
            int exp = (int(e[0] & 0x7f) << 8) | e[1];
            uint64_t mant = 0;
            for (int k = 0; k < 8; ++k) mant = (mant << 8) | e[2 + k];
            double r = 0;
            if (exp != 0 || mant != 0) {
                r = std::ldexp(double(mant), exp - 16383 - 63);
                if (e[0] & 0x80) r = -r;
            }
            rate = unsigned(std::lround(std::fabs(r)));
            if (aifc && size >= 22) {
                const char* comp = reinterpret_cast<const char*>(data.data() + payload + 18);
                is_float = !std::memcmp(comp, "fl32", 4) || !std::memcmp(comp, "FL32", 4);
            }
        } else if (!std::memcmp(id, "SSND", 4) && size >= 8) {
            uint32_t offset = rd32be(data.data() + payload);
            pcm = data.data() + payload + 8 + offset;
            pcm_bytes = size - 8 - offset;
            (void)frames;
        }
        i = payload + size + (size & 1);
    }
    if (!pcm || !channels || !rate || !bits) { out.error = "aiff missing chunks"; return out; }
    out.sample_rate = rate ? rate : 44100;
    pcm_to_mono(pcm, pcm_bytes, channels, bits / 8, true, is_float, out.mono, out.error);
    return out;
}

} // namespace

LoadedSample load_audio_file(const std::string& path) {
    LoadedSample out;
    out.path = path;
    out.name = std::filesystem::path(path).filename().string();
    std::string error;
    auto data = read_all(path, error);
    if (!error.empty()) { out.error = error; return out; }
    if (data.size() >= 12 && !std::memcmp(data.data(), "RIFF", 4)) return load_wav(data, path);
    if (data.size() >= 12 && !std::memcmp(data.data(), "FORM", 4)) return load_aiff(data, path);
    out.error = "unknown audio type";
    return out;
}

LoadedSample synth_demo(const std::string& kind, unsigned sample_rate) {
    LoadedSample out;
    out.name = kind == "glitch" ? "builtin_glitch" : "builtin_kick";
    out.sample_rate = sample_rate;
    if (kind == "glitch") {
        const unsigned n = sample_rate;
        out.mono.resize(n);
        for (unsigned i = 0; i < n; ++i) {
            float t = float(i) / float(sample_rate);
            float env = std::exp(-t * 3.5f);
            float carrier = 180.0f + 90.0f * std::sin(6.2831853f * 6.0f * t);
            float mod = std::sin(6.2831853f * 48.0f * t) * (30.0f + 180.0f * std::exp(-t * 4.0f));
            float tone = std::sin(6.2831853f * carrier * t + mod) * env;
            float noise = ((float((i * 1103515245u + 12345u) & 0xffff) / 32768.0f) - 1.0f) * std::exp(-t * 14.0f) * 0.3f;
            out.mono[i] = 0.55f * tone + noise;
        }
        return out;
    }
    const unsigned n = unsigned(sample_rate * 0.7f);
    out.mono.resize(n);
    for (unsigned i = 0; i < n; ++i) {
        float t = float(i) / float(sample_rate);
        float env = std::exp(-t * 9.0f);
        float click = std::exp(-t * 140.0f) * std::sin(6.2831853f * 1600.0f * t) * 0.35f;
        float body = std::sin(6.2831853f * (58.0f * std::exp(-t * 5.0f) + 38.0f) * t) * env;
        out.mono[i] = 0.9f * body + click;
    }
    return out;
}

bool write_wav_mono(const std::string& path, const std::vector<float>& mono, unsigned sample_rate,
                    std::string& error) {
    if (mono.empty() || !sample_rate) {
        error = "empty";
        return false;
    }
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot create";
        return false;
    }
    auto put32 = [&](uint32_t v) {
        char b[4] = {char(v), char(v >> 8), char(v >> 16), char(v >> 24)};
        file.write(b, 4);
    };
    auto put16 = [&](uint16_t v) {
        char b[2] = {char(v), char(v >> 8)};
        file.write(b, 2);
    };
    const uint32_t data_bytes = uint32_t(mono.size() * 2);
    file.write("RIFF", 4);
    put32(36 + data_bytes);
    file.write("WAVEfmt ", 8);
    put32(16);
    put16(1);
    put16(1);
    put32(sample_rate);
    put32(sample_rate * 2);
    put16(2);
    put16(16);
    file.write("data", 4);
    put32(data_bytes);
    for (float s : mono) {
        const int16_t pcm = int16_t(std::clamp(s, -1.f, 1.f) * 32767.0f);
        put16(uint16_t(pcm));
    }
    if (!file.good()) {
        error = "write failed";
        return false;
    }
    return true;
}

} // namespace sg
