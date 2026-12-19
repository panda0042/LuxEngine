#include "RHI/RenderBackend.hpp"
#include <LuxEngine/Renderer/Water/SandGrainLayer.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace LuxEngine {
namespace {
uint32 Mix(uint32 x) {
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return x ^ (x >> 16);
}

void MakeTile(uint32 side, uint32 seed, std::vector<Vertex3D>& v, std::vector<uint32>& indices) {
    auto unit = [&]() { return double(Mix(++seed)) / 4294967296.; };
    const auto n = side * side / 2;
    v.clear();
    indices.clear();
    v.reserve(n * 5);
    indices.reserve(n * 12);
    for (uint32 z = 0; z < side; ++z) {
        for (uint32 x = 0; x < side - z; ++x) {
            if (x + z == side - 1 && (z & 1))
                continue;
            double u = (x + unit()) / side, w = (z + unit()) / side;
            if (u + w > 1) {
                u = 1 - u;
                w = 1 - w;
            }
            const double angle = 2 * std::numbers::pi * unit();
            const double radius = (.27 + .45 * unit()) / side;
            const double height = radius * (.39 + .44 * unit());
            const double brightness = .17 + .38 * unit();
            const double warmth = unit();
            const Vec4 tint{float(brightness * (1 + .28 * warmth)), float(brightness * .84),
                            float(brightness * (.73 - .25 * warmth)), 1};
            const auto base = uint32(v.size());
            v.push_back({{u, height, w}, {0, 1, 0}, {u, w}, tint});
            for (uint32 corner = 0; corner < 4; ++corner) {
                const double phase = angle + corner * std::numbers::pi / 2;
                const double dx = std::cos(phase), dz = std::sin(phase);
                const double extent = radius * (.85 + .37 * unit());
                const Vec3 normal{dx, .38 + .28 * unit(), dz};
                v.push_back({{u + dx * extent, -.18 * height, w + dz * extent},
                             normal.Normalized(),
                             {u, w},
                             tint});
                indices.insert(indices.end(),
                               {base, base + 1 + (corner + 1) % 4, base + 1 + corner});
            }
        }
    }
}
} // namespace

bool SandGrainLayer::Initialize(GpuDevice& gpu, uint32 grainsPerEdge, uint32 seed) {
    if (grainsPerEdge < 8 || grainsPerEdge > 192 || (grainsPerEdge & 1) || !gpu.IsReady())
        return false;
    std::array<Mesh3D, Variants> next;
    std::vector<Vertex3D> v;
    std::vector<uint32> indices;
    for (uint32 i = 0; i < Variants; ++i) {
        MakeTile(grainsPerEdge, Mix(seed + i), v, indices);
        if (!next[i].Upload(&gpu, v, indices))
            return false;
    }
    tiles_ = std::move(next);
    side_ = grainsPerEdge;
    return true;
}

uint32 SandGrainLayer::GrainsPerPatch() const {
    return side_ * side_ / 2;
}

std::optional<SandLayerStats> SandGrainLayer::Draw(Renderer3D::Context& renderer,
                                                   const PerspectiveCamera& camera, uint32 height,
                                                   std::span<const SandPatch> patches,
                                                   bool fullDensity) {
    if (!side_ || !tiles_[0].IsValid() || !height || patches.size() > 65536)
        return std::nullopt;
    for (auto& group : groups_)
        group.clear();
    SandLayerStats result;
    const auto eye = camera.GetPosition();
    const auto relativeClip =
        camera.GetProjectionMatrix() * camera.GetViewMatrix() * Mat4::Translate(eye);
    for (const auto& p : patches) {
        const auto normal = p.along.Cross(p.across);
        const double area = std::sqrt(normal.Dot(normal));
        if (!(area > 1.e-12 && area < 1.e8 && p.moisture >= 0 && p.moisture <= 1) ||
            !std::isfinite(p.origin.x) || !std::isfinite(p.origin.y) || !std::isfinite(p.origin.z))
            return std::nullopt;
        const double width = std::sqrt(area);
        const auto center = p.origin + (p.across + p.along) * (1. / 3.);
        const auto lod = SelectMeshLod(camera, center, width / side_, height, {});
        if (!lod)
            return std::nullopt;
        if (!fullDensity && lod->projectedPixels < .68) {
            ++result.subpixel;
            continue;
        }
        const auto up = normal * (1 / width);
        const double f = fullDensity ? 1. : std::clamp((lod->projectedPixels - .68) / .78, 0., 1.);
        const auto origin = p.origin - up * ((1 - f * f * (3 - 2 * f)) * .63 / side_);
        Mat4 transform = Mat4::Translate(origin);
        auto& m = transform.elements;
        m[0] = p.across.x;
        m[1] = p.across.y;
        m[2] = p.across.z;
        m[4] = up.x;
        m[5] = up.y;
        m[6] = up.z;
        m[8] = p.along.x;
        m[9] = p.along.y;
        m[10] = p.along.z;
        const double margin = 1. / side_;
        const auto local = Mat4::Translate(eye * -1) * transform;
        if (Rhi::OutsideClipVolume(relativeClip * local, {-margin, -margin, -margin},
                                   {1 + margin, margin, 1 + margin})) {
            ++result.clipped;
            continue;
        }
        const float shade = (1.f - .45f * p.moisture);
        groups_[Mix(p.seed) % Variants].push_back({transform, {shade, shade, shade, 1}});
    }
    Material3D mat;
    mat.alphaMode = MaterialAlphaMode::Opaque;
    mat.doubleSided = false;
    mat.roughness = .78f;
    mat.gpuInstancing = true;
    mat.specularAntialiasing = true;
    const auto before = renderer.GetStats();
    for (uint32 i = 0; i < Variants; ++i) {
        for (const auto& instance : groups_[i]) {
            mat.albedoColor = instance.tint;
            renderer.DrawMeshWithTextures(tiles_[i], instance.transform, mat,
                                          {.granularSurface = true});
            ++result.patches;
        }
    }
    const auto after = renderer.GetStats();
    if (after.droppedDraws != before.droppedDraws ||
        after.meshCount != before.meshCount + result.patches)
        return std::nullopt;
    result.grains = uint64(result.patches) * GrainsPerPatch();
    return result;
}
} // namespace LuxEngine
