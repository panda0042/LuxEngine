#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <LuxEngine/Core/Math.hpp>
#include <span>
#include <vector>

namespace LuxEngine {

struct SandGrainSettings {
    uint32 resolution = 1024;
    uint32 grainsPerSide = 160;
    double diameterMetres = .00036;
    double variation = .36;
    uint32 seed = 1;
};

struct SandSurface {
    double widthMetres = 0;
    std::vector<uint8> color, normal, roughness;

    bool operator==(const SandSurface&) const = default;
};

// Periodic RGBA8 detail maps. Color is sRGB. Roughness and color modulate the base at 0.5 linear.
LUX_API bool BuildSandSurface(const SandGrainSettings& settings, SandSurface& output);

class LUX_API SandBed {
public:
    bool Configure(uint32 columns, uint32 rows, double spacing);
    double Height(double x, double z) const;
    bool Press(double x, double z, double radius, double depth);
    bool PressAndLift(double x, double z, double radius, double depth, double limit,
                      double& volume);
    bool Deposit(double x, double z, double volume);
    bool Wash(double centerZ, double radius, double fraction);
    void Reset();

private:
    uint32 columns_ = 0, rows_ = 0;
    double spacing_ = 0;
    std::vector<double> heights_;
};

struct ShoreFilm {
    double wetness = 0;
    double retainedDepth = 0;
    double foam = 0;
    double previousDepth = 0;
    double foamThickness = 0;
    double foamAge = 0;
    bool LUX_API Advance(double seconds, double waterDepth, double depression, double turbulence);
};

struct ShoreContact {
    double waterDepth = 0;
    double depression = 0;
    double turbulence = 0;
    Vec2 velocity{};
    double breaking = 0;
};

class LUX_API ShoreFilmGrid {
public:
    bool Configure(uint32 columns, uint32 rows, double spacing);
    bool Advance(double seconds, std::span<const ShoreContact> contacts);
    std::span<const ShoreFilm> Cells() const;
    void Reset();

private:
    uint32 columns_ = 0, rows_ = 0;
    double spacing_ = 0;
    std::vector<ShoreFilm> cells_, next_;
};

} // namespace LuxEngine
