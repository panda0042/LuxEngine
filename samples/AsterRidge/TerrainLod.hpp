#pragma once

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>
#include <vector>

namespace AsterRidge {

struct TileRange {
    LuxEngine::Vec3 minimum, maximum;
    float end = 720;

    bool Detailed(LuxEngine::Vec3 camera) const {
        const auto x = std::clamp(camera.x, minimum.x, maximum.x);
        const auto z = std::clamp(camera.z, minimum.z, maximum.z);
        return std::hypot(camera.x - x, camera.z - z) < end;
    }
};

struct TileData {
    TileRange range;
    std::vector<LuxEngine::Vertex3D> vertices;
    std::vector<LuxEngine::uint32> fine, coarse;
    std::vector<float> offsets;
};

inline TileData BuildTile(std::span<const LuxEngine::Vertex3D> grid, int stride, int x, int z,
                          int width, int depth) {
    if (stride <= 0 || x < 0 || z < 0 || width < 2 || depth < 2 || width % 2 || depth % 2 ||
        x >= stride || width >= stride - x || size_t(z) + size_t(depth) >= grid.size() / stride)
        throw std::invalid_argument("Invalid terrain tile bounds");

    TileData tile;
    const auto pitch = static_cast<LuxEngine::uint32>(width + 1);
    tile.vertices.reserve(size_t(pitch) * (depth + 1));
    for (int j = 0; j <= depth; ++j) {
        const auto row = grid.subspan((size_t(z) + j) * stride + x, pitch);
        tile.vertices.insert(tile.vertices.end(), row.begin(), row.end());
    }
    tile.range.minimum = tile.vertices.front().position;
    tile.range.maximum = tile.vertices.back().position;
    tile.offsets.resize(tile.vertices.size());
    tile.fine.reserve(size_t(width) * depth * 6);
    for (int j = 0; j < depth; ++j)
        for (int i = 0; i < width; ++i) {
            const auto a = j * pitch + i;
            tile.fine.insert(tile.fine.end(),
                             {a, a + pitch, a + 1, a + 1, a + pitch, a + pitch + 1});
        }
    const auto offset = [&](unsigned index, double height) {
        const auto delta = float(height - tile.vertices[index].position.y);
        tile.offsets[index] = delta;
        tile.range.end = std::max(tile.range.end, std::abs(delta) * 48.f);
    };
    for (int j = 0; j < depth; j += 2)
        for (int i = 0; i < width; i += 2) {
            const auto a = j * pitch + i, b = a + 2, c = a + pitch * 2, d = c + 2;
            const auto center = a + pitch + 1;
            const auto& p = tile.vertices[a].position;
            const auto& q = tile.vertices[d].position;
            const auto& m = tile.vertices[center].position;
            if (!(p.x < m.x && m.x < q.x && p.z < m.z && m.z < q.z))
                throw std::invalid_argument("Terrain grid must increase along X and Z");
            const auto u = (m.x - p.x) / (q.x - p.x);
            const auto v = (m.z - p.z) / (q.z - p.z);
            const auto by = tile.vertices[b].position.y, cy = tile.vertices[c].position.y;
            const bool left = i == 0, right = i + 2 == width, top = j == 0, bottom = j + 2 == depth;
            if (!left)
                offset(a + pitch, std::lerp(p.y, cy, v));
            if (!top)
                offset(a + 1, std::lerp(p.y, by, u));
            if (!left && !right && !top && !bottom) {
                offset(center, u + v <= 1 ? p.y + u * (by - p.y) + v * (cy - p.y)
                                          : q.y + (1 - u) * (cy - q.y) + (1 - v) * (by - q.y));
                tile.coarse.insert(tile.coarse.end(), {a, c, b, b, c, d});
                continue;
            }
            // Border fans retain every outer edge vertex even next to a fine tile.
            const auto edge = [&](unsigned from, unsigned mid, unsigned to, bool split) {
                if (split)
                    tile.coarse.insert(tile.coarse.end(), {center, from, mid, center, mid, to});
                else
                    tile.coarse.insert(tile.coarse.end(), {center, from, to});
            };
            edge(a, a + pitch, c, left);
            edge(c, c + 1, d, bottom);
            edge(d, b + pitch, b, right);
            edge(b, a + 1, a, top);
        }
    return tile;
}
} // namespace AsterRidge
