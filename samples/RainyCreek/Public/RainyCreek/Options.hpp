#pragma once

#include <RainyCreek/CreekState.hpp>
#include <filesystem>
#include <optional>

namespace RainyCreek {

struct Options {
    std::filesystem::path assets;
    std::filesystem::path capture;
    std::filesystem::path trace;
    std::optional<double> fixedTime;
    Lighting lighting = Lighting::Night;
    unsigned frames = 0;
    unsigned width = 1280;
    unsigned height = 800;
    unsigned monitor = 0;
    bool cinematic = false;
    bool enhanced = true;
    bool lamps = true;
    bool specularAntialiasing = true;
    bool multiscaleBloom = true;
    bool help = false;
    bool validate = false;
    bool smoke = false;
    bool benchmark = false;
    bool benchmarkVsync = false;
    bool disableVsync = false;
    bool unoptimized = false;
};

Options ParseOptions(int argc, char** argv);
void PrintHelp();

} // namespace RainyCreek
