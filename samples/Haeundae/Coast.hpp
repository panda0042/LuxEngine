#pragma once

#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <array>
#include <cmath>
#include <optional>

namespace Haeundae {
using namespace LuxEngine;

inline constexpr CoastalArc Beach{{0, 0}, 742, 94, 5.33f};
inline constexpr float SurfHeight = 1.12f;
inline constexpr double Patch = 96.;
inline constexpr double SandTile = 3.2256;
inline constexpr int BuoyCount = 29;

Vec2 SandCoordinates(Vec3 p, double z0);
Vec3 SwashPoint(double d, double z);
double IslandHeight(double x, double z);
double Width(double z);
double Bed(double x, double z);
Vec3 BeachPoint(double d, double z, double h = 0);
OceanSpectrumSettings Spectrum();
double Distance(Vec3 a, Vec3 b);

struct View {
    Vec3 eye, target;
    double fov;
};
enum class Shot { East, Aerial, West, Surf, Sand, Marina, Promenade, Offshore, Shore, Count };
View CameraAt(Shot shot, double seconds = 0);
View Tour(double seconds);

class Tide {
public:
    void Initialize(double startTime);
    bool Advance(double dt);
    OceanSample WaterAt(Vec3 point) const;
    Vec3 FloatAt(int i) const;

    double ColliderError() const {
        return error_;
    }

    double Time() const {
        return time_;
    }

    const OceanSpectrum& Ocean() const {
        return ocean_;
    }

    unsigned Updates() const {
        return updates_;
    }

private:
    OceanSpectrum ocean_;
    Scene scene_;
    std::array<Entity, BuoyCount> bodies_;
    std::array<Vec3, BuoyCount> anchors_;
    double time_ = 0, remainder_ = 0, error_ = 0, lastFft_ = 0;
    unsigned updates_ = 0;
    bool ready_ = false;
};
} // namespace Haeundae
