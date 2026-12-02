#pragma once

#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <span>
#include <vector>

namespace RainyCreek {

struct CpuMesh {
    std::vector<LuxEngine::Vertex3D> vertices;
    std::vector<LuxEngine::uint32> indices;
};

struct GroundNormalMap {
    LuxEngine::uint32 width = 0;
    LuxEngine::uint32 height = 0;
    std::vector<LuxEngine::uint8> pixels;
};

float StreamCenter(float z);
float TerrainHeight(float x, float z);
float WaterHeight();

CpuMesh BuildTerrain();
GroundNormalMap BuildGroundNormals(std::span<const LuxEngine::uint8> rgba, int width, int height);
LuxEngine::WaterSurface BuildWater(bool detailed = false);
inline constexpr double RainFallHeight = 8.0;
CpuMesh BuildRain(unsigned phase, unsigned phaseCount = 24);
CpuMesh BuildContinuousRain(unsigned phase, unsigned phaseCount = 24);
CpuMesh BuildLampPost();
CpuMesh BuildLampGlass();
CpuMesh BuildFootbridge();
CpuMesh BuildForestBackdrop();

} // namespace RainyCreek
