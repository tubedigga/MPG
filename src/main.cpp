// SPDX-License-Identifier: AGPL-3.0-only
// Sample Glitch entry: sample-base runtime + SampleGlitchApp.
// Build with sample-base as submodule at base/ (see scripts/build-sample-glitch.sh).
#include "runtime/app.h"
#include "runtime/control_socket.h"
#include "runtime/inventory.h"
#include "runtime/options.h"
#include "runtime/run_app.h"
#include "sample_glitch/sample_glitch_app.h"
#include "sample_glitch/tools.h"
#include <sys/stat.h>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>

int main(int argc, char** argv) {
    umask(0077);
    try {
        if (auto code = run_sample_glitch_tool(argc, argv)) return *code;
        auto options = parse_options(argc, argv, "sample_glitch");
        switch (options.mode) {
        case Options::Mode::Run: {
            if (options.app != "sample_glitch")
                throw std::runtime_error("This build runs only Sample Glitch, not " + options.app);
            auto app = std::make_unique<SampleGlitchApp>();
            return run_app(*app, options);
        }
        case Options::Mode::Control:
            return send_control_command(options.runtime, options.command);
        case Options::Mode::ControlStream:
            return stream_control_commands(options.runtime);
        case Options::Mode::Hardware:
            return print_hardware();
        }
    } catch (const std::exception& error) {
        std::cerr << "sample-glitch: " << error.what() << '\n';
    }
    return 1;
}
