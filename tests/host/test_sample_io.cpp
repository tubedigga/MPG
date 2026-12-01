// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/sample_io.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <vector>

static void write_u16(std::ostream& o, uint16_t v) {
    o.put(char(v & 0xff)); o.put(char((v >> 8) & 0xff));
}
static void write_u32(std::ostream& o, uint32_t v) {
    o.put(char(v & 0xff)); o.put(char((v >> 8) & 0xff));
    o.put(char((v >> 16) & 0xff)); o.put(char((v >> 24) & 0xff));
}

static std::string write_wav(const std::string& path) {
    const int rate = 44100;
    const int frames = 128;
    std::ofstream o(path, std::ios::binary);
    o.write("RIFF", 4);
    write_u32(o, 36 + frames * 2);
    o.write("WAVEfmt ", 8);
    write_u32(o, 16);
    write_u16(o, 1);
    write_u16(o, 1);
    write_u32(o, rate);
    write_u32(o, rate * 2);
    write_u16(o, 2);
    write_u16(o, 16);
    o.write("data", 4);
    write_u32(o, frames * 2);
    for (int i = 0; i < frames; ++i) {
        int16_t s = int16_t(std::sin(i * 0.2) * 16000);
        write_u16(o, uint16_t(s));
    }
    return path;
}

static void write_u16be(std::ostream& o, uint16_t v) {
    o.put(char((v >> 8) & 0xff)); o.put(char(v & 0xff));
}
static void write_u32be(std::ostream& o, uint32_t v) {
    o.put(char((v >> 24) & 0xff)); o.put(char((v >> 16) & 0xff));
    o.put(char((v >> 8) & 0xff)); o.put(char(v & 0xff));
}

static std::string write_aiff(const std::string& path) {
    const int frames = 64;
    std::ofstream o(path, std::ios::binary);
    o.write("FORM", 4);
    write_u32be(o, 4 + 8 + 18 + 8 + 8 + frames * 2);
    o.write("AIFF", 4);
    o.write("COMM", 4);
    write_u32be(o, 18);
    write_u16be(o, 1);
    write_u32be(o, frames);
    write_u16be(o, 16);
    // 80-bit 44100: exponent + mantissa (approx)
    // 44100 = 0x400E AC44 0000 0000 0000 in extended
    const unsigned char ext[10] = {0x40, 0x0e, 0xac, 0x44, 0, 0, 0, 0, 0, 0};
    o.write(reinterpret_cast<const char*>(ext), 10);
    o.write("SSND", 4);
    write_u32be(o, 8 + frames * 2);
    write_u32be(o, 0);
    write_u32be(o, 0);
    for (int i = 0; i < frames; ++i) {
        int16_t s = int16_t(i * 200);
        write_u16be(o, uint16_t(s));
    }
    return path;
}

int main() {
    auto kick = sg::synth_demo("kick");
    auto glitch = sg::synth_demo("glitch");
    assert(kick.ok() && glitch.ok());
    assert(kick.mono.size() > 1000);
    assert(glitch.mono.size() > 1000);

    const std::string wav = "/tmp/sg-test.wav";
    const std::string aif = "/tmp/sg-test.aiff";
    write_wav(wav);
    write_aiff(aif);
    auto w = sg::load_audio_file(wav);
    auto a = sg::load_audio_file(aif);
    assert(w.ok());
    assert(a.ok());
    assert(w.sample_rate == 44100);
    assert(a.mono.size() == 64);

    std::cout << "OK test_sample_io\n";
    return 0;
}
