// SPDX-License-Identifier: AGPL-3.0-only
#include "sample_glitch/card_roots.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace sg {
namespace fs = std::filesystem;

namespace {

bool dir_exists(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

std::string label_for(const std::string& card_top, const std::string& abs) {
    if (!card_top.empty() && abs.rfind(card_top, 0) == 0) {
        auto rel = abs.size() > card_top.size() + 1 ? abs.substr(card_top.size() + 1) : std::string(".");
        return rel.empty() ? "CARD" : rel;
    }
    return abs;
}

void add_root(CardDiscovery& out, const std::string& path, const std::string& label, bool preferred) {
    if (path.empty() || !dir_exists(path)) return;
    for (const auto& r : out.roots)
        if (r.path == path) return;
    out.roots.push_back(SampleRoot {path, label, preferred});
}

std::vector<std::string> default_mounts() {
    std::vector<std::string> tops;
    if (const char* forced = std::getenv("SAMPLE_GLITCH_CARD")) {
        if (*forced) tops.emplace_back(forced);
        return tops;
    }
    // macOS Finder volume (label casing varies: MPC SAMPLE / MPC Sample)
    for (const char* vol : {"/Volumes/MPC SAMPLE", "/Volumes/MPC Sample", "/Volumes/MPC sample"})
        if (dir_exists(vol)) tops.emplace_back(vol);
    // Device: every /media/* folder that looks like a mount
    std::error_code ec;
    if (dir_exists("/media")) {
        for (const auto& entry : fs::directory_iterator("/media", ec)) {
            if (!entry.is_directory(ec)) continue;
            tops.push_back(entry.path().string());
        }
    }
    return tops;
}

} // namespace

bool is_audio_filename(const std::string& name) {
    auto dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return false;
    std::string ext = name.substr(dot + 1);
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    return ext == "wav" || ext == "aif" || ext == "aiff";
}

CardDiscovery discover_card(const std::vector<std::string>& mount_tops) {
    CardDiscovery out;
    auto tops = mount_tops.empty() ? default_mounts() : mount_tops;
    for (const auto& top_raw : tops) {
        fs::path top = fs::path(top_raw).lexically_normal();
        if (top.filename().empty()) top = top.parent_path();
        if (!dir_exists(top)) continue;
        if (out.card_top.empty()) out.card_top = top.string();

        // Ash: prefer SD "Sample Library" (capital S, space, Library) — not empty Samples/.
        for (const char* rel : k_stock_sample_dirs) {
            fs::path p = top / rel;
            add_root(out, p.string(), label_for(out.card_top, p.string()),
                     std::string(rel) == "Sample Library");
        }
        // Card top itself — browse anything already on the card.
        add_root(out, top.string(), "CARD TOP", false);
    }

    for (const char* internal : k_internal_sample_dirs)
        add_root(out, internal, label_for({}, internal),
                 std::string(internal).find("Sample Library") != std::string::npos);

    // Default browse: Sample Library when present, else Samples/, else first root.
    for (const auto& r : out.roots)
        if (r.preferred) { out.default_folder = r.path; break; }
    if (out.default_folder.empty()) {
        for (const auto& r : out.roots)
            if (r.label == "Samples" || r.label.rfind("Samples", 0) == 0) {
                out.default_folder = r.path;
                break;
            }
    }
    if (out.default_folder.empty()) {
        for (const auto& r : out.roots)
            if (r.label == "samples" || r.label.find("samples") != std::string::npos) {
                out.default_folder = r.path;
                break;
            }
    }
    if (out.default_folder.empty() && !out.roots.empty())
        out.default_folder = out.roots.front().path;
    if (out.default_folder.empty())
        out.default_folder = out.card_top;
    return out;
}

std::vector<BrowserEntry> list_browser_folder(const std::string& folder,
                                              const CardDiscovery& card,
                                              bool inject_root_shortcuts) {
    std::vector<BrowserEntry> out;
    if (folder.empty()) return out;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return out;

    const bool at_top = !card.card_top.empty() && folder == card.card_top;
    if (inject_root_shortcuts && at_top) {
        for (const auto& r : card.roots) {
            if (r.path == card.card_top) continue;
            // Only inject if the root is under this card.
            if (!card.card_top.empty() && r.path.rfind(card.card_top, 0) != 0) continue;
            BrowserEntry e;
            e.path = r.path;
            e.name = r.preferred ? (r.label + " *") : r.label;
            e.is_folder = true;
            out.push_back(std::move(e));
        }
    }

    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        const auto name = entry.path().filename().string();
        if (name.empty() || name[0] == '.') continue;
        BrowserEntry row;
        row.path = entry.path().string();
        row.name = name;
        if (entry.is_directory(ec)) {
            row.is_folder = true;
            // Skip duplicates already injected as shortcuts.
            bool dup = false;
            for (const auto& existing : out)
                if (existing.path == row.path) { dup = true; break; }
            if (!dup) out.push_back(std::move(row));
        } else if (entry.is_regular_file(ec) && is_audio_filename(name)) {
            row.is_folder = false;
            out.push_back(std::move(row));
        }
    }

    std::sort(out.begin(), out.end(), [](const BrowserEntry& a, const BrowserEntry& b) {
        if (a.is_folder != b.is_folder) return a.is_folder > b.is_folder;
        return a.name < b.name;
    });
    return out;
}

} // namespace sg
