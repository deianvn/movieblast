#include "ui/MovieBlastApp.hpp"

#include <kit2d/GameMain.hpp>

#include <cstdio>
#include <cstdlib>
#include <string>

int kit2d::gameMain(int argc, char** argv) {
    movieblast::ui::LaunchOptions options;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--phone" || arg == "--mobile") {
            options.layoutOverride = movieblast::core::LayoutPreference::Phone;
        } else if (arg == "--tv") {
            options.layoutOverride = movieblast::core::LayoutPreference::Tv;
        } else if (arg == "--auto") {
            options.layoutOverride = movieblast::core::LayoutPreference::Auto;
        } else if (arg == "--mount" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const auto eq = spec.find('=');
            if (eq != std::string::npos && eq > 0 && eq + 1 < spec.size()) {
                options.initialMounts.emplace_back(spec.substr(0, eq), spec.substr(eq + 1));
            } else {
                options.initialMounts.emplace_back("Network Share", spec);
            }
        } else if (arg == "--sub" && i + 1 < argc) {
            options.initialSubtitleUriOrPath = argv[++i];
        } else if (arg == "--sub-encoding" && i + 1 < argc) {
            options.initialSubtitleEncoding = argv[++i];
        } else if (arg == "--fs-encoding" && i + 1 < argc) {
            options.initialFilenameEncoding = argv[++i];
        } else if (arg == "--data-dir" && i + 1 < argc) {
            options.dataDirOverride = argv[++i];
        } else if (arg == "--handoff-file" && i + 1 < argc) {
            options.handoffFilePath = argv[++i];
        } else if (arg == "--fullscreen") {
            options.fullscreen = true;
        } else if (arg == "--hidden") {
            options.hidden = true;
        } else if (arg == "--mock-engine") {
            options.useMockEngine = true;
        } else if (arg == "--headless-frames" && i + 1 < argc) {
            options.headlessFrames = std::atoi(argv[++i]);
        } else if (!arg.empty() && arg.front() != '-') {
            options.initialMediaUriOrPath = arg;
        }
    }

    movieblast::ui::MovieBlastApp app;
    std::string error;
    if (!app.initialize(options, &error)) {
        std::fprintf(stderr, "MovieBlast failed to initialize: %s\n", error.c_str());
        return 1;
    }
    return app.run();
}
