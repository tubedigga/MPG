// SPDX-License-Identifier: AGPL-3.0-only
// Free-running master clock + launch quantization.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>

namespace sg {

enum class LaunchQuant : uint8_t {
    Immediate = 0,
    Step16th,
    Step8th,
    Quarter,
    Half,
    Bar,
    Count
};

inline const char* quant_name(LaunchQuant q) {
    switch (q) {
    case LaunchQuant::Immediate: return "free";
    case LaunchQuant::Step16th: return "1/16";
    case LaunchQuant::Step8th: return "1/8";
    case LaunchQuant::Quarter: return "1/4";
    case LaunchQuant::Half: return "1/2";
    case LaunchQuant::Bar: return "bar";
    default: return "?";
    }
}

inline float quant_beats(LaunchQuant q) {
    switch (q) {
    case LaunchQuant::Immediate: return 0.f;
    case LaunchQuant::Step16th: return 0.25f;
    case LaunchQuant::Step8th: return 0.5f;
    case LaunchQuant::Quarter: return 1.f;
    case LaunchQuant::Half: return 2.f;
    case LaunchQuant::Bar: return 4.f;
    default: return 0.f;
    }
}

struct PendingLaunch {
    int pad = -1;
    bool want_on = false;
    int64_t when = 0;
};

class MasterClock {
public:
    explicit MasterClock(unsigned sample_rate = 44100, float tempo = 120.f)
        : sample_rate_(sample_rate), tempo_(tempo) {}

    void set_sample_rate(unsigned sr) { sample_rate_ = sr ? sr : 44100; }
    unsigned sample_rate() const { return sample_rate_; }

    void set_tempo(float bpm) { tempo_ = std::max(20.f, std::min(400.f, bpm)); }
    float tempo() const { return tempo_; }
    void nudge_tempo(float delta) { set_tempo(tempo_ + delta); }

    LaunchQuant global_quant() const { return global_quant_; }
    void set_global_quant(LaunchQuant q) { global_quant_ = q; }
    void cycle_global_quant(int delta = 1) {
        int n = int(LaunchQuant::Count);
        int i = (int(global_quant_) + delta) % n;
        if (i < 0) i += n;
        global_quant_ = LaunchQuant(i);
    }

    bool running() const { return running_; }
    void set_running(bool on) { running_ = on; }

    int64_t sample_pos() const { return sample_pos_; }
    double beat() const { return double(sample_pos_) / samples_per_beat(); }
    double samples_per_beat() const { return sample_rate_ * 60.0 / double(tempo_); }

    void advance(unsigned frames) {
        if (running_) sample_pos_ += frames;
    }

    void reset() {
        sample_pos_ = 0;
        std::lock_guard<std::mutex> guard(pending_lock_);
        for (auto& p : pending_) p.pad = -1;
    }

    int64_t next_quant_sample(LaunchQuant q) const {
        const float beats = quant_beats(q);
        if (beats <= 0.f) return sample_pos_;
        const double grid = double(beats) * samples_per_beat();
        if (grid <= 1.0) return sample_pos_;
        const int64_t n = int64_t(double(sample_pos_) / grid);
        int64_t boundary = int64_t(n * grid);
        if (boundary < sample_pos_) boundary = int64_t((n + 1) * grid);
        return boundary;
    }

    void schedule(int pad, bool want_on, LaunchQuant q, bool use_global) {
        if (pad < 0) return;
        LaunchQuant effective = use_global ? global_quant_ : q;
        const int64_t when = next_quant_sample(effective);
        std::lock_guard<std::mutex> guard(pending_lock_);
        for (auto& p : pending_)
            if (p.pad == pad) { p.want_on = want_on; p.when = when; return; }
        for (auto& p : pending_)
            if (p.pad < 0) { p = PendingLaunch {pad, want_on, when}; return; }
    }

    // Audio thread: collect due launches into `out`, return count.
    unsigned pop_due(PendingLaunch* out, unsigned max_out) {
        if (!out || max_out == 0) return 0;
        std::lock_guard<std::mutex> guard(pending_lock_);
        unsigned n = 0;
        for (auto& p : pending_) {
            if (p.pad < 0) continue;
            if (p.when > sample_pos_) continue;
            if (n < max_out) out[n++] = p;
            p.pad = -1;
        }
        return n;
    }

private:
    unsigned sample_rate_ = 44100;
    float tempo_ = 120.f;
    int64_t sample_pos_ = 0;
    bool running_ = true;
    LaunchQuant global_quant_ = LaunchQuant::Step16th;
    std::array<PendingLaunch, 16> pending_ {}; // one slot per Pad Bank A pad
    std::mutex pending_lock_;
};

} // namespace sg
