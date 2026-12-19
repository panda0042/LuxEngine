#pragma once

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>

namespace Northlight {
inline constexpr double SeaLevel = .16;
inline constexpr LuxEngine::Vec3 Tower{-2.4, 6.5, -55};

double Shoreline(double z);
double Bed(double x, double z);
LuxEngine::PointLight Beacon(double time);

class Cape {
public:
    void Upload(LuxEngine::GpuDevice& gpu);
    void Draw(LuxEngine::Renderer3D::Context& renderer, double time) const;
    void DrawBuoy(LuxEngine::Renderer3D::Context& renderer, LuxEngine::Vec3 position,
                  LuxEngine::Vec3 normal, LuxEngine::Vec3 signal) const;
    void Release();

private:
    LuxEngine::Mesh3D strand_, basalt_, buildings_, lantern_, gull_, buoy_, lens_;
    LuxEngine::Material3D sand_, stone_;
};
} // namespace Northlight
