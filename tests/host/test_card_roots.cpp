// SPDX-License-Identifier: AGPL-3.0-only
// Host unit test: stock Samples/ preferred; samples/ + MPG/samples visible.
#include "sample_glitch/card_roots.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

static void touch_dir(const fs::path& p) { fs::create_directories(p); }
static void touch_file(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream(p.string()) << "x";
}

int main() {
    const fs::path root = fs::temp_directory_path() / "sg-card-roots-test";
    fs::remove_all(root);
    touch_dir(root / "Samples" / "Kicks");
    touch_dir(root / "samples");
    touch_dir(root / "MPG" / "samples");
    touch_dir(root / "Other");
    touch_file(root / "Samples" / "kick.wav");
    touch_file(root / "Samples" / "skip.txt");
    touch_file(root / "MPG" / "samples" / "demo.aiff");
    touch_file(root / "loose.wav");

    auto card = sg::discover_card({root.string()});
    assert(card.card_top == root.string());
    assert(!card.default_folder.empty());
    assert(card.default_folder == (root / "Samples").string());

    bool saw_samples = false, saw_lower = false, saw_mpg = false, saw_top = false;
    for (const auto& r : card.roots) {
        if (r.path == (root / "Samples").string()) { saw_samples = true; assert(r.preferred); }
        if (r.path == (root / "samples").string()) { saw_lower = true; assert(!r.preferred); }
        if (r.path == (root / "MPG" / "samples").string()) saw_mpg = true;
        if (r.path == root.string()) saw_top = true;
    }
    assert(saw_samples && saw_lower && saw_mpg && saw_top);

    auto at_top = sg::list_browser_folder(root.string(), card, true);
    bool shortcut_samples = false, loose = false, other = false;
    for (const auto& e : at_top) {
        if (e.path == (root / "Samples").string()) shortcut_samples = true;
        if (e.name == "loose.wav") loose = true;
        if (e.name == "Other") other = true;
    }
    assert(shortcut_samples && loose && other);

    auto in_samples = sg::list_browser_folder((root / "Samples").string(), card, false);
    assert(in_samples.size() >= 2);
    bool kick = false, kicks_dir = false, txt = false;
    for (const auto& e : in_samples) {
        if (e.name == "kick.wav") kick = true;
        if (e.name == "Kicks") kicks_dir = true;
        if (e.name == "skip.txt") txt = true;
    }
    assert(kick && kicks_dir && !txt);

    assert(sg::is_audio_filename("x.WAV"));
    assert(sg::is_audio_filename("y.aiff"));
    assert(!sg::is_audio_filename("z.mp3"));

    fs::remove_all(root);
    std::cout << "OK test_card_roots\n";
    return 0;
}
