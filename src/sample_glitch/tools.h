// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <optional>

// Returns a process exit code when argv is an offline tool (--self-test).
std::optional<int> run_sample_glitch_tool(int argc, char** argv);
