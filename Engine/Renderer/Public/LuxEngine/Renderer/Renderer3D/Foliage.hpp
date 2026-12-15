#pragma once

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>

namespace LuxEngine {
// Local Y-up. Sag is a fraction (0..0.125) of each card's longest horizontal edge.
// UV V endpoints stay fixed. Zero sag only compacts identical vertices.
LUX_API bool PrepareFoliageMesh(std::vector<Vertex3D>& vertices, std::vector<uint32>& indices,
                                double sag = 0);

// Simplify connected rectangular UV grids to their four original corners.
LUX_API bool BuildFoliageCardLod(std::span<const Vertex3D> vertices,
                                 std::span<const uint32> indices,
                                 std::vector<Vertex3D>& outputVertices,
                                 std::vector<uint32>& outputIndices);

struct FoliageNeedles {
    double length = .035;
    double width = .0025;
    uint32 samplesPerTriangle = 6;
    uint32 seed = 1;
    uint8 alphaCutoff = 128;
};

LUX_API bool BuildFoliageNeedles(std::span<const Vertex3D> vertices,
                                 std::span<const uint32> indices, std::span<const uint8> rgba,
                                 uint32 width, uint32 height, const FoliageNeedles& settings,
                                 std::vector<Vertex3D>& outputVertices,
                                 std::vector<uint32>& outputIndices);
} // namespace LuxEngine
