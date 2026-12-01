// SPDX-License-Identifier: AGPL-3.0-only
// SD / volume discovery for the Sample Glitch browser.
// Prefer stock SAMPLE card layout; MPG/samples is optional.
#pragma once
#include <string>
#include <vector>

namespace sg {

struct SampleRoot {
    std::string path;   // absolute folder
    std::string label;  // short UI label
    bool preferred = false;
};

struct CardDiscovery {
    std::string card_top;                 // e.g. /media/<id> or /Volumes/MPC Sample
    std::vector<SampleRoot> roots;        // existing sample folders (+ card top)
    std::string default_folder;           // where the browser opens
};

// Host override: SAMPLE_GLITCH_CARD=/Volumes/MPC Sample
// On device: first /media/* mount from platform storage paths.
// Also accepts an explicit list of mount tops (tests / offline).
CardDiscovery discover_card(const std::vector<std::string>& mount_tops = {});

// Relative folders under the card top, Ash stock-first.
// 1) Sample Library  2) Samples  3) samples  4) MPG/samples
inline const char* const k_stock_sample_dirs[] = {
    "Sample Library",
    "Samples",
    "samples",
    "MPG/samples",
};

// Factory / internal SAMPLE libraries (device), listed when present.
inline const char* const k_internal_sample_dirs[] = {
    "/content/Sample Library",
    "/content/Samples",
    "/data/UserContent/Sample Library",
    "/data/UserContent/Samples",
};

bool is_audio_filename(const std::string& name);

struct BrowserEntry {
    std::string path;
    std::string name;
    bool is_folder = false;
};

// List one folder: subfolders + WAV/AIFF files, folders first, A–Z.
// When at_card_top, also inject shortcut rows for every discovered sample root
// that is a direct child (or MPG/samples) so Ash can jump without hunting.
std::vector<BrowserEntry> list_browser_folder(const std::string& folder,
                                              const CardDiscovery& card,
                                              bool inject_root_shortcuts);

} // namespace sg
