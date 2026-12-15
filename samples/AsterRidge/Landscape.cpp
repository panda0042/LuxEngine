#include "Landscape.hpp"
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Renderer/Renderer3D/Foliage.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace AsterRidge {
using namespace LuxEngine;

namespace {
constexpr double Tau = 2 * std::numbers::pi;

double Smooth(double a, double b, double value) {
    const auto t = std::clamp((value - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

uint32 Hash(uint32 x, uint32 z) {
    auto bits = x * 0x9e3779b9u ^ z * 0x85ebca6bu;
    bits ^= bits >> 16;
    bits *= 0x7feb352du;
    bits ^= bits >> 15;
    bits *= 0x846ca68bu;
    return bits ^ (bits >> 16);
}

double Random(uint32 x, uint32 z) {
    return (Hash(x, z) >> 8) / 16777216.0;
}

double Noise(double x, double z) {
    const auto ix = static_cast<int>(std::floor(x));
    const auto iz = static_cast<int>(std::floor(z));
    const auto f = Smooth(0, 1, x - ix);
    const auto g = Smooth(0, 1, z - iz);
    const auto sample = [](int a, int b) { return Random(uint32(a), uint32(b)); };
    return std::lerp(std::lerp(sample(ix, iz), sample(ix + 1, iz), f),
                     std::lerp(sample(ix, iz + 1), sample(ix + 1, iz + 1), f), g);
}

double Detail(double x, double z) {
    return Noise(x / 70, z / 70) * .55 + Noise(x / 24, z / 24) * .30 + Noise(x / 7, z / 7) * .15;
}

struct Peak {
    double x, z, height, xWidth, zWidth;
};

constexpr std::array Peaks{Peak{-1020, -1170, 690, 510, 520},  Peak{-605, -1280, 955, 510, 555},
                           Peak{-225, -1650, 1220, 550, 595},  Peak{125, -1475, 1080, 470, 470},
                           Peak{510, -1620, 1300, 540, 570},   Peak{885, -1370, 1010, 550, 540},
                           Peak{1230, -960, 840, 530, 590},    Peak{-920, -530, 465, 530, 480},
                           Peak{650, -655, 560, 510, 520},     Peak{-508, -480, 375, 355, 480},
                           Peak{-390, -60, 188, 315, 445},     Peak{280, -395, 260, 280, 455},
                           Peak{-1510, -1810, 1030, 650, 670}, Peak{1500, -1930, 1140, 630, 650}};

Vec4 Tint(Vec3 color, double shade = 1) {
    return {float(color.x * shade), float(color.y * shade), float(color.z * shade), 1};
}

Vec3 Blend(Vec3 a, Vec3 b, double t) {
    return a * (1 - t) + b * t;
}

struct Geometry {
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;
    bool woodGrain = false;

    void Face(Vec3 a, Vec3 b, Vec3 c, Vec4 color, float wind = 0) {
        const auto i = static_cast<uint32>(vertices.size());
        const auto normal = (b - a).Cross(c - a).Normalized();
        vertices.insert(vertices.end(), {{a, normal, {0, 0}, color, wind},
                                         {b, normal, {1, 0}, color, wind},
                                         {c, normal, {0, 1}, color, wind}});
        indices.insert(indices.end(), {i, i + 1, i + 2});
    }

    void Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 color) {
        const auto i = static_cast<uint32>(vertices.size());
        const auto normal = (b - a).Cross(c - a).Normalized();
        vertices.insert(vertices.end(), {{a, normal, {0, 0}, color},
                                         {b, normal, {1, 0}, color},
                                         {c, normal, {1, 1}, color},
                                         {d, normal, {0, 1}, color}});
        if (woodGrain) {
            const auto ab = b - a, ad = d - a;
            const double width = std::sqrt(ab.Dot(ab)), height = std::sqrt(ad.Dot(ad));
            const auto start = Vec2{Random(i, 17), Random(i, 19)};
            const auto along = width > height ? Vec2{width / 3.5, 0} : Vec2{0, width / 1.3};
            const auto across = width > height ? Vec2{0, height / 1.3} : Vec2{height / 3.5, 0};
            vertices[i].texCoords = start;
            vertices[i + 1].texCoords = start + along;
            vertices[i + 2].texCoords = start + along + across;
            vertices[i + 3].texCoords = start + across;
        }
        indices.insert(indices.end(), {i, i + 1, i + 2, i, i + 2, i + 3});
    }

    void Box(Vec3 center, Vec3 size, Vec4 color) {
        const auto low = center - size * .5;
        const auto high = center + size * .5;
        const std::array<Vec3, 8> p{{{low.x, low.y, low.z},
                                     {high.x, low.y, low.z},
                                     {high.x, low.y, high.z},
                                     {low.x, low.y, high.z},
                                     {low.x, high.y, low.z},
                                     {high.x, high.y, low.z},
                                     {high.x, high.y, high.z},
                                     {low.x, high.y, high.z}}};
        Quad(p[0], p[1], p[2], p[3], color);
        Quad(p[7], p[6], p[5], p[4], color);
        Quad(p[1], p[0], p[4], p[5], color);
        Quad(p[2], p[1], p[5], p[6], color);
        Quad(p[3], p[2], p[6], p[7], color);
        Quad(p[0], p[3], p[7], p[4], color);
    }

    void Upload(Mesh3D& mesh, GpuDevice& device) const {
        if (!mesh.Upload(&device, vertices, indices))
            throw std::runtime_error("아스테르 능선 메시를 업로드하지 못했습니다.");
    }
};

constexpr Vec3 TarnCenter{-127, 43, 97};
constexpr Vec2 TarnRadius{147, 104};

double TarnDistance(double x, double z) {
    return std::hypot((x - TarnCenter.x) / TarnRadius.x, (z - TarnCenter.z) / TarnRadius.y) +
           (Noise(x / 34, z / 32) - .5) * .18;
}

struct Iceberg {
    Vec2 position;
    Vec2 radii;
    double height, rotation;
    uint32 seed;
};

void AddIceberg(Geometry& ice, Geometry& snow, const Iceberg& berg) {
    const int steps = berg.height > 8 ? 64 : (berg.height > 2 ? 28 : 8);
    const int layers = berg.height > 8 ? 52 : (berg.height > 2 ? 16 : 4);
    const auto center = Vec3{berg.position.x, TarnCenter.y, berg.position.y};
    const double cosine = std::cos(berg.rotation), sine = std::sin(berg.rotation);
    const double phase = berg.seed * .071;
    const auto surface = [&](double x, double z, double t) {
        const double fracture = x + .26 * z + phase;
        const double drift = Noise(x * 2.1 + phase, z * 1.9);
        const double fissure = std::abs(Noise(fracture * 3.4, z * 1.2 + phase) - .5);
        const double seam = 1 - Smooth(.002, .086, fissure);
        const double edge = std::pow(std::max(std::abs(x), std::abs(z)), 8);
        const double heave = std::sin(phase * 3) * x * .24 - .19 * z;
        const double crest = .93 + heave + .24 * (drift - .5) - .085 * edge -
                             .041 * seam + .049 * Noise(x * 9 + phase, z * 7);
        const double r = std::max({std::abs(x), std::abs(z), .00001});
        const double bx = x / r, bz = z / r;
        const double fluting = Noise(bx * 13 + phase + t * 2.8, bz * 13 - t * 2.5);
        const double grain = Noise(bx * 23 + t * 5.1, bz * 28 + phase + t * 3.3);
        const double overhang = .018 * std::sin(t * 14 + drift * 3.4) -
                                .13 * (1 - Smooth(.02, .21, t));
        const double corner = berg.height < 1. ? .30 : .17;
        const double width = 1 + r * (-corner * bx * bx * bz * bz +
                                      .21 * (Noise(bx * 2.1 + phase, bz * 1.9) - .5) +
                                      .075 * (fluting - .5) + .049 * (grain - .5)) +
                             overhang - .10 * t;
        const double u = berg.radii.x * (x * width + .14 * t * std::cos(phase));
        const double v = berg.radii.y * (z * width - .14 * t);
        const double height = std::lerp(-std::min(1.6, berg.height), crest * berg.height, t);
        return center + Vec3{u * cosine - v * sine, height, v * cosine + u * sine};
    };
    const auto patch = [&](Geometry& mesh, int rows, auto sample, bool snowCap) {
        const auto first = static_cast<uint32>(mesh.vertices.size());
        const uint32 stride = steps + 1;
        for (int row = 0; row <= rows; ++row) {
            for (int column = 0; column <= steps; ++column) {
                const double t = double(row) / rows;
                const auto p = sample(2. * column / steps - 1, t);
                const double strata = p.y + .21 * p.x + .12 * p.z + Noise(p.x / 7, p.z / 6);
                const double vein = std::pow(.5 + .5 * std::sin(strata * 3.4), 8);
                const double dust = Noise(p.x + .16 * p.y, p.z + .91 * p.y);
                const double frost = Smooth(.06, .98, t + .31 * (dust - .5));
                auto color = Blend({.016, .16, .27}, {.45, .78, .92}, frost);
                color = Blend(color, {.86, .96, 1.}, vein * (.14 + .38 * dust));
                if (snowCap)
                    color = Blend({.66, .83, .94}, {.99, .99, 1.}, dust);
                mesh.vertices.push_back({p, {}, {p.x, p.z}, Tint(color)});
                if (row && column) {
                    const auto i = static_cast<uint32>(mesh.vertices.size() - 1);
                    mesh.indices.insert(mesh.indices.end(), {i - stride - 1, i - 1, i - stride,
                                                             i - stride, i - 1, i});
                }
            }
        }
        for (int row = 0; row <= rows; ++row) {
            for (int col = 0; col <= steps; ++col) {
                const auto i = first + row * stride + col;
                const auto& v = mesh.vertices;
                const auto dx = v[i + (col < steps)].position - v[i - (col > 0)].position;
                const auto dy = v[i + (row < rows ? stride : 0)].position -
                                v[i - (row > 0 ? stride : 0)].position;
                mesh.vertices[i].normal = dy.Cross(dx).Normalized();
            }
        }
    };
    patch(ice, layers, [&](double u, double t) { return surface(1, u, t); }, false);
    patch(ice, layers, [&](double u, double t) { return surface(-u, 1, t); }, false);
    patch(ice, layers, [&](double u, double t) { return surface(-1, -u, t); }, false);
    patch(ice, layers, [&](double u, double t) { return surface(u, -1, t); }, false);
    patch(snow, steps, [&](double u, double t) { return surface(u, 2 * t - 1, 1); }, true);
}

Vec2 RoadCenter(double t) {
    return {115 - 165 * std::pow(std::max(0., 1 - t), 2.1) + 9 * std::sin(t * Tau),
            185 - t * 274};
}

double RoadDistance(double x, double z) {
    const auto t = std::clamp((185 - z) / 274, 0., 1.);
    const auto center = RoadCenter(t);
    const auto slope = (346.5 * std::pow(1 - t, 1.1) + 9 * Tau * std::cos(t * Tau)) / 274;
    return std::hypot(x - center.x, z - center.y) / std::sqrt(1 + slope * slope);
}

void AddBoulder(Geometry& result, Vec3 center, double radius, uint32 seed) {
    const uint32 sides = radius > 1 ? 21 : 9;
    const uint32 rings = radius > 1 ? 9 : 5;
    const double skew = .54 + .68 * Random(seed, 333);
    const double rise = .33 + .52 * Random(seed, 334);
    const double rotation = Tau * Random(seed, 335);
    const auto first = static_cast<uint32>(result.vertices.size());
    const auto surface = [&](double azimuth, double latitude) {
        const auto x = std::cos(azimuth) * std::cos(latitude);
        const auto z = std::sin(azimuth) * std::cos(latitude);
        const auto y = std::sin(latitude);
        const auto noise = Noise(x * 2 + y + seed, z * 2.8 + y * .84) - .5;
        const auto ledge = std::clamp(y * 1.15 + x * .29, -.67, .85);
        const auto length = radius * (1 + .46 * noise);
        return center + Vec3{x, (ledge + noise * .27) * rise, z * skew} * length;
    };
    const auto tone = Blend({.39, .49, .55}, {.93, .86, .72}, Random(seed, 336));
    for (uint32 row = 0; row <= rings; ++row) {
        const auto latitude = std::lerp(-1.45, 1.49, double(row) / rings);
        for (uint32 column = 0; column < sides; ++column) {
            const auto angle = Tau * column / sides + rotation;
            const auto position = surface(angle, latitude);
            const auto tangent = surface(angle + .04, latitude) - surface(angle - .04, latitude);
            const auto up = surface(angle, latitude + .04) - surface(angle, latitude - .04);
            const auto normal = up.Cross(tangent).Normalized();
            const double light = .44 + .56 * Smooth(-.15, .48, (position.y - center.y) / radius);
            result.vertices.push_back({position, normal, {}, Tint(tone, light)});
            if (row) {
                const auto i = first + row * sides + column;
                const auto j = first + row * sides + (column + 1) % sides;
                result.indices.insert(result.indices.end(), {i - sides, i, j - sides, j - sides, i, j});
            }
        }
    }
    for (uint32 i = 1; i + 1 < sides; ++i) {
        const auto cap = first + rings * sides;
        result.indices.insert(result.indices.end(), {cap, cap + i + 1, cap + i,
                                                     first, first + i, first + i + 1});
    }
}

Geometry Moraine() {
    Geometry result;
    for (uint32 i = 0; i < 1100; ++i) {
        const auto angle = Tau * Random(i, 330);
        const auto norm = .93 + .53 * Random(i, 331);
        const auto x = TarnCenter.x + std::cos(angle) * TarnRadius.x * norm;
        const auto z = TarnCenter.z + std::sin(angle) * TarnRadius.y * norm;
        const auto height = GroundHeight(x, z, true);
        if (height < TarnCenter.y - 1.5 || height > TarnCenter.y + 25)
            continue;
        const double radius = .23 + 4.9 * std::pow(Random(i, 332), 5);
        if (RoadDistance(x, z) < 5 + 1.5 * radius)
            continue;
        AddBoulder(result, {x, height, z}, radius, i);
        for (uint32 j = 0; j < 5 && radius > 1.6; ++j) {
            const auto a = Tau * Random(i, 380 + j);
            const auto distance = radius * (1.15 + .64 * Random(i, 390 + j));
            const auto px = x + distance * std::cos(a), pz = z + distance * std::sin(a);
            if (RoadDistance(px, pz) > 6)
                AddBoulder(result, {px, GroundHeight(px, pz, true), pz},
                           radius * (.08 + .22 * Random(i, 400 + j)), 1110 + i * 5 + j);
        }
    }
    return result;
}

Vec3 GroundNormal(double x, double z, bool tarn) {
    const double d = tarn ? 1.55 : 1.8;
    return Vec3{GroundHeight(x - d, z, tarn) - GroundHeight(x + d, z, tarn), d * 2,
                GroundHeight(x, z - d, tarn) - GroundHeight(x, z + d, tarn)}
        .Normalized();
}

constexpr int TerrainSide = 615;
double TerrainCoordinate(int i, int side, double negative, double positive) {
    const double t = 2.0 * i / (side - 1) - 1.0;
    return t * (.23 + .77 * std::pow(std::abs(t), 1.35)) * (t < 0 ? negative : positive);
}

double TerrainX(int i, int side) {
    return Observatory.x + TerrainCoordinate(i, side, 2050, 2100);
}

double TerrainZ(int i, int side) {
    return Observatory.z + TerrainCoordinate(i, side, 2700, 1350);
}

double ChaletPad(double x, double z) {
    return 1 - Smooth(8, 22, std::hypot(x + 123, z - 212));
}

double TerrainMeshHeight(double x, double z, bool winter) {
    const auto cell = [](double position, auto coordinate) {
        int low = 0, high = TerrainSide - 1;
        while (high - low > 1) {
            const auto mid = (low + high) / 2;
            if (coordinate(mid, TerrainSide) <= position)
                low = mid;
            else
                high = mid;
        }
        return low;
    };
    const auto ix = cell(x, TerrainX), iz = cell(z, TerrainZ);
    const double x0 = TerrainX(ix, TerrainSide), x1 = TerrainX(ix + 1, TerrainSide);
    const double z0 = TerrainZ(iz, TerrainSide), z1 = TerrainZ(iz + 1, TerrainSide);
    const auto height = [winter](double px, double pz) {
        const double h = GroundHeight(px, pz, true);
        return winter ? std::lerp(h, 50., ChaletPad(px, pz)) : h;
    };
    const double u = std::clamp((x - x0) / (x1 - x0), 0., 1.);
    const double v = std::clamp((z - z0) / (z1 - z0), 0., 1.);
    const double b = height(x1, z0), c = height(x0, z1);
    if (u + v <= 1)
        return (1 - u - v) * height(x0, z0) + u * b + v * c;
    return (u + v - 1) * height(x1, z1) + (1 - v) * b + (1 - u) * c;
}

Geometry Terrain(bool tarn) {
    const int side = tarn ? TerrainSide : 375;
    Geometry result;
    result.vertices.reserve(side * side);
    if (!tarn)
        result.indices.reserve((side - 1) * (side - 1) * 6);
    for (int row = 0; row < side; ++row) {
        const auto z = TerrainZ(row, side);
        for (int column = 0; column < side; ++column) {
            const auto x = TerrainX(column, side);
            const auto height = GroundHeight(x, z, tarn);
            const auto normal = GroundNormal(x, z, tarn);
            const auto variation = Detail(x, z);
            const auto strata = .5 + .5 * std::sin(height * .095 + variation * 4.5 + x * .008);
            auto surface = Blend({.086, .135, .124}, {.39, .36, .32},
                                 Smooth(.12, .49, 1 - normal.y) * .8 + strata * .14);
            const auto snow = Smooth(tarn ? 93 : 410, tarn ? 257 : 655,
                                     height + (variation - .51) * 250) *
                              Smooth(tarn ? .10 : .27, tarn ? .50 : .78, normal.y);
            surface = Blend(surface, {.88, .94, 1.0}, snow);
            const auto nearStation = std::hypot(x - Observatory.x, z - Observatory.z);
            surface = Blend(surface, {.37, .40, .41}, (1 - Smooth(25, 51, nearStation)) * .9);
            Vec2 uv{x / 5, z / 5};
            auto color = Tint(surface, .67 + .62 * variation);
            if (tarn) {
                const auto shore = (1 - Smooth(1.02, 1.33, TarnDistance(x, z))) *
                                   Smooth(TarnCenter.y - 5, TarnCenter.y + 3, height);
                const auto granite = Blend({.14, .23, .32}, {.51, .61, .72}, strata);
                const auto tundra = Blend({.33, .44, .32}, {.56, .58, .38}, variation);
                const auto grass = Smooth(.57, .91, normal.y) *
                                   (1 - Smooth(180, 360, height)) * (1 - shore);
                surface = Blend(granite, tundra, grass * .70);
                surface = Blend(surface, {.85, .92, 1.}, Smooth(.25, .70, normal.y));
                const auto strataNoise = Noise(x / 27 + .13, z / 41);
                const auto drift = Noise((x + z) / 29, (z - x) / 53);
                uv = {x / 5.1 + height * .064 + strataNoise * 1.9,
                      z / 4.7 - height * .078 + drift * 1.8};
                const auto shoulder = 1 - Smooth(4, 9, RoadDistance(x, z));
                const auto exposure = .66 + .55 * strataNoise + .31 * drift;
                const auto patina = Blend({.68, .77, .78}, {1.04, .98, .88}, drift);
                const auto stone = Blend({surface.x * patina.x, surface.y * patina.y,
                                          surface.z * patina.z}, {.38, .37, .35}, shoulder);
                color = Tint(stone, exposure);
                const auto driftSnow = Smooth(.15, .48, .7 * variation + .3 * drift) *
                                       Smooth(.42, .84, normal.y);
                const auto powder = Smooth(.21, .65, normal.y + .29 * (drift - .5));
                const auto frost = std::max({snow * Smooth(.23, .67, normal.y), driftSnow, powder});
                const auto windScour = Smooth(.24, .58, normal.y + .25 * (strataNoise - .5));
                color.w = static_cast<float>(frost * (.72 + .28 * windScour) *
                                             (1 - .24 * shore) * (1 - .58 * shoulder));
            }
            result.vertices.push_back({{x, height, z}, normal, uv, color});
            if (!tarn && row && column) {
                const auto i = static_cast<uint32>(row * side + column);
                result.indices.insert(result.indices.end(),
                                      {i - side - 1, i - 1, i - side, i - side, i - 1, i});
            }
        }
    }
    return result;
}

void Spruce(Geometry& mesh, double x, double z, double size, double phase, double variation,
            bool tarn) {
    const auto y = GroundHeight(x, z, tarn) - .20;
    const auto color = tarn ? Blend({.026, .058, .044}, {.084, .156, .11}, variation)
                            : Blend({.041, .114, .09}, {.13, .24, .178}, variation);
    mesh.Box({x, y + size * .20, z}, {.24, size * .42, .24}, Tint({.17, .103, .065}));
    constexpr int Levels = 7, Branches = 7;
    for (int layer = 0; layer < Levels; ++layer) {
        const auto height = .22 + layer * .101;
        const auto radius = size * (.265 * (1 - height) + .019);
        for (int branch = 0; branch < Branches; ++branch) {
            const auto a = phase + Tau * branch / Branches + layer * .39;
            const auto root = Vec3{x, y + (height + .115) * size, z};
            const auto tip =
                Vec3{x + std::cos(a) * radius, y + height * size, z + std::sin(a) * radius};
            const auto branchSide = Vec3{-std::sin(a), .14, std::cos(a)} * (radius * .31);
            const auto mid = root + (tip - root) * .63;
            mesh.Face(root, mid + branchSide, tip, Tint(color, 1.12 + .025 * layer), .69f);
            mesh.Face(root, tip, mid - branchSide, Tint(color, .77 + .019 * layer), .69f);
            mesh.Face(tip, mid + branchSide, mid - branchSide, Tint(color, .69), .51f);
        }
    }
    const auto top = Vec3{x, y + size, z};
    const auto shoulder = y + .78 * size;
    for (int k = 0; k < 5; ++k) {
        const auto a = Tau * k / 5, b = Tau * (k + 1) / 5;
        mesh.Face(top, {x + std::cos(a) * size * .064, shoulder, z + std::sin(a) * size * .064},
                  {x + std::cos(b) * size * .064, shoulder, z + std::sin(b) * size * .064},
                  Tint(color, 1.23), 1.f);
    }
}

Geometry Forest(bool tarn) {
    Geometry result;
    for (int row = 0; row < 75; ++row)
        for (int column = 0; column < 90; ++column) {
            const auto seed = uint32(row * 90 + column);
            const auto x = -925 + (column + Random(seed, 15)) * 21.0;
            const auto z = -1020 + (row + Random(seed, 19)) * 20.0;
            const auto elevation = GroundHeight(x, z, tarn);
            const auto patch = Noise(x / 99, z / 99);
            if ((tarn && RoadDistance(x, z) < 10) || elevation < 48 || elevation > 340 ||
                GroundNormal(x, z, tarn).y < .73 ||
                Random(seed, 21) > patch * (tarn ? .82 : .62) ||
                std::hypot(x - Observatory.x, z - Observatory.z) < 43)
                continue;
            Spruce(result, x, z, 4.5 + Random(seed, 23) * 12.5, Random(seed, 25) * Tau,
                   Random(seed, 27), tarn);
        }
    for (uint32 seed = 0; seed < 305; ++seed) {
        const auto angle = Random(seed, 61) * Tau;
        const auto radius = 50 + 114 * Random(seed, 62);
        const auto x = Observatory.x + std::cos(angle) * radius;
        const auto z = Observatory.z + std::sin(angle) * radius;
        if ((tarn && RoadDistance(x, z) < 10) || GroundNormal(x, z, tarn).y < .71 ||
            (z > Observatory.z && x > 20 && x < Observatory.x + 6))
            continue;
        Spruce(result, x, z, 5.3 + 9.8 * Random(seed, 68), Random(seed, 69) * Tau,
               Random(seed, 73), tarn);
    }
    return result;
}

void Approach(Geometry& deck, bool tarn) {
    const auto surface = [&](double t, double offset, double lift) {
        const auto centerPoint = RoadCenter(t);
        const auto direction = RoadCenter(t + .0001) - RoadCenter(t - .0001);
        const auto width = std::hypot(direction.x, direction.y);
        const auto x = centerPoint.x - direction.y * offset / width;
        const auto z = centerPoint.y + direction.x * offset / width;
        return Vec3{x, GroundHeight(x, z, tarn) + lift, z};
    };
    constexpr int Steps = 144;
    for (int i = 0; i < Steps; ++i) {
        const auto a = double(i) / Steps, b = double(i + 1) / Steps;
        deck.Quad(surface(a, -3.7, .24), surface(a, 3.7, .24), surface(b, 3.7, .24),
                  surface(b, -3.7, .24), {.102f, .12f, .13f, 1});
        for (const double side : {-3.3, 3.3})
            deck.Quad(surface(a, side - .05, .29), surface(a, side + .05, .29),
                      surface(b, side + .05, .29), surface(b, side - .05, .29),
                      {.53f, .51f, .36f, 1});
        if (i % 4 == 0)
            deck.Quad(surface(a, -.075, .30), surface(a, .075, .30), surface(b, .075, .30),
                      surface(b, -.075, .30), {.69f, .58f, .28f, 1});
    }
}

void Cylinder(Geometry& mesh, Vec3 base, double radius, double height, Vec4 color) {
    constexpr int Sides = 64;
    const auto point = [&](double a, double y) {
        return base + Vec3{std::sin(a) * radius, y, std::cos(a) * radius};
    };
    for (int i = 0; i < Sides; ++i) {
        const auto a = Tau * i / Sides, b = Tau * (i + 1) / Sides;
        mesh.Quad(point(a, 0), point(b, 0), point(b, height), point(a, height), color);
        mesh.Face(point(a, height), point(b, height), base + Vec3{0, height, 0}, color);
    }
}

void Dome(Geometry& shell, Geometry& glass, Vec3 rim, double radius) {
    constexpr int Bands = 22, Slices = 96;
    const auto point = [&](int slice, int band) {
        const auto a = Tau * slice / Slices;
        const auto b = 1.568 * band / Bands;
        return rim + Vec3{radius * std::sin(a) * std::cos(b), radius * std::sin(b),
                          radius * std::cos(a) * std::cos(b)};
    };
    for (int row = 0; row < Bands; ++row)
        for (int column = 0; column < Slices; ++column) {
            const bool slit = (column <= 4 || column > Slices - 5) && row < Bands - 2;
            const auto color = slit                              ? Vec4{.075f, .18f, .24f, 1}
                               : column % 8 == 0 || row % 7 == 0 ? Vec4{.43f, .50f, .53f, 1}
                                                                 : Vec4{.85f, .91f, .94f, 1};
            auto& mesh = slit ? glass : shell;
            mesh.Quad(point(column, row), point(column + 1, row), point(column + 1, row + 1),
                      point(column, row + 1), color);
        }
}

void Station(Geometry& shell, Geometry& glass, Geometry& lights, Geometry& deck) {
    const Vec4 carbon{.16f, .22f, .27f, 1}, silver{.64f, .72f, .77f, 1};
    const Vec4 paint{.92f, .38f, .12f, 1}, amber{1, .49f, .15f, 1};
    const auto at = [](double x, double y, double z) { return Observatory + Vec3{x, y, z}; };
    deck.Box(at(0, .7, 7), {55, 1.4, 31}, carbon);
    deck.Box(at(0, 1.44, 7), {53, .14, 29}, silver);
    deck.Box(at(0, 1.35, 26), {9, .75, 11}, carbon);
    for (const double x : {-24., -17., 17., 24.})
        shell.Box(at(x, -2.0, 14), {1.3, 7, 1.3}, carbon);
    Cylinder(shell, at(0, 1.5, -2), 13.4, 4.6, carbon);
    Cylinder(shell, at(0, 5.95, -2), 13.75, .85, paint);
    Cylinder(shell, at(0, 6.7, -2), 13.6, .38, silver);
    Dome(shell, glass, at(0, 7.04, -2), 13.15);
    for (const double x : {-19., 19.}) {
        shell.Box(at(x, 3.4, -1.2), {8.4, 3.8, 12}, carbon);
        shell.Box(at(x, 5.35, -1.2), {9.1, .23, 12.7}, silver);
        glass.Box(at(x, 3.8, 4.88), {7.4, 1.7, .16}, {.13f, .26f, .33f, 1});
        for (int slat = -3; slat <= 3; ++slat) {
            lights.Box(at(x + slat * .94, 3.6, 4.98), {.68, .28, .10}, amber);
            shell.Box(at(x + slat * .97 + .43, 3.83, 5.02), {.07, 1.68, .16}, carbon);
        }
    }
    for (const double x : {-1., 1.}) {
        shell.Box(at(x * 25.6, 2.16, 15), {.11, .11, 12}, silver);
        for (int post = 0; post <= 6; ++post) {
            shell.Box(at(x * 25.6, 1.87, 9 + post * 2), {.095, .77, .095}, carbon);
            lights.Box(at(x * 4.42, 1.78, 9 + post * 2.9), {.13, .12, .20}, amber);
        }
    }
    for (const auto x : {-36., 36.}) {
        shell.Box(at(x, 1.8, -5), {.16, 4, .18}, carbon);
        shell.Box(at(x, 1.8, .5), {.16, 4, .18}, carbon);
        for (int row = 0; row < 2; ++row)
            for (int column = 0; column < 3; ++column) {
                const auto xx = x - 3.9 + 2.72 * column;
                const auto z = -6.35 + row * 3.3;
                const auto point = [&](double dx, double dz) {
                    return at(xx + dx, 4.1 + dz * .31, z + dz);
                };
                glass.Quad(point(0, 2.98), point(2.58, 2.98), point(2.58, 0), point(0, 0),
                           {.10f, .20f, .34f, 1});
                for (int line = 1; line < 7; ++line) {
                    const auto d = line * .375;
                    glass.Quad(point(d, 2.95) + Vec3{0, .008, 0},
                               point(d + .022, 2.95) + Vec3{0, .008, 0},
                               point(d + .022, .02) + Vec3{0, .008, 0},
                               point(d, .02) + Vec3{0, .008, 0}, silver);
                }
            }
    }
    shell.Box(at(-32, 7, 8), {.36, 14, .36}, carbon);
    for (int k = 0; k < 5; ++k)
        shell.Box(at(-32, 7.6 + k * .95, 8), {3.6 - k * .35, .09, .12}, silver);
    lights.Box(at(-32, 14.2, 8), {.31, .34, .31}, {1, .18f, .11f, 1});
    for (int i = 0; i < 28; ++i) {
        const auto x = double(i % 7 - 3) * .82 + 17.3;
        const auto z = double(i / 7) * .89 + 12;
        shell.Box(at(x, 1.88, z), {.71, .69, .73}, (i % 3) ? carbon : paint);
    }
    for (int i = 0; i < 16; ++i) {
        const auto angle = Tau * i / 16;
        const auto x = 15.0 * std::sin(angle);
        const auto z = 15.0 * std::cos(angle) - 2;
        shell.Box(at(x, 1.88, z), {.27, .76, .27}, carbon);
    }
}

void SnowDrift(Geometry& mesh, Vec3 center, Vec3 radii, unsigned seed) {
    constexpr int sides = 20, rings = 6;
    const auto start = static_cast<uint32>(mesh.vertices.size());
    for (int row = 0; row <= rings; ++row) {
        const double angle = 1.745 * row / rings - .20;
        for (int i = 0; i < sides; ++i) {
            const auto a = Tau * i / sides;
            const double x = std::cos(angle) * std::cos(a), z = std::cos(angle) * std::sin(a);
            const double y = std::sin(angle);
            const double ripple = 1 + .15 * (Noise(x * 3 + seed, z * 3) - .5);
            const Vec3 p = center + Vec3{x * radii.x, y * radii.y, z * radii.z} * ripple;
            const auto n = Vec3{x / radii.x, y / radii.y, z / radii.z}.Normalized();
            mesh.vertices.push_back({p, n, {x, z}, Tint({.92, .96, 1.})});
            if (row > 0) {
                const auto v = start + row * sides + i;
                const auto next = start + row * sides + (i + 1) % sides;
                mesh.indices.insert(mesh.indices.end(), {v - sides, v, next - sides,
                                                         next - sides, v, next});
            }
        }
    }
    const auto cap = start + rings * sides;
    for (int i = 1; i + 1 < sides; ++i)
        mesh.indices.insert(mesh.indices.end(), {cap, cap + i + 1, cap + i});
}

} // namespace

double SnowDepth(double x, double z) {
    const auto edge = std::min({x + 168, -103 - x, z - 196, 241 - z});
    const auto path = std::abs(x + 123 + .23 * (z - 219) + 1.1 * std::sin(.42 * (z - 219)));
    const auto bank = Smooth(.8, 3.2, path) * Smooth(5., 10., std::hypot(x + 123, z - 212));
    const auto ripple = Noise(x * .43, z * .61) * .19 + Noise(x * .19, z * .31) * .52 +
                        Noise(x * .068, z * .12) * .74;
    const auto drift = Noise(x * .09, z * .11) * 4.5;
    const auto depth = .09 + bank * ripple;
    return std::lerp(-.28, depth, Smooth(.25, 12.5, edge + drift - 2.6));
}

double SnowFieldHeight(double x, double z) {
    return std::lerp(GroundHeight(x, z, true), 50., ChaletPad(x, z)) + SnowDepth(x, z);
}

namespace {
void SnowField(Geometry& mesh) {
    const auto start = static_cast<uint32>(mesh.vertices.size());
    constexpr int columns = 261, rows = 181;
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i) {
            const double x = -168 + i * .25, z = 196 + j * .25;
            mesh.vertices.push_back({{x, SnowFieldHeight(x, z), z}, {}, {x, z}, Tint({.94, .97, 1})});
            if (i && j) {
                const auto k = start + j * columns + i;
                mesh.indices.insert(mesh.indices.end(), {k - columns - 1, k - 1, k - columns,
                                                         k - columns, k - 1, k});
            }
        }
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i) {
            const auto k = start + j * columns + i;
            const auto& p = mesh.vertices;
            const auto dx = p[k + (i + 1 < columns)].position - p[k - (i > 0)].position;
            const auto dz = p[k + (j + 1 < rows ? columns : 0)].position -
                            p[k - (j ? columns : 0)].position;
            mesh.vertices[k].normal = dz.Cross(dx).Normalized();
        }
}

void Chalet(Geometry& timber, Geometry& iron, Geometry& glow, Geometry& snow) {
    const auto at = [](double x, double y, double z) { return Vec3{-123 + x, 50 + y, 212 + z}; };
    const Vec4 beam{.12f, .061f, .033f, 1}, slate{.15f, .18f, .21f, 1};
    const Vec4 light{1, .55f, .21f, 1}, powder{.91f, .96f, 1, 1};
    timber.woodGrain = true;
    iron.Box(at(0, -.6, .2), {9.4, 2.2, 8.8}, slate);
    for (int layer = 0; layer < 32; ++layer) {
        const double y = .6 + layer * .245;
        const auto half = std::min(4.5, (8.56 - y) / 1.08);
        const auto stain = Tint({.30, .13, .057}, .55 + .45 * Random(layer, 197));
        for (int side : {-1, 1}) {
            timber.Box(at(0, y, side * 4.), {2 * half + .42, .24, .37}, stain);
            if (y < 3.88)
                timber.Box(at(side * 4.5, y, 0), {.36, .24, 8.76}, stain);
        }
    }
    for (int side : {-1, 1}) {
        const auto roof = [&](double t, double z, double dy) {
            return at(side * t, 8.82 - 1.08 * t + dy, z);
        };
        const auto slope = [&](Geometry& mesh, double offset, Vec4 color) {
            const double z = 5.42 * side;
            mesh.Quad(roof(0, z, offset), roof(5.45, z, offset), roof(5.45, -z, offset),
                      roof(0, -z, offset), color);
        };
        slope(timber, 0, beam);
        constexpr int across = 24, along = 48;
        const auto start = static_cast<uint32>(snow.vertices.size());
        for (int j = 0; j <= along; ++j)
            for (int i = 0; i <= across; ++i) {
                const double u = double(i) / across, v = double(j) / along;
                const double z = side * (5.42 - v * 10.84);
                const double drift = Noise(side * u * 4 + 7, z * .61) +
                                     .32 * Noise(u * 11, z * 1.4);
                const double lift = .4 + .22 * (drift - .52) *
                                              std::sin(u * Tau * .5) * std::sin(v * Tau * .5);
                snow.vertices.push_back({roof(5.45 * u, z, lift), {}, {u, v}, powder});
                if (i && j) {
                    const auto k = static_cast<uint32>(snow.vertices.size() - 1);
                    snow.indices.insert(snow.indices.end(), {k - across - 2, k - across - 1, k,
                                                              k - across - 2, k, k - 1});
                }
            }
        for (int j = 0; j <= along; ++j)
            for (int i = 0; i <= across; ++i) {
                const auto k = start + j * (across + 1) + i;
                const auto& p = snow.vertices;
                const auto dx = p[k + (i < across)].position - p[k - (i > 0)].position;
                const auto dz = p[k + (j < along) * (across + 1)].position -
                                p[k - (j > 0) * (across + 1)].position;
                snow.vertices[k].normal = dx.Cross(dz).Normalized();
            }
        for (int i = 0; i < 18; ++i) {
            const auto z = -5.1 + i * .60;
            SnowDrift(snow, roof(5.35, z, .25), {.26, .25 + .14 * Random(i, 957), .61}, i);
            if (i % 2 && side == 1)
                SnowDrift(snow, roof(0, z, .32), {.4, .22, .77}, i + 4);
        }
        for (int end : {-1, 1}) {
            const double z = 5.42 * end;
            const auto fascia = [&](Geometry& mesh, double low, double high, Vec4 color) {
                auto p = roof(0, z, low), q = roof(5.45, z, low);
                if (end != side)
                    std::swap(p, q);
                const Vec3 lift{0, high - low, 0};
                mesh.Quad(p, q, q + lift, p + lift, color);
            };
            fascia(timber, -.23, .08, beam);
            fascia(snow, .08, .40, powder);
        }
        snow.Box(roof(5.38, 0, .16), {.23, .45, 10.88}, powder);
        timber.Box(at(side * 4.3, 2.02, 5.1), {.31, 3.55, .31}, beam);
        timber.Box(at(side * 4.3, 1.46, 4.95), {.28, .18, 1.95}, beam);
        for (int n = 0; n < 3; ++n) {
            const double z = n * 2.55 - 2.55;
            glow.Box(at(4.72 * side, 2.2, z), {.07, 1.57, 1.34}, light);
            for (int i = -1; i <= 1; ++i) {
                timber.Box(at(4.80 * side, 2.2, z + i * .70), {.15, 1.8, .095}, beam);
                timber.Box(at(4.80 * side, 2.2 + i * .81, z), {.16, .092, 1.54}, beam);
            }
        }
    }
    const auto window = [&](double x, double y, double w, double h) {
        glow.Box(at(x, y, 4.23), {w, h, .07}, light);
        for (int i = -1; i <= 1; ++i) {
            timber.Box(at(x + i * w * .5, y, 4.31), {.11, h + .13, .18}, beam);
            timber.Box(at(x, y + i * h * .5, 4.31), {w + .18, .11, .19}, beam);
        }
        timber.Box(at(x, y - h * .5 - .08, 4.38), {w + .31, .14, .43}, beam);
        timber.Box(at(x, y + h * .5 + .08, 4.34), {w + .30, .14, .28}, beam);
        for (int side : {-1, 1}) {
            timber.Box(at(x + side * (w * .5 + .095), y, 4.31), {.12, h + .19, .23}, beam);
            timber.Box(at(x + side * w * .25, y, 4.285), {.037, h, .058}, beam);
        }
        snow.Box(at(x, y - h * .5, 4.49), {w + .35, .13, .22}, powder);
    };
    window(-2.6, 2.35, 1.75, 1.55);
    window(2.6, 2.35, 1.75, 1.55);
    window(0, 5.65, 2.18, 2.1);
    timber.Box(at(0, 1.91, 4.23), {1.6, 2.8, .26}, beam);
    for (int side : {-1, 1}) {
        timber.Box(at(side * .84, 1.96, 4.33), {.16, 2.79, .23}, beam);
        timber.Box(at(side * .46, 2.53, 4.40), {.09, 1.05, .12}, beam);
        timber.Box(at(0, 2.53 + side * .48, 4.40), {.84, .095, .12}, beam);
        timber.Box(at(side * .32, 1.32, 4.37), {.55, 1.08, .055}, {.19f, .078f, .028f, 1});
    }
    timber.Box(at(0, 3.38, 4.34), {1.96, .18, .26}, beam);
    timber.Box(at(0, 2.53, 4.43), {.044, .92, .07}, beam);
    timber.Box(at(0, 2.53, 4.43), {.85, .044, .07}, beam);
    iron.Box(at(.61, 1.64, 4.421), {.115, .33, .046}, slate);
    iron.Box(at(.54, 1.71, 4.49), {.22, .045, .11}, slate);
    for (double height : {.93, 1.85, 3.02})
        iron.Box(at(-.705, height, 4.416), {.19, .074, .074}, slate);
    glow.Box(at(0, 2.53, 4.39), {.8, .88, .07}, light);
    timber.Face(at(-4.45, 3.78, 4.09), at(4.45, 3.78, 4.09), at(0, 8.65, 4.09), beam);
    timber.Box(at(0, 4.13, 4.3), {8.65, .29, .35}, beam);
    timber.Box(at(0, .32, 5), {10, .54, 2.1}, beam);
    snow.Box(at(0, .607, 5.27), {10.12, .11, 1.78}, powder);
    for (int i = 0; i < 4; ++i) {
        timber.Box(at(0, .44 - .16 * i, 6.34 + .43 * i), {2.34, .19, .48}, beam);
        snow.Box(at(0, .55 - .16 * i, 6.34 + .43 * i), {2.4, .07, .47}, powder);
    }
    for (int i = 0; i < 23; ++i)
        iron.Box(at(-2.96, 5.6 + i * .19, -1.85), {1, .19, .91},
                 Tint({.27, .24, .21}, .6 + Random(i, 10) * .4));
    iron.Box(at(-2.96, 9.90, -1.85), {1.25, .19, 1.2}, slate);
    snow.Box(at(-2.96, 10.07, -1.85), {1.24, .18, 1.08}, powder);
    for (int i = 0; i < 10; ++i) {
        const double side = i % 2 ? 1. : -1.;
        SnowDrift(snow, at(side * (2.8 + Random(i, 44) * 3.6), -.19, 4 + Random(i, 45) * 3.1),
                  {1.32, .42 + Random(i, 14) * .51, 1.4}, i);
    }
    Vec3 last;
    for (int i = 0; i < 8; ++i) {
        const auto x = -5.8 - i * 2.23;
        const auto z = 8.4 + i * 1.25 + .7 * std::sin(i * .85);
        const auto base = SnowFieldHeight(x - 123, z + 212);
        const Vec3 post{x - 123, base + .32, z + 212};
        timber.Box(post, {.22, 1.86, .22}, beam);
        if (i > 0) {
            const Vec3 half{.055, 0, .085};
            for (double height : {.16, .62}) {
                const auto p = post + Vec3{0, height, 0}, q = last + Vec3{0, height, 0};
                const Vec3 up{0, .14, 0};
                timber.Quad(p + half, q + half, q + half + up, p + half + up, beam);
                timber.Quad(q - half, p - half, p - half + up, q - half + up, beam);
                snow.Quad(p + up + half, q + up + half, q + up - half, p + up - half, powder);
            }
        }
        last = post;
        SnowDrift(snow, post - Vec3{0, .53, 0}, {.72, .32 + .12 * Random(i, 16), .51}, i);
        if (i % 3 == 0) {
            iron.Box(post + Vec3{0, .97, 0}, {.4, .09, .4}, slate);
            glow.Box(post + Vec3{0, 1.19, 0}, {.24, .36, .24}, light);
            iron.Box(post + Vec3{0, 1.39, 0}, {.41, .08, .41}, slate);
            SnowDrift(snow, post + Vec3{0, 1.42, 0}, {.28, .15, .28}, i);
        } else
            SnowDrift(snow, post + Vec3{0, .92, 0}, {.17, .14, .17}, i);
    }
}

std::string Utf8(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}
} // namespace

namespace {
constexpr std::array<Vec3, DriftIce::Count> FloeCenters{{
    {-153, 42.86, 177}, {-142, 42.86, 167}, {-150, 42.86, 172}, {-137, 42.86, 173}}};
constexpr float FloeMass = 140.f;
}

DriftIce::DriftIce() {
    auto settings = scene_.GetSettings();
    settings.overrideGravity = true;
    if (!scene_.SetSettings(settings))
        throw std::runtime_error("유빙 중력을 설정하지 못했습니다.");
    for (size_t i = 0; i < Count; ++i) {
        auto body = scene_.CreateEntity("유빙");
        ids_[i] = body.GetId();
        body.GetComponent<TransformComponent>().position = FloeCenters[i];
        body.AddComponent<Rigidbody3DComponent>().mass = FloeMass;
        body.AddComponent<BoxCollider3DComponent>().size = {1.4, .55, .9};
    }
}

Vec3 DriftIce::Position(size_t index) const {
    return scene_.GetWorldTransform(ids_.at(index)).position;
}

bool DriftIce::Advance(const WaterSurface& water, double time) {
    if (!std::isfinite(time) || time < 0 || time < lastTime_)
        return false;
    if (time == lastTime_)
        return true;
    const double step = scene_.GetSettings().fixedStep;
    double pending = remainder_ + (lastTime_ < 0 ? step : std::min(time - lastTime_, .25));
    OceanBuoyancySettings buoyancy;
    buoyancy.radius = .35;
    std::array<Vec3, Count> impulses;
    while (pending + 1e-8 >= step) {
        for (size_t i = 0; i < Count; ++i) {
            const auto p = Position(i);
            const auto local = p - TarnCenter;
            const auto sample = water.Sample(local.x, local.z);
            Vec3 velocity;
            if (!sample || !scene_.GetVelocity3D(ids_[i], velocity))
                return false;
            OceanSample wave;
            wave.displacement.y = sample->height;
            wave.velocity = sample->velocity;
            impulses[i] = OceanBuoyancyImpulse(wave, local.y, velocity, FloeMass, step, buoyancy);
            const auto offset = FloeCenters[i] - p;
            impulses[i] += Vec3{offset.x, 0, offset.z} * (FloeMass * step * .12);
        }
        for (size_t i = 0; i < Count; ++i)
            if (!scene_.AddImpulse3D(ids_[i], impulses[i]))
                return false;
        scene_.OnUpdate(step);
        if (!scene_.GetLastPhysicsError3D().empty())
            throw std::runtime_error(scene_.GetLastPhysicsError3D());
        pending -= step;
    }
    remainder_ = std::max(0., pending);
    lastTime_ = time;
    return true;
}

double GroundHeight(double x, double z, bool tarn) {
    const auto detail = Detail(x, z);
    const auto offsetX = 132 * (Noise(x / 330, z / 305) - .5);
    const auto offsetZ = 128 * (Noise(x / 290 - 4, z / 330) - .5);
    double mass = 0;
    for (const auto& peak : Peaks) {
        const auto distance =
            std::hypot((x + offsetX - peak.x) / peak.xWidth, (z + offsetZ - peak.z) / peak.zWidth);
        const auto ridge = tarn
            ? peak.height * (.52 + .19 * Random(uint32(peak.x + 2000), 47)) *
                  std::pow(std::max(0., 1. - distance * .82), 1.26)
            : peak.height * std::pow(std::max(0., 1. - distance), 1.13);
        if (tarn && mass > 0 && ridge > 0) {
            const auto width = std::min({136., mass, ridge});
            const auto blend = std::max(0., width - std::abs(mass - ridge)) / width;
            mass = std::max(mass, ridge) + .25 * width * blend * blend;
        } else
            mass = std::max(mass, ridge);
    }
    const auto plateau =
        119 * std::exp(-std::pow((x - 173) / 161, 2) - std::pow((z + 123) / 290, 2));
    const auto fault = std::abs(2 * Noise(x / 50, z / 102) - 1);
    auto detailHeight = (detail - .5) * (24 + mass * .17) + fault * mass * .071;
    if (tarn) {
        const auto warped = x + (Noise(x / 170, z / 217) - .5) * 96;
        const auto chutes = std::abs(2 * Noise(warped / 58, (z + x * .55) / 153) - 1);
        const auto bedding = std::sin(.087 * (z + x * .43 + mass * .24) +
                                      Noise(x / 129, z / 137) * 4.8);
        const auto ridgeLine = Noise(warped / 143, (z - .61 * x) / 285);
        const auto erosion = 1 - std::abs(2 * ridgeLine - 1);
        detailHeight = (detail - .5) * (19 + mass * .093) + 8 * bedding *
                       Smooth(80, 400, mass) - (1 - chutes) * (1 - chutes) * mass * .065 +
                       (erosion * erosion - .33) * .14 * mass;
    }
    const auto rough = 36 + std::max(mass, plateau) + detailHeight;
    const auto pad = 1 - Smooth(40, 81, std::hypot(x - Observatory.x, z - Observatory.z));
    const auto base = std::lerp(rough, Observatory.y, pad);
    if (!tarn)
        return base;
    const auto distance = TarnDistance(x, z);
    const auto floor = TarnCenter.y - 18 + 25 * Smooth(.68, 1.08, distance);
    const auto land = std::lerp(floor, base, Smooth(1.08, 1.38, distance));
    if (z < -120 || z > 224 || x < -100 || x > 160)
        return land;
    const auto roadway = RoadDistance(x, z);
    const auto grade = std::lerp(TarnCenter.y + 7., Observatory.y, Smooth(-.09, .96, (185 - z) / 274));
    return std::lerp(grade, land, Smooth(8, 21, roadway));
}

ChaletMaps ChaletMaterials(unsigned side) {
    if (side < 16 || side > 1024)
        throw std::invalid_argument("Invalid chalet texture size");
    ChaletMaps maps;
    const size_t count = size_t(side) * side;
    maps.wood.resize(count);
    maps.grainNormal.resize(count);
    maps.glow.resize(count);
    const auto byte = [](double x) {
        return static_cast<uint8>(std::clamp(std::lround(255 * x), 0L, 255L));
    };
    std::vector<double> relief(count);
    for (unsigned y = 0; y < side; ++y)
        for (unsigned x = 0; x < side; ++x) {
            const auto k = y * side + x;
            const double u = (x + .5) / side, v = (y + .5) / side;
            const double a = Tau * u, b = Tau * v;
            const double dx = std::sin(a - .71), dy = std::sin(b - .98);
            const double knot = std::exp(-21 * dx * dx - 5 * dy * dy);
            const double phase = b * 35 + 2.4 * std::sin(a + b * 3) +
                                 .8 * std::sin(3 * a - b * 8) + 13 * dy * knot;
            const double fibre = .5 + .5 * std::cos(phase);
            const double groove = std::pow(fibre, 5);
            const double shade = .98 - .17 * groove - .14 * knot -
                                 .05 * Random(x, y) + .04 * std::sin(phase * 3);
            maps.wood[k] = {byte(shade), byte(shade * .97), byte(shade * .92), 255};
            relief[k] = .0006 * (fibre + groove) + .00015 * Random(y, x);
            const double edge = std::min({u, 1 - u, v, 1 - v});
            const double curtain = (.5 + .5 * std::cos(11 * a + std::sin(b))) *
                                   Smooth(.25, .45, std::abs(u - .5));
            const double light = (.54 + .40 * Smooth(0., .14, edge)) *
                                 (1 - .32 * curtain) * (.89 + .11 * std::sin(b * .5));
            maps.glow[k] = {byte(light), byte(light * (.85 + .15 * v)), byte(light * .84), 255};
        }
    for (unsigned y = 0; y < side; ++y)
        for (unsigned x = 0; x < side; ++x) {
            const auto height = [&](unsigned i, unsigned j) { return relief[(j % side) * side + i % side]; };
            const auto dx = height(x + side - 1, y) - height(x + 1, y);
            const auto dy = height(x, y + side - 1) - height(x, y + 1);
            const Vec3 normal = Vec3{dx * side / 7., dy * side / 2.6, 1}.Normalized();
            maps.grainNormal[y * side + x] = {byte(.5 + .5 * normal.x), byte(.5 + .5 * normal.y),
                                              byte(.5 + .5 * normal.z), 255};
        }
    return maps;
}

double FlightGround(double x, double z, bool tarn, bool winter) {
    double ground = GroundHeight(x, z, tarn);
    if (tarn)
        ground = std::max({43., ground, TerrainMeshHeight(x, z, winter)});
    if (winter && x >= -168 && x <= -103 && z >= 196 && z <= 241)
        ground = std::max(ground, SnowFieldHeight(x, z));
    return ground;
}

void Landscape::Initialize(GpuDevice& device, const std::filesystem::path& assets, bool tarn,
                           bool winter) {
    winter_ = tarn && winter;
    tarn_ = tarn;
    if (tarn) {
        auto grid = Terrain(true);
        if (winter_) {
            for (auto& vertex : grid.vertices) {
                const auto& p = vertex.position;
                const auto pad = ChaletPad(p.x, p.z);
                vertex.position.y = std::lerp(p.y, 50., pad);
                vertex.normal = Blend(vertex.normal, {0, 1, 0}, pad).Normalized();
                const auto cover = Smooth(.38, .82, vertex.normal.y);
                vertex.color.w = std::max(vertex.color.w, float(cover));
                if (cover > .7)
                    vertex.color = {.92f, .96f, 1, vertex.color.w};
            }
        }
        constexpr int span = 96;
        std::vector<Tile> tiles;
        for (int z = 0; z < TerrainSide - 1; z += span)
            for (int x = 0; x < TerrainSide - 1; x += span) {
                const auto data = BuildTile(grid.vertices, TerrainSide, x, z,
                                            std::min(span, TerrainSide - 1 - x),
                                            std::min(span, TerrainSide - 1 - z));
                auto& tile = tiles.emplace_back();
                tile.range = data.range;
                if (!tile.fine.UploadTerrain(&device, data.vertices, data.fine, data.offsets,
                                             data.range.end * .74f, data.range.end) ||
                    !tile.coarse.Upload(&device, data.vertices, data.coarse))
                    throw std::runtime_error("지형 타일을 업로드하지 못했습니다.");
            }
        tiles_ = std::move(tiles);
    } else
        Terrain(false).Upload(ground_, device);
    Forest(tarn).Upload(forest_, device);
    Geometry shell, glass, lights, deck;
    if (winter_) {
        Chalet(shell, glass, lights, deck);
        SnowField(deck);
        constexpr unsigned side = 512;
        const auto maps = ChaletMaterials(side);
        constexpr TextureSampling repeat{true, TextureAddressMode::Repeat, true};
        constexpr TextureSampling normals{true, TextureAddressMode::Repeat, true, true,
                                          TextureMipSemantic::NormalVariance};
        if (!wood_.Initialize(&device, side, side, maps.wood.data(), TextureFilter::Linear,
                              TextureColorSpace::Srgb, repeat) ||
            !grainNormal_.Initialize(&device, side, side, maps.grainNormal.data(),
                                     TextureFilter::Linear, TextureColorSpace::Linear, normals) ||
            !glow_.Initialize(&device, side, side, maps.glow.data(), TextureFilter::Linear,
                              TextureColorSpace::Srgb, repeat))
            throw std::runtime_error("산장 재질을 업로드하지 못했습니다.");
    } else {
        Station(shell, glass, lights, deck);
        Approach(deck, tarn);
    }
    shell.Upload(structure_, device);
    glass.Upload(glazing_, device);
    lights.Upload(lights_, device);
    deck.Upload(deck_, device);
    const auto stone = assets / "TropicalRock";
    rock_.normalTexture = Utf8(stone / "normal.png");
    rock_.roughnessTexture = Utf8(stone / "roughness.png");
    if (tarn) {
        rock_.baseColorTexture = Utf8(stone / "albedo.jpg");
        const auto snowTiles = assets / "AsterRidge";
        rock_.terrainLayer = TerrainLayer3D{
            Utf8(snowTiles / "snow-albedo.png"), Utf8(snowTiles / "snow-normal.png"),
            Utf8(snowTiles / "snow-roughness.png"), {}, 0};
        rock_.specularAntialiasing = true;
        glass_.specularAntialiasing = true;
        const std::array waves{
            WaterWave{{.66, -.75}, .061, 12.4, 1.4, .3, .26},
            WaterWave{{-.43, .90}, .037, 7.3, 1.1, 1.7, .21},
            WaterWave{{.90, .44}, .023, 4.6, .84, 2.3, .17}};
        if (!water_.Configure({{TarnRadius.x * 2.25, TarnRadius.y * 2.25}, 133, 102, 0}, waves) ||
            !water_.SyncGpu(device))
            throw std::runtime_error("빙하호의 수면 메시를 만들지 못했습니다.");
        if (!winter_)
            Moraine().Upload(moraine_, device);
        moraineMaterial_.alphaMode = MaterialAlphaMode::Opaque;
        moraineMaterial_.baseColorTexture = Utf8(stone / "albedo.jpg");
        moraineMaterial_.normalTexture = Utf8(stone / "normal.png");
        moraineMaterial_.roughnessTexture = Utf8(stone / "roughness.png");
        moraineMaterial_.specularAntialiasing = true;
        moraineMaterial_.roughness = .82f;
        moraineMaterial_.triplanarScale = .80f;
        LoadShoreTrees(device, assets / "FrontierVegetation" / "norway-spruce");
        waterMaterial_ = WaterSurface::MakeMaterial();
        waterMaterial_.albedoColor = {.08f, .29f, .34f, 1};
        waterMaterial_.roughness = .105f;
        waterMaterial_.water->absorption = {.22, .083, .048};
        waterMaterial_.water->rippleStrength = .34f;
        waterMaterial_.specularAntialiasing = true;
        Geometry ice, snow;
        constexpr std::array bergs{
            Iceberg{{-172, 121}, {17, 14}, 31, -.4, 101},
            Iceberg{{-187, 129}, {12, 13}, 18, .42, 213},
            Iceberg{{-162, 132}, {10, 13}, 17, -.41, 123},
            Iceberg{{-147, 124}, {13, 11}, 11, -.24, 190},
            Iceberg{{-192, 140}, {13, 8}, 8, .02, 163},
            Iceberg{{-178, 143}, {6, 7}, 12, .32, 231},
            Iceberg{{-166, 150}, {8, 4}, 3.6, -.33, 151},
            Iceberg{{-152, 141}, {7, 5}, 6.1, .31, 211},
            Iceberg{{-131, 127}, {7, 5}, 3.4, .32, 314},
            Iceberg{{-96, 87}, {21, 15}, 12, .64, 153},
            Iceberg{{-176, 63}, {16, 9}, 9, .2, 181},
            Iceberg{{-125, 158}, {9, 6}, 4, .6, 229},
            Iceberg{{-69, 118}, {11, 6}, 5, -.6, 283},
            Iceberg{{-92, 156}, {8, 4}, 2.4, .1, 313},
        };
        for (const auto& berg : bergs)
            AddIceberg(ice, snow, berg);
        for (uint32 i = 0; i < 184; ++i) {
            const auto angle = Tau * Random(i, 849);
            const auto radius = .22 + 2.2 * std::pow(Random(i, 851), 3);
            const auto distance = .37 + .47 * Random(i, 852);
            const Vec2 position{TarnCenter.x + TarnRadius.x * distance * std::cos(angle),
                                TarnCenter.z + TarnRadius.y * distance * std::sin(angle)};
            if (TarnDistance(position.x, position.y) < .84 && Random(i, 853) > .35)
                AddIceberg(ice, snow, {position, {radius, radius * .62}, .36 * radius, angle, 1231 + i});
        }
        for (uint32 i = 0; i < 84; ++i) {
            const auto radius = .14 + 1.13 * Random(i, 701);
            const auto angle = Random(i, 702) * Tau;
            const auto x = -160 + 42 * std::sin(angle) + 11 * Random(i, 703);
            const auto z = 127 + 37 * std::cos(angle) + 17 * Random(i, 704);
            AddIceberg(ice, snow, {{x, z}, {radius, radius * (.31 + .58 * Random(i, 705))}, radius * .29, angle, 2100 + i});
        }
        Geometry floe, frost;
        AddIceberg(floe, frost, {{0, 0}, {.80, .54}, .48, .4, 197});
        floe.Upload(floe_, device);
        frost.Upload(frost_, device);
        drift_ = std::make_unique<DriftIce>();
        ice.Upload(ice_, device);
        snow.Upload(snow_, device);
        iceMaterial_.alphaMode = MaterialAlphaMode::Opaque;
        iceMaterial_.roughness = .80f;
        iceMaterial_.baseColorTexture = Utf8(snowTiles / "ice-albedo.png");
        iceMaterial_.normalTexture = Utf8(snowTiles / "ice-normal.png");
        iceMaterial_.roughnessTexture = Utf8(snowTiles / "ice-roughness.png");
        iceMaterial_.normalScale = .46f;
        iceMaterial_.triplanarScale = .105f;
        iceMaterial_.subsurfaceRadius = {.09, .32, .48};
        iceMaterial_.subsurfaceThickness = .68f;
        iceMaterial_.specularAntialiasing = true;
        snowMaterial_.alphaMode = MaterialAlphaMode::Opaque;
        snowMaterial_.roughness = .76f;
        snowMaterial_.baseColorTexture = Utf8(snowTiles / "snow-albedo.png");
        snowMaterial_.normalTexture = Utf8(snowTiles / "snow-normal.png");
        snowMaterial_.roughnessTexture = Utf8(snowTiles / "snow-roughness.png");
        snowMaterial_.triplanarScale = winter_ ? .68f : .25f;
        snowMaterial_.normalScale = winter_ ? .46f : 1.f;
        snowMaterial_.specularAntialiasing = true;
        snowMaterial_.subsurfaceRadius = {.19, .23, .28};
        snowMaterial_.subsurfaceThickness = .15f;
    }
    rock_.normalScale = tarn ? .79f : .80f;
    rock_.roughness = .87f;
    trees_.roughness = .94f;
    trees_.windAmplitude = .23f;
    metal_.specularAntialiasing = tarn;
    metal_.metallic = winter_ ? 0.f : .64f;
    metal_.roughness = winter_ ? .61f : .39f;
    glass_.metallic = winter_ ? .18f : .32f;
    glass_.roughness = winter_ ? .51f : .16f;
    paving_.roughness = .78f;
    lamps_.roughness = .39f;
    lamps_.emissive = winter_ ? Vec3{7.2, 2.2, .36} : Vec3{3.5, 1.30, .32};
    for (auto* material : {&rock_, &trees_, &metal_, &glass_, &paving_, &lamps_})
        material->alphaMode = MaterialAlphaMode::Opaque;
}

void Landscape::LoadShoreTrees(GpuDevice& device, const std::filesystem::path& root) {
    std::string error;
    const auto model = ModelAsset::LoadFbx(Utf8(root / "model.fbx"), error);
    if (!model)
        throw std::runtime_error("호숫가의 가문비나무를 불러오지 못했습니다. " + error);

    std::vector<Plant> plants;
    for (uint32 i = 0; i < 320 && plants.size() < 32; ++i) {
        const double angle = Tau * Random(i, 481);
        const double r = 1.24 + .51 * Random(i, 483);
        const double x = TarnCenter.x + std::cos(angle) * TarnRadius.x * r;
        const double z = TarnCenter.z + std::sin(angle) * TarnRadius.y * r;
        const double y = GroundHeight(x, z, true);
        if (RoadDistance(x, z) < 12 || z < 40 || y < TarnCenter.y + 2 || y > 115 ||
            GroundNormal(x, z, true).y < .78)
            continue;
        const Vec3 p{x, y - .18, z};
        if (std::ranges::any_of(plants, [&](const Plant& tree) {
                const auto delta = p - tree.position;
                return delta.Dot(delta) < 95.;
            }))
            continue;
        plants.push_back({p, 7.4 + Random(i, 485) * 14., Tau * Random(i, 486)});
    }
    if (winter_) {
        std::erase_if(plants, [](const Plant& plant) {
            return plant.position.z > 188 && plant.position.z < 251 &&
                   plant.position.x > -170 && plant.position.x < -94;
        });
        for (const auto& p : std::array{Vec3{-154, 19, 222}, Vec3{-150, 14, 216},
                                       Vec3{-147, 11, 209}, Vec3{-111, 16, 209},
                                       Vec3{-114, 12, 220}, Vec3{-105, 23, 221},
                                       Vec3{-130, 11, 206}, Vec3{-118, 16, 201}}) {
            const auto pad = 1 - Smooth(8, 22, std::hypot(p.x + 123, p.z - 212));
            const auto y = std::lerp(GroundHeight(p.x, p.z, true), 50., pad);
            plants.push_back({{p.x, y - .33, p.z}, p.y, p.x});
        }
    }
    if (plants.empty())
        throw std::runtime_error("호숫가에 가문비나무를 배치하지 못했습니다.");

    constexpr std::array names{"spruce_branch_lod1", "spruce_needles_lod1", "spruce_bark_lod1"};
    std::array<Geometry, names.size()> source;
    double low = std::numeric_limits<double>::infinity(), high = -low;
    for (const auto& part : model->submeshes) {
        const auto& name = model->materials.at(static_cast<size_t>(part.material)).name;
        const auto found = std::ranges::find(names, name);
        if (found == names.end())
            throw std::runtime_error("가문비나무 재질이 모델과 일치하지 않습니다.");
        auto& geometry = source[found - names.begin()];
        const auto first = static_cast<uint32>(geometry.vertices.size());
        const auto& transform = model->nodes.at(part.node).worldTransform;
        const auto inverse = transform.InverseAffine();
        for (const auto& vertex : part.vertices) {
            const auto position = transform.TransformPoint(vertex.position);
            low = std::min(low, position.y);
            high = std::max(high, position.y);
            const auto n = vertex.normal;
            const auto* m = inverse.elements;
            const Vec3 normal{m[0] * n.x + m[1] * n.y + m[2] * n.z,
                              m[4] * n.x + m[5] * n.y + m[6] * n.z,
                              m[8] * n.x + m[9] * n.y + m[10] * n.z};
            geometry.vertices.push_back({position, normal.Normalized(), vertex.texCoords});
        }
        for (const auto index : part.indices)
            geometry.indices.push_back(first + index);
    }
    if (!(high - low > .001))
        throw std::runtime_error("가문비나무의 높이를 계산하지 못했습니다.");

    constexpr double referenceHeight = 16;
    for (auto& plant : plants) {
        const double scale = plant.height / referenceHeight;
        plant.model = Mat4::Translate(plant.position) * Mat4::RotateY(plant.yaw) *
                      Mat4::Scale({scale, scale, scale});
    }
    constexpr std::array snowSag{.05, .03, 0.};
    for (size_t part = 0; part < source.size(); ++part) {
        if (!PrepareFoliageMesh(source[part].vertices, source[part].indices,
                                winter_ ? snowSag[part] : 0.))
            throw std::runtime_error("가문비나무 메시를 준비하지 못했습니다.");
        auto& mesh = source[part];
        for (auto& vertex : mesh.vertices) {
            vertex.position.y -= low;
            vertex.windWeight =
                static_cast<float>(std::clamp(vertex.position.y / (high - low), 0., 1.));
            vertex.position = vertex.position * (referenceHeight / (high - low));
        }
        mesh.Upload(nearTrees_[part], device);
        if (part == 1) {
            Geometry reduced;
            if (!BuildFoliageCardLod(mesh.vertices, mesh.indices, reduced.vertices,
                                     reduced.indices))
                throw std::runtime_error("가문비나무 잎의 원거리 메시를 만들지 못했습니다.");
            reduced.Upload(farNeedles_, device);
            std::vector<uint8> pixels;
            int width = 0, height = 0;
            Geometry detail;
            if (!AssetManager::DecodeTextureCpu(Utf8(root / "albedo-1.png"), width, height,
                                                pixels) ||
                width <= 0 || height <= 0 ||
                !BuildFoliageNeedles(mesh.vertices, mesh.indices, pixels, uint32(width),
                                     uint32(height), {}, detail.vertices, detail.indices) ||
                detail.indices.empty())
                throw std::runtime_error("근거리 솔잎 메시를 만들지 못했습니다.");
            detail.Upload(detailNeedles_, device);
        }
        auto& material = nearTreeMaterials_[part];
        material.gpuInstancing = true;
        const auto suffix = std::to_string(part) + ".png";
        material.baseColorTexture = Utf8(root / ("albedo-" + suffix));
        material.normalTexture = Utf8(root / ("normal-" + suffix));
        material.alphaMode = part == 1 ? MaterialAlphaMode::Mask : MaterialAlphaMode::Opaque;
        material.alphaCutoff = .5f;
        material.roughness = .85f;
        material.windAmplitude = .16f;
        if (part == 0 && winter_) {
            auto& branch = material.surface.emplace();
            branch.model = SurfaceModel::Foliage;
            branch.foliageSnow = .58f;
            material.normalScale = .8f;
            branch.indexOfRefraction = 1.43f;
        } else if (part == 0)
            material.albedoColor = {.25f, .23f, .22f, 1};
        if (part == 1) {
            auto& needles = material.surface.emplace();
            needles.model = SurfaceModel::Foliage;
            needles.foliageSnow = winter_ ? .72f : 0.f;
            if (winter_)
                material.normalScale = .6f;
            needles.transmission = .43f;
            needles.indexOfRefraction = 1.43f;
        }
    }
    plants_ = std::move(plants);
}

void Landscape::UpdateWater(GpuDevice& device, double time) {
    if (tarn_ && (!water_.SetTime(time) || !water_.SyncGpu(device) ||
                  !drift_->Advance(water_, time)))
        throw std::runtime_error("빙하호의 수면 갱신에 실패했습니다.");
}

size_t Landscape::Draw(Renderer3D::Context& renderer, const PerspectiveCamera& view,
                       uint32 viewportHeight) {
    const auto camera = view.GetPosition();
    const auto identity = Mat4::Identity();
    size_t triangles = 0;
    if (tarn_) {
        auto material = rock_;
        for (const auto& tile : tiles_) {
            const auto& mesh = tile.range.Detailed(camera) ? tile.fine : tile.coarse;
            ++material.motionInstance;
            renderer.DrawMesh(mesh, identity, material);
            triangles += mesh.GetIndexCount() / 3;
        }
    } else {
        renderer.DrawMesh(ground_, identity, rock_);
        triangles = ground_.GetIndexCount() / 3;
    }
    renderer.DrawMesh(forest_, identity, trees_);
    if (winter_)
        renderer.DrawMeshWithTextures(structure_, identity, metal_,
                                      {.baseColor = &wood_, .normal = &grainNormal_});
    else
        renderer.DrawMesh(structure_, identity, metal_);
    renderer.DrawMesh(glazing_, identity, glass_);
    renderer.DrawMesh(deck_, identity, winter_ ? snowMaterial_ : paving_);
    if (winter_)
        renderer.DrawMeshWithTextures(lights_, identity, lamps_, {.emissive = &glow_});
    else
        renderer.DrawMesh(lights_, identity, lamps_);
    if (tarn_) {
        renderer.DrawMesh(ice_, identity, iceMaterial_);
        renderer.DrawMesh(snow_, identity, snowMaterial_);
        for (size_t i = 0; i < DriftIce::Count; ++i) {
            const auto pose = Mat4::Translate(drift_->Position(i) - Vec3{0, TarnCenter.y, 0});
            renderer.DrawMesh(floe_, pose, iceMaterial_);
            renderer.DrawMesh(frost_, pose, snowMaterial_);
        }
        if (!winter_)
            renderer.DrawMesh(moraine_, identity, moraineMaterial_);
        farTreeCount_ = detailedTreeCount_ = 0;
        for (auto& plant : plants_) {
            const auto center = plant.position + Vec3{0, plant.height * .5, 0};
            plant.lod =
                SelectMeshLod(view, center, plant.height, viewportHeight, std::array{800., 90.})
                    .value_or(MeshLodSelection{});
            farTreeCount_ += plant.lod.level == 2;
            detailedTreeCount_ += plant.lod.level == 0;
        }
        const auto drawTrees = [&](const Mesh3D& mesh, size_t materialIndex, int level) {
            if (!mesh.IsValid())
                return;
            auto material = nearTreeMaterials_[materialIndex];
            for (size_t i = 0; i < plants_.size(); ++i) {
                const auto& plant = plants_[i];
                const auto& lod = plant.lod;
                material.lodTransition = 0;
                if (level == 0) {
                    if (lod.level != 0)
                        continue;
                    material.lodTransition = lod.blend;
                } else if (level == 1) {
                    if (lod.level == 2)
                        continue;
                    if (lod.level == 1)
                        material.lodTransition = lod.blend;
                } else if (level == 2) {
                    if (lod.level == 0 || (lod.level == 1 && !lod.blend))
                        continue;
                    material.lodTransition = -lod.blend;
                }
                material.motionInstance = i + 1;
                renderer.DrawMesh(mesh, plant.model, material);
            }
        };
        drawTrees(nearTrees_[0], 0, -1);
        drawTrees(nearTrees_[1], 1, 1);
        drawTrees(nearTrees_[2], 2, -1);
        drawTrees(farNeedles_, 1, 2);
        drawTrees(detailNeedles_, 1, 0);
        renderer.DrawMesh(water_.GetMesh(), Mat4::Translate(TarnCenter), waterMaterial_);
    }
    return triangles;
}

} // namespace AsterRidge
