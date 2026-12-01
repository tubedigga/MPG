// SPDX-License-Identifier: AGPL-3.0-only
// Host unit test: Sample Library preferred; Samples/ fallback; nested folders.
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
    touch_dir(root / "Sample Library" / "Drums" / "Kicks");
    touch_dir(root / "Samples");
    touch_dir(root / "samples");
    touch_dir(root / "MPG" / "samples");
    touch_dir(root / "Other");
    touch_file(root / "Sample Library" / "Drums" / "Kicks" / "kick.wav");
    touch_file(root / "Sample Library" / "hat.aiff");
    touch_file(root / "Samples" / "skip.txt");
    touch_file(root / "MPG" / "samples" / "demo.aiff");
    touch_file(root / "loose.wav");

    auto card = sg::discover_card({root.string()});
    assert(card.card_top == root.string());
    assert(!card.default_folder.empty());
    assert(card.default_folder == (root / "Sample Library").string());

    bool saw_lib = false, saw_samples = false, saw_lower = false, saw_mpg = false, saw_top = false;
    for (const auto& r : card.roots) {
        if (r.path == (root / "Sample Library").string()) {
            saw_lib = true;
            assert(r.preferred);
        }
        if (r.path == (root / "Samples").string()) {
            saw_samples = true;
            assert(!r.preferred);
        }
        if (r.path == (root / "samples").string()) { saw_lower = true; assert(!r.preferred); }
        if (r.path == (root / "MPG" / "samples").string()) saw_mpg = true;
        if (r.path == root.string()) saw_top = true;
    }
    assert(saw_lib && saw_samples && saw_lower && saw_mpg && saw_top);

    // Fallback when Sample Library missing → Samples/
    {
        const fs::path bare = fs::temp_directory_path() / "sg-card-roots-fallback";
        fs::remove_all(bare);
        touch_dir(bare / "Samples" / "Kicks");
        touch_file(bare / "Samples" / "kick.wav");
        auto fb = sg::discover_card({bare.string()});
        assert(fb.default_folder == (bare / "Samples").string());
        fs::remove_all(bare);
    }

    auto in_lib = sg::list_browser_folder((root / "Sample Library").string(), card, false);
    bool hat = false, drums = false;
    for (const auto& e : in_lib) {
        if (e.name == "hat.aiff") hat = true;
        if (e.name == "Drums") drums = true;
    }
    assert(hat && drums);

    auto nested = sg::list_browser_folder(
        (root / "Sample Library" / "Drums" / "Kicks").string(), card, false);
    bool kick = false;
    for (const auto& e : nested)
        if (e.name == "kick.wav") kick = true;
    assert(kick);

    assert(sg::is_audio_filename("x.WAV"));
    assert(sg::is_audio_filename("y.aiff"));
    assert(!sg::is_audio_filename("z.mp3"));

    fs::remove_all(root);
    std::cout << "OK test_card_roots\n";
    return 0;
}
