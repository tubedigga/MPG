// SPDX-License-Identifier: AGPL-3.0-only
// Shared Sample Glitch engine state (service / MIDI / audio / screen).
#pragma once
#include "sample_glitch/card_roots.h"
#include "sample_glitch/pad_cell.h"
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace sg {

enum class LoadRequestKind : uint8_t { None, File, Demo };

struct LoadRequest {
    LoadRequestKind kind = LoadRequestKind::None;
    int pad = 0;
    std::string path; // or demo kind
};

class Engine {
public:
    Engine();

    MasterClock clock;
    std::array<PadCell, k_num_pads> pads {};
    std::atomic<int> focused {0};
    std::atomic<uint8_t> page {uint8_t(PadPage::Perform)};
    std::atomic<uint8_t> main_volume {100};
    std::atomic<bool> shift {false};

    // Browser (service + MIDI + screen). Guard with browser_lock for vectors.
    std::mutex browser_lock;
    CardDiscovery card {};
    std::string browser_folder;
    std::vector<BrowserEntry> browser_entries;
    std::atomic<int> browser_cursor {0};
    std::atomic<bool> browser_dirty {true};
    std::string status_line {"Sample Glitch"};

    // Load queue: MIDI asks, service fulfills, audio swaps shared_ptr.
    std::mutex load_lock;
    LoadRequest pending_load {};
    std::array<std::shared_ptr<const LoadedSample>, k_num_pads> live_samples {};

    PadCell& pad(int i) { return pads[size_t(std::clamp(i, 0, int(k_num_pads) - 1))]; }
    PadCell& focus() { return pad(focused.load()); }

    void refresh_card();
    void open_browser();
    void browser_up();
    void browser_move(int delta);
    void browser_activate(); // enter folder or queue load onto focused pad
    void queue_load_file(int pad, const std::string& path);
    void queue_demo_if_empty();
    bool service_loads(); // service thread: perform pending load; true if work done

    // Audio
    void audio_opened(unsigned rate);
    void render(float* interleaved_stereo, unsigned frames);

    // Pad launch from MIDI
    void pad_press(int pad, float velocity);
    void pad_release(int pad);
    void apply_due_launches();

    // Transport / edit helpers
    void half_length();
    void double_length();
    void cycle_launch_mode(int pad);
    void toggle_step_at_cursor();
    void nudge_edit(int which, float delta); // 0 start, 1 end, 2 pitch

    int seq_cursor = 0;
};

} // namespace sg
