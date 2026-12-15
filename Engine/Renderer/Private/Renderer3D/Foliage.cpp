#include <LuxEngine/Renderer/Renderer3D/Foliage.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>

namespace LuxEngine {
namespace {
auto VertexKey(const Vertex3D& v) {
    return std::array<double, 13>{v.position.x, v.position.y, v.position.z,  v.normal.x,
                                  v.normal.y,   v.normal.z,   v.texCoords.x, v.texCoords.y,
                                  v.color.x,    v.color.y,    v.color.z,     v.color.w,
                                  v.windWeight};
}

bool ValidVertex(const Vertex3D& v) {
    return v.windWeight >= 0 && v.windWeight <= 1 &&
           std::ranges::all_of(VertexKey(v), [](double x) { return std::isfinite(x); });
}

struct Card {
    double minV = std::numeric_limits<double>::max();
    double maxV = std::numeric_limits<double>::lowest();
    double edgeSquared = 0;
    double drop = 0;
};

std::vector<uint32> CardRoots(size_t count, std::span<const uint32> indices) {
    std::vector<uint32> parent(count);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](uint32 v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    for (size_t i = 0; i < indices.size(); i += 3) {
        const auto a = root(indices[i]);
        parent[root(indices[i + 1])] = a;
        parent[root(indices[i + 2])] = a;
    }
    for (uint32 i = 0; i < parent.size(); ++i)
        parent[i] = root(i);
    return parent;
}

bool BendCards(std::vector<Vertex3D>& vertices, const std::vector<uint32>& indices, double sag) {
    const auto parent = CardRoots(vertices.size(), indices);
    std::vector<Card> cards(vertices.size());
    for (size_t i = 0; i < indices.size(); i += 3) {
        auto& card = cards[parent[indices[i]]];
        const auto& a = vertices[indices[i]].position;
        const auto& b = vertices[indices[i + 1]].position;
        const auto& c = vertices[indices[i + 2]].position;
        for (auto edge : {b - a, c - b, a - c})
            card.edgeSquared = std::max(card.edgeSquared, edge.x * edge.x + edge.z * edge.z);
    }
    for (uint32 i = 0; i < vertices.size(); ++i) {
        auto& card = cards[parent[i]];
        const auto v = vertices[i].texCoords.y;
        card.minV = std::min(card.minV, v);
        card.maxV = std::max(card.maxV, v);
    }
    for (uint32 i = 0; i < vertices.size(); ++i) {
        if (i != parent[i])
            continue;
        auto& card = cards[i];
        if (!std::isfinite(card.edgeSquared) || !std::isfinite(card.maxV - card.minV))
            return false;
        card.drop = sag * std::sqrt(card.edgeSquared);
    }
    for (uint32 i = 0; i < vertices.size(); ++i) {
        const auto& card = cards[parent[i]];
        auto& vertex = vertices[i];
        if (vertex.texCoords.y == card.minV || vertex.texCoords.y == card.maxV)
            continue;
        const double t = (vertex.texCoords.y - card.minV) / (card.maxV - card.minV);
        vertex.position.y -= card.drop * (4 * t * (1 - t));
        const auto& p = vertex.position;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return false;
    }
    return true;
}
} // namespace

bool BuildFoliageCardLod(std::span<const Vertex3D> vertices, std::span<const uint32> indices,
                         std::vector<Vertex3D>& outputVertices,
                         std::vector<uint32>& outputIndices) {
    if (indices.empty() || indices.size() % 3 || vertices.size() > UINT32_MAX ||
        std::ranges::any_of(
            indices, [&](uint32 i) { return i >= vertices.size() || !ValidVertex(vertices[i]); }))
        return false;

    struct Grid {
        Vec2 low, high;
        double area = 0;
        std::array<uint32, 4> corners{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    };

    const auto parent = CardRoots(vertices.size(), indices);
    std::map<uint32, Grid> grids;
    for (size_t i = 0; i < indices.size(); i += 3) {
        const auto a = vertices[indices[i]].texCoords;
        const auto b = vertices[indices[i + 1]].texCoords;
        const auto c = vertices[indices[i + 2]].texCoords;
        const double area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        auto& grid = grids.try_emplace(parent[indices[i]], Grid{a, a}).first->second;
        if (!std::isfinite(area) || area == 0 || area * grid.area < 0)
            return false;
        grid.area += area;
        for (auto uv : {a, b, c}) {
            grid.low.x = std::min(grid.low.x, uv.x);
            grid.low.y = std::min(grid.low.y, uv.y);
            grid.high.x = std::max(grid.high.x, uv.x);
            grid.high.y = std::max(grid.high.y, uv.y);
        }
    }
    for (auto index : indices) {
        auto& grid = grids.at(parent[index]);
        const auto uv = vertices[index].texCoords;
        if ((uv.x == grid.low.x || uv.x == grid.high.x) &&
            (uv.y == grid.low.y || uv.y == grid.high.y))
            grid.corners[(uv.x == grid.high.x ? 1 : 0) + (uv.y == grid.high.y ? 2 : 0)] = index;
    }
    std::vector<Vertex3D> points;
    std::vector<uint32> faces;
    for (const auto& [id, grid] : grids) {
        const auto span = grid.high - grid.low;
        const double expected = 2 * span.x * span.y;
        if (!std::isfinite(expected) || std::abs(std::abs(grid.area) - expected) > 1e-5 * expected)
            return false;
        const auto base = static_cast<uint32>(points.size());
        for (auto index : grid.corners) {
            if (index == UINT32_MAX)
                return false;
            points.push_back(vertices[index]);
        }
        const auto u = base + (grid.area > 0 ? 1 : 2);
        const auto v = base + (grid.area > 0 ? 2 : 1);
        faces.insert(faces.end(), {base, u, base + 3, base, base + 3, v});
    }
    outputVertices.swap(points);
    outputIndices.swap(faces);
    return true;
}

bool BuildFoliageNeedles(std::span<const Vertex3D> vertices, std::span<const uint32> indices,
                         std::span<const uint8> rgba, uint32 width, uint32 height,
                         const FoliageNeedles& settings, std::vector<Vertex3D>& outputVertices,
                         std::vector<uint32>& outputIndices) {
    if (!width || !height || rgba.size() % 4 || rgba.size() / 4 != uint64(width) * height ||
        indices.empty() || indices.size() % 3 || !settings.samplesPerTriangle ||
        settings.samplesPerTriangle > 64 || !std::isfinite(settings.length) ||
        !(settings.width > 0 && settings.width < settings.length) ||
        std::ranges::any_of(indices, [&](uint32 i) {
            if (i >= vertices.size() || !ValidVertex(vertices[i]))
                return true;
            const auto uv = vertices[i].texCoords;
            return uv.x < 0 || uv.x > 1 || uv.y < 0 || uv.y > 1;
        }))
        return false;
    std::vector<Vertex3D> points;
    std::vector<uint32> faces;
    uint32 state = settings.seed;
    const auto sample = [&] {
        state = state * 1664525u + 1013904223u;
        return double(state >> 8) / 16777216.;
    };
    for (size_t i = 0; i < indices.size(); i += 3) {
        const auto& a = vertices[indices[i]];
        const auto& b = vertices[indices[i + 1]];
        const auto& c = vertices[indices[i + 2]];
        const auto ab = b.position - a.position;
        const auto ac = c.position - a.position;
        const auto cross = ab.Cross(ac);
        const double area = std::hypot(cross.x, cross.y, cross.z);
        const double span = std::hypot(ab.x, ab.y, ab.z);
        if (!std::isfinite(area) || !std::isfinite(span) || area <= 1e-20 || span <= 1e-12)
            return false;
        const auto face = cross * (1 / area);
        const auto tangent = ab * (1 / span);
        const auto bitangent = face.Cross(tangent);
        for (uint32 j = 0; j < settings.samplesPerTriangle; ++j) {
            double u = sample(), v = sample();
            if (u + v > 1) {
                u = 1 - u;
                v = 1 - v;
            }
            const double w = 1 - u - v;
            const Vec2 uv = a.texCoords * w + b.texCoords * u + c.texCoords * v;
            const auto x = uint32(std::min(uv.x * width, double(width - 1)));
            const auto y = uint32(std::min(uv.y * height, double(height - 1)));
            if (rgba[(size_t(y) * width + x) * 4 + 3] < settings.alphaCutoff)
                continue;
            if (points.size() > UINT32_MAX - 4)
                return false;
            const Vec3 origin = a.position + ab * u + ac * v;
            const double angle = sample() * (2 * std::numbers::pi);
            const Vec3 axis = tangent * std::cos(angle) + bitangent * std::sin(angle);
            const Vec3 side = face.Cross(axis);
            const Vec3 outward = sample() > .5 ? face : face * -1.;
            const Vec3 direction = (axis + outward * (.4 + sample())).Normalized();
            const auto length = settings.length * (.65 + sample() * .7);
            const auto radius = settings.width * .5;
            auto n = (a.normal * w + b.normal * u + c.normal * v).Normalized();
            if (n.Dot(n) < .5)
                n = face;
            const float wind = float(a.windWeight * w + b.windWeight * u + c.windWeight * v);
            const auto mix = [=](float first, float second, float third) {
                return float(first * w + second * u + third * v);
            };
            const Vec4 color{
                mix(a.color.x, b.color.x, c.color.x), mix(a.color.y, b.color.y, c.color.y),
                mix(a.color.z, b.color.z, c.color.z), mix(a.color.w, b.color.w, c.color.w)};
            const auto base = static_cast<uint32>(points.size());
            const Vec2 texel{(x + .5) / width, (y + .5) / height};
            points.push_back(
                {origin - side * radius, (n - side * .35).Normalized(), texel, color, wind});
            points.push_back({origin + outward * radius, n, texel, color, wind});
            points.push_back(
                {origin + side * radius, (n + side * .35).Normalized(), texel, color, wind});
            points.push_back({origin + direction * length, n, texel, color, wind});
            faces.insert(faces.end(), {base, base + 1, base + 3, base + 1, base + 2, base + 3});
        }
    }
    if (!std::ranges::all_of(points, ValidVertex))
        return false;
    outputVertices.swap(points);
    outputIndices.swap(faces);
    return true;
}

bool PrepareFoliageMesh(std::vector<Vertex3D>& vertices, std::vector<uint32>& indices, double sag) {
    if (!(sag >= 0 && sag <= .125) || indices.empty() || indices.size() % 3 ||
        vertices.size() > std::numeric_limits<uint32>::max())
        return false;
    std::vector<Vertex3D> compact;
    std::vector<uint32> remapped;
    remapped.reserve(indices.size());
    std::map<std::array<double, 13>, uint32> unique;
    for (const auto index : indices) {
        if (index >= vertices.size())
            return false;
        const auto& v = vertices[index];
        if (!ValidVertex(v))
            return false;
        const auto [it, inserted] =
            unique.try_emplace(VertexKey(v), static_cast<uint32>(compact.size()));
        if (inserted)
            compact.push_back(v);
        remapped.push_back(it->second);
    }
    if (sag > 0 && !BendCards(compact, remapped, sag))
        return false;
    vertices.swap(compact);
    indices.swap(remapped);
    return true;
}
} // namespace LuxEngine
