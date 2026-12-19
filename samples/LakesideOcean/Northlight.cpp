#include "Northlight.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace Northlight {
namespace {
using namespace LuxEngine;

constexpr double Pi = std::numbers::pi;
constexpr double Tau = 2 * Pi;

double Smooth(double first, double last, double value) {
    const double t = std::clamp((value - first) / (last - first), 0., 1.);
    return t * t * (3 - 2 * t);
}

double Hash(uint32 value) {
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value * (1.0 / 4294967295.0);
}

Vec4 Color(Vec3 value) {
    return {static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z),
            1};
}

struct Geometry {
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;

    void Upload(GpuDevice& device, Mesh3D& mesh, const char* error) const {
        if (!mesh.Upload(&device, vertices, indices))
            throw std::runtime_error(error);
    }
};

std::filesystem::path AssetDirectory() {
    const char* base = SDL_GetBasePath();
    if (!base)
        return {};
    return std::filesystem::path(reinterpret_cast<const char8_t*>(base)) / "assets";
}

std::string Utf8Path(const std::filesystem::path& path) {
    const auto encoded = path.u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

bool LoadSurfaceMaterial(const std::filesystem::path& directory, const char* normal,
                         const char* roughness, Material3D& material) {
    const std::array paths{directory / "albedo.jpg", directory / normal, directory / roughness};
    for (const auto& path : paths) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error) ||
            !std::ifstream(path, std::ios::binary))
            return false;
    }
    material.baseColorTexture = Utf8Path(paths[0]);
    material.normalTexture = Utf8Path(paths[1]);
    material.roughnessTexture = Utf8Path(paths[2]);
    return true;
}

Vec2 PhotographicSandUv(double x, double z) {
    constexpr double tile = 2.6;
    const double across = (.8 * x + .6 * z) / tile;
    const double along = (-.6 * x + .8 * z) / tile;
    const double u = across + .36 * std::sin(.85 * along + 1.9) + .24 * std::sin(1.18 * along + .4);
    const double v = along + .42 * std::sin(.73 * u + .4) + .19 * std::sin(1.43 * u + 1.7);
    return {u + .17, v};
}

Geometry Strand() {
    Geometry out;
    constexpr uint32 width = 149, rows = 317;
    for (uint32 row = 0; row < rows; ++row) {
        const double z = -159 + row * .82;
        for (uint32 i = 0; i < width; ++i) {
            const double u = (double(i) - 60) / 88;
            const double d = 164 * u * std::abs(u) + 4 * u;
            const double x = Shoreline(z) + d;
            const double y = Bed(x, z);
            const auto n =
                Vec3{Bed(x - .04, z) - Bed(x + .04, z), .08, Bed(x, z - .04) - Bed(x, z + .04)}
                    .Normalized();
            const double reef = Smooth(3, 15, d) * (.5 + .23 * std::sin(.5 * x + .31 * z) +
                                                    .24 * std::cos(.77 * x - .53 * z));
            const double wet = Smooth(-4, -.1, d) * (1 - Smooth(.2, 4, d));
            const double grass = Smooth(6, 19, -d) * (.84 + .16 * std::sin(x * .42 + z * .27));
            const Vec3 tint = Vec3{.51, .56, .61} * ((1 - .55 * wet) * (1 - grass)) +
                              Vec3{.21, .42, .14} * grass +
                              Vec3{.36, .55, .51} * (Smooth(.5, 4, d) - reef);
            out.vertices.push_back({{x, y, z}, n, PhotographicSandUv(x, z), Color(tint)});
            if (i + 1 < width && row + 1 < rows) {
                const auto a = row * width + i, b = a + width;
                out.indices.insert(out.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
    }
    return out;
}

void Face(Geometry& mesh, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 color) {
    const auto base = static_cast<uint32>(mesh.vertices.size());
    const Vec3 n = (b - a).Cross(c - a).Normalized();
    for (auto p : {a, b, c, d})
        mesh.vertices.push_back({p, n, {p.x + p.z, p.y}, Color(color)});
    mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

// Each pillar has a fractured crown, a tidal stain and a wider submerged foot.
void Column(Geometry& mesh, Vec3 top, double radius, double bottom, uint32 seed) {
    constexpr uint32 sides = 7;
    const double tilt = .16 * Hash(seed + 107);
    const auto point = [&](uint32 i, double t, double scale) {
        i %= sides;
        const double angle = Tau * (double(i) / sides + .12 * Hash(seed + 4));
        const double r = radius * scale * (.79 + .38 * Hash(seed + 11 * i));
        const double cut = radius * (.31 * std::sin(angle + seed) - .14 * Hash(seed + i));
        return Vec3{top.x + r * std::cos(angle) + (top.y - bottom) * tilt * (1 - t),
                    std::lerp(bottom, top.y + cut, t), top.z + r * std::sin(angle)};
    };
    const double v = .21 + .27 * Hash(seed + 432);
    const Vec3 stone{v * .82, v, v * 1.12};
    const Vec3 crown = top.y > 3 ? Vec3{.55, .62, .29} : stone * 1.3;
    for (uint32 i = 0; i < sides; ++i) {
        const auto a = point(i, 0, 1.42), b = point(i + 1, 0, 1.42);
        const auto c = point(i, .89, 1), d = point(i + 1, .89, 1);
        const auto e = point(i, 1, .78), f = point(i + 1, 1, .78);
        Face(mesh, a, c, d, b, stone * (.71 + .29 * Hash(i + seed)));
        Face(mesh, c, e, f, d, stone);
        const auto k = static_cast<uint32>(mesh.vertices.size());
        const auto n = (f - top).Cross(e - top).Normalized();
        for (auto p : {top, f, e})
            mesh.vertices.push_back({p, n, {p.x, p.z}, Color(crown)});
        mesh.indices.insert(mesh.indices.end(), {k, k + 1, k + 2});
    }
}

Geometry Skerries() {
    Geometry out;
    uint32 seed = 2049;
    const auto ridge = [&](double x, double z, double rx, double rz, double h, double spacing) {
        for (int j = -int(rz / spacing); j <= int(rz / spacing); ++j) {
            for (int i = -int(rx / spacing); i <= int(rx / spacing); ++i) {
                seed += 149;
                const double dx = (i + .6 * Hash(seed) - .3) * spacing;
                const double dz = (j + .6 * Hash(seed + 3) - .3) * spacing;
                const double r = std::hypot(dx / rx, dz / rz);
                if (r > .92 + .17 * Hash(seed + 7))
                    continue;
                const double height =
                    h * (1 - Smooth(.22, 1.16, r)) * (.74 + .34 * Hash(seed + 11));
                Column(out, {x + dx, height, z + dz}, spacing * (.79 + .34 * Hash(seed + 9)), -2.3,
                       seed);
            }
        }
    };
    ridge(-12, -56, 22, 14, 7.2, 1.53);
    ridge(6, -51, 6, 6, 3.6, 1.13);
    ridge(-13.8, -18, 8.8, 9, 3.45, 1.06);
    ridge(-11.3, 3.2, 3.5, 2.1, .9, .56);
    ridge(24, -73, 5, 6, 5.8, 1.4);
    ridge(30, -74, 3.1, 4, 2.7, .85);
    const auto island = [&](double x, double z, double width, double length, double height) {
        constexpr int n = 64;
        const auto first = static_cast<uint32>(out.vertices.size());
        const auto sample = [&](double u, double v) {
            const double noise = .105 * std::cos(11 * u + 3 * v) + .08 * std::sin(16 * v - 8 * u) +
                                 .054 * std::cos(31 * u + v) + .035 * std::sin(68 * u + 11 * v);
            return height * (.84 - u * u - v * v + noise + .16 * std::sin(6 * u + x)) *
                       (1 - Smooth(.85, 1., std::max(std::abs(u), std::abs(v)))) -
                   1.;
        };
        for (uint32 j = 0; j <= n; ++j) {
            for (uint32 i = 0; i <= n; ++i) {
                const double u = i * 2. / n - 1, v = j * 2. / n - 1;
                const double y = sample(u, v);
                const auto normal = Vec3{(sample(u - .01, v) - sample(u + .01, v)) / width, .02,
                                         (sample(u, v - .01) - sample(u, v + .01)) / length}
                                        .Normalized();
                const auto color =
                    Vec3{.30, .41, .51} + Vec3{.08, .25, -.15} * Smooth(.45, .85, normal.y);
                out.vertices.push_back(
                    {{x + u * width, y, z + v * length}, normal, {u, v}, Color(color)});
                if (i < n && j < n) {
                    const auto a = first + j * (n + 1) + i, b = a + n + 1;
                    out.indices.insert(out.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
                }
            }
        }
    };
    island(78, -205, 43, 27, 11);
    island(147, -286, 78, 48, 16);
    island(-98, -172, 126, 57, 24);
    island(-113, -42, 71, 124, 25);
    island(-21, -86, 21, 32, 8);
    for (uint32 i = 0; i < 420; ++i) {
        seed += 149;
        const double z = -45 + 77 * Hash(seed);
        const double x = Shoreline(z) - 6 * Hash(seed + 1) + .9;
        const double size = .05 + .38 * std::pow(Hash(seed + 7), 4);
        const double base = Bed(x, z);
        Column(out, {x, base + .49 * size, z}, size, base - .7 * size, seed);
    }
    for (auto& vertex : out.vertices) {
        const float wet = float(.43 + .57 * Smooth(.18, 1.5, vertex.position.y));
        vertex.color.x *= wet;
        vertex.color.y *= wet;
        vertex.color.z *= wet;
    }
    return out;
}

constexpr Vec3 Iron{.026, .036, .047}, Chalk{.93, .87, .72}, Red{.81, .038, .012};

void Frustum(Geometry& out, Vec3 p, double bottom, double top, double r, double s, Vec3 color,
             uint32 sides = 36) {
    for (uint32 i = 0; i < sides; ++i) {
        const auto at = [&](uint32 j, double y, double radius) {
            const double a = j * Tau / sides;
            return p + Vec3{radius * std::cos(a), y, radius * std::sin(a)};
        };
        Face(out, at(i, bottom, r), at(i, top, s), at(i + 1, top, s), at(i + 1, bottom, r), color);
    }
}

void Block(Geometry& out, Vec3 center, Vec3 size, Vec3 color) {
    const Vec3 x{size.x * .5, 0, 0}, y{0, size.y * .5, 0}, z{0, 0, size.z * .5};
    const auto wall = [&](Vec3 n, Vec3 u, Vec3 v) {
        const auto p = center + n;
        Face(out, p - u - v, p + u - v, p + u + v, p - u + v, color);
    };
    wall(z, x, y);
    wall(z * -1., y, x);
    wall(x, y, z);
    wall(x * -1., z, y);
    wall(y, z, x);
    wall(y * -1., x, z);
}

void Station(Geometry& out, Geometry& glass) {
    Frustum(out, Tower, -4, .65, 3.45, 3.1, {.24, .23, .21});
    Frustum(out, Tower, .65, .68, 3.1, 2.1, Iron);
    Frustum(out, Tower, .68, 1.45, 2.1, 2, Iron);
    Frustum(out, Tower, 1.45, 5.6, 2, 1.74, Chalk);
    Frustum(out, Tower, 5.6, 7.65, 1.74, 1.61, Red);
    Frustum(out, Tower, 7.65, 10.35, 1.61, 1.44, Chalk);
    Frustum(out, Tower, 10.35, 10.85, 1.44, 2.09, Iron);
    Frustum(out, Tower, 10.85, 11.05, 2.09, 2.09, Iron);
    Frustum(out, Tower, 11.05, 11.08, 2.09, 1.28, Iron);
    Frustum(out, Tower, 11.08, 11.59, 1.28, 1.28, Red);
    Frustum(glass, Tower, 11.59, 13.13, 1.12, 1.12, Chalk);
    Frustum(out, Tower, 13.13, 13.36, 1.52, 1.52, Iron);
    Frustum(out, Tower, 13.36, 14.26, 1.52, .15, Red);
    Frustum(out, Tower, 14.26, 15.55, .11, .023, Iron, 8);
    for (double h : {11.46, 11.96})
        Frustum(out, Tower, h, h + .055, 2.04, 2.04, Iron);
    for (int i = 0; i < 16; ++i) {
        const Vec3 dir{std::cos(i * Tau / 16), 0, std::sin(i * Tau / 16)};
        Frustum(out, Tower + dir * 2.03, 11, 12, .034, .034, Iron, 5);
        if (i % 2 == 0)
            Frustum(out, Tower + dir * 1.14, 11.47, 13.2, .075, .075, Iron, 6);
    }
    for (int i = 0; i < 4; ++i)
        Block(out, Tower + Vec3{0, 2.42 + i * 2.22, 1.93 - i * .14}, {.44, .91, .19}, Iron);
    for (auto offset : {Vec3{-6.2, -.3, .4}, Vec3{-11.4, -.5, -3.6}}) {
        const Vec3 p = Tower + offset;
        Block(out, p, {4.58, 5.6, 3.4}, Chalk);
        Block(out, p + Vec3{1.42, 3.8, -.6}, {.48, 2.1, .51}, Iron);
        for (double x : {-1.45, 0., 1.45})
            Block(out, p + Vec3{x, 1.74, 1.7}, {.63, 1.24, .12}, Iron);
        for (double sign : {-1., 1.}) {
            const Vec3 u{2.6, 0, 0}, ridge = p + Vec3{0, 4.04, 0};
            const Vec3 edge = p + Vec3{0, 2.66, 2 * sign};
            Face(out, ridge - u, ridge + u, edge + u, edge - u, Red * .68);
            const auto side = p + Vec3{2.29 * sign, 2.8, 0};
            Face(out, side - Vec3{0, 0, 1.7}, side + Vec3{0, 0, 1.7}, side + Vec3{0, 1.24, .01},
                 side + Vec3{0, 1.24, -.01}, Chalk);
        }
    }
}
} // namespace

double Shoreline(double z) {
    const double cape = (z + 55) / 11;
    return -8.4 + 1.6 * std::sin(.079 * z + .75) + 7.4 * std::exp(-cape * cape);
}

double Bed(double x, double z) {
    const double d = x - Shoreline(z);
    if (d > 0)
        return SeaLevel - std::min(14., d * (.077 + .0016 * d)) +
               .21 * std::sin(.19 * z - .18 * d) * Smooth(4., 14., d);
    const double dune = 1.35 + .83 * std::cos(.11 * z) + .28 * std::sin(.63 * x + .24 * z);
    const double hill =
        5.1 + 3.2 * std::sin(.115 * z + .07 * x) + 1.6 * std::cos(.21 * x - .13 * z);
    const double edge = Smooth(55, 78, -d) + Smooth(120, 158, -z) + Smooth(58, 98, z);
    return SeaLevel - .097 * d + Smooth(2, 20, -d) * dune + Smooth(12, 48, -d) * hill - 25 * edge;
}

PointLight Beacon(double time) {
    const double sweep = std::pow(.5 + .5 * std::cos(time * Tau / 5.5), 20);
    return {Tower + Vec3{0, 12.3, 0}, {1., .53, .18}, float(8 + 57 * sweep), 6.f};
}

void Cape::Upload(GpuDevice& gpu) {
    sand_ = {};
    stone_ = {};
    const auto assets = AssetDirectory();
    if (!LoadSurfaceMaterial(assets / "TropicalCoast" / "BeachSand", "normal.jpg", "roughness.jpg",
                             sand_) ||
        !LoadSurfaceMaterial(assets / "TropicalRock", "normal.png", "roughness.png", stone_))
        throw std::runtime_error("Northlight coast: missing sand or basalt maps");
    sand_.roughness = .8f;
    sand_.normalScale = .76f;
    stone_.triplanarScale = .39f;
    stone_.normalScale = .96f;
    stone_.roughness = .85f;
    sand_.alphaMode = stone_.alphaMode = MaterialAlphaMode::Opaque;
    sand_.specularAntialiasing = stone_.specularAntialiasing = true;
    Strand().Upload(gpu, strand_, "Northlight strand upload failed");
    Skerries().Upload(gpu, basalt_, "Northlight basalt upload failed");
    Geometry hull, lamp;
    const Vec3 enamel{.98, .34, .041};
    Frustum(hull, {}, -.23, -.11, .047, .2, Iron, 12);
    Frustum(hull, {}, -.11, .05, .2, .21, enamel, 12);
    Frustum(hull, {}, .05, .095, .21, .21, Chalk, 12);
    Frustum(hull, {}, .095, .16, .21, .14, enamel, 12);
    Frustum(hull, {}, .16, .17, .14, .001, Iron, 12);
    for (int i = 0; i < 3; ++i) {
        const Vec3 arm{std::cos(i * Tau / 3), 0, std::sin(i * Tau / 3)};
        Frustum(hull, arm * .06, .16, .41, .014, .01, Chalk, 6);
    }
    Frustum(hull, {}, .40, .43, .084, .09, Iron, 12);
    Frustum(lamp, {}, .43, .51, .062, .062, Chalk, 12);
    Frustum(hull, {}, .51, .56, .086, .001, Iron, 12);
    hull.Upload(gpu, buoy_, "Northlight marker upload failed");
    lamp.Upload(gpu, lens_, "Northlight signal upload failed");
    Geometry station, lens, bird;
    Station(station, lens);
    station.Upload(gpu, buildings_, "Northlight station upload failed");
    lens.Upload(gpu, lantern_, "Northlight lantern upload failed");
    for (double s : {-1., 1.}) {
        Face(bird, {0, 0, -.11}, {.37 * s, .13, -.09}, {.37 * s, .13, .065}, {0, 0, .14}, Chalk);
        Face(bird, {.37 * s, .13, -.09}, {.83 * s, -.012, .12}, {.78 * s, -.01, .145},
             {.37 * s, .13, .065}, Iron);
    }
    bird.Upload(gpu, gull_, "Northlight gull upload failed");
}

void Cape::Draw(Renderer3D::Context& renderer, double time) const {
    const auto model = Mat4::Identity();
    renderer.DrawMesh(strand_, model, sand_);
    renderer.DrawMesh(basalt_, model, stone_);
    Material3D paint;
    paint.alphaMode = MaterialAlphaMode::Opaque;
    paint.doubleSided = true;
    paint.roughness = .72f;
    renderer.DrawMesh(buildings_, model, paint);
    auto light = paint;
    const auto beacon = Beacon(time);
    light.emissive = beacon.color * (.52 * beacon.intensity);
    renderer.DrawMesh(lantern_, model, light);
    for (int i = 0; i < 7; ++i) {
        const double a = time * (.145 + .006 * i) - .7 + .29 * i;
        const Vec3 p{16 + 15 * std::sin(a), 11 + 2.3 * std::sin(2 * a + i * 5.),
                     -60 + 15 * std::cos(a)};
        renderer.DrawMesh(gull_,
                          Mat4::Translate(p) * Mat4::RotateY(a - Pi / 2) *
                              Mat4::RotateZ(.27 * std::cos(3 * a + i)),
                          paint);
    }
}

void Cape::DrawBuoy(Renderer3D::Context& renderer, Vec3 position, Vec3 normal, Vec3 signal) const {
    const auto pose = Mat4::Translate(position) * Mat4::RotateX(std::atan2(normal.z, normal.y)) *
                      Mat4::RotateZ(-std::atan2(normal.x, std::hypot(normal.y, normal.z)));
    Material3D hull;
    hull.roughness = .31f;
    hull.metallic = .21f;
    hull.alphaMode = MaterialAlphaMode::Opaque;
    renderer.DrawMesh(buoy_, pose, hull);
    Material3D glass;
    glass.emissive = signal * 5.5;
    renderer.DrawMesh(lens_, pose, glass);
}

void Cape::Release() {
    for (auto* mesh : {&strand_, &basalt_, &buildings_, &lantern_, &gull_, &buoy_, &lens_})
        mesh->Release();
}
} // namespace Northlight
