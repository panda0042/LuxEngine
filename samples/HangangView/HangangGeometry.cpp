#include "HangangGeometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <random>
#include <stdexcept>

namespace {
using namespace LuxEngine;
constexpr double Tau = 2 * std::numbers::pi;
constexpr Vec4 White{1, 1, 1, 1};

enum Layer {
    Stone,
    Paving,
    Road,
    Steel,
    Glass,
    Gold,
    Hill,
    Warm,
    SoftWarm,
    Cool,
    Red,
    Blue,
    Hull,
    CopperRail,
    PierLight,
    Concrete,
    Timber,
    CoatedSteel,
    WindowAmber,
    WindowDimWarm,
    WindowDimCool,
    Wake,
    Count
};

enum class Facade { Masonry, Office, Terraced, Landmark };

struct Geometry {
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;

    void Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 color, double repeatsX = 1, double repeatsY = 1,
              Vec2 offset = {}) {
        const auto normal = (b - a).Cross(c - a).Normalized();
        const auto first = static_cast<uint32>(vertices.size());
        vertices.insert(vertices.end(),
                        {{a, normal, {offset.x, offset.y + repeatsY}, color},
                         {b, normal, {offset.x + repeatsX, offset.y + repeatsY}, color},
                         {c, normal, {offset.x + repeatsX, offset.y}, color},
                         {d, normal, offset, color}});
        indices.insert(indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }

    void Box(Vec3 center, Vec3 size, Vec4 color = White, double yaw = 0, double textureScale = 1) {
        const Vec3 x{std::cos(yaw), 0, std::sin(yaw)}, z{-std::sin(yaw), 0, std::cos(yaw)};
        const Vec3 u = x * (size.x * .5), v{0, size.y * .5, 0}, w = z * (size.z * .5);
        const auto a = center - u - v - w, b = center + u - v - w;
        const auto c = center + u + v - w, d = center - u + v - w;
        const auto e = a + w * 2, f = b + w * 2, g = c + w * 2, h = d + w * 2;
        Quad(e, f, g, h, color, size.x / textureScale, size.y / textureScale);
        Quad(b, a, d, c, color, size.x / textureScale, size.y / textureScale);
        Quad(a, e, h, d, color, size.z / textureScale, size.y / textureScale);
        Quad(f, b, c, g, color, size.z / textureScale, size.y / textureScale);
        Quad(h, g, c, d, color, size.x / textureScale, size.z / textureScale);
        Quad(a, b, f, e, color, size.x / textureScale, size.z / textureScale);
    }

    void ChamferedBeam(Vec3 center, Vec3 size, double bevel, Vec4 color, Vec2 scale,
                       Vec2 offset = {}) {
        const double x = size.x * .5, y = size.y * .5, z = size.z * .5;
        const std::array<Vec2, 8> profile{{{-y + bevel, -z},
                                           {-y, -z + bevel},
                                           {-y, z - bevel},
                                           {-y + bevel, z},
                                           {y - bevel, z},
                                           {y, z - bevel},
                                           {y, -z + bevel},
                                           {y - bevel, -z}}};
        const auto point = [&](double end, Vec2 corner) {
            return center + Vec3{end, corner.x, corner.y};
        };
        for (std::size_t i = 0; i < profile.size(); ++i) {
            const Vec2 a = profile[i], b = profile[(i + 1) % profile.size()];
            const double span = std::hypot(b.x - a.x, b.y - a.y);
            Quad(point(-x, a), point(x, a), point(x, b), point(-x, b), color, size.x / scale.x,
                 span / scale.y, offset);
        }
        for (int end : {-1, 1}) {
            const Vec3 normal{double(end), 0, 0};
            const auto first = static_cast<uint32>(vertices.size());
            vertices.push_back({point(end * x, {}), normal, offset, color});
            for (const auto corner : profile)
                vertices.push_back({point(end * x, corner),
                                    normal,
                                    {offset.x + corner.y / scale.y, offset.y + corner.x / scale.y},
                                    color});
            for (uint32 i = 0; i < profile.size(); ++i) {
                const uint32 a = first + 1 + i;
                const uint32 b = first + 1 + (i + 1) % static_cast<uint32>(profile.size());
                if (end > 0)
                    indices.insert(indices.end(), {first, b, a});
                else
                    indices.insert(indices.end(), {first, a, b});
            }
        }
    }

    void Ring(Vec3 base, double height, double bottom, double top, Vec4 color, int sides = 16) {
        for (int i = 0; i < sides; ++i) {
            const double a = Tau * i / sides, b = Tau * (i + 1) / sides;
            const Vec3 u{std::cos(a), 0, std::sin(a)}, v{std::cos(b), 0, std::sin(b)};
            const auto upper = base + Vec3{0, height, 0};
            Quad(base + v * bottom, base + u * bottom, upper + u * top, upper + v * top, color);
        }
    }
};

using Batch = std::array<Geometry, Count>;

Material3D Material(Vec4 color, float roughness, float metallic = 0, Vec3 emission = {}) {
    Material3D material;
    material.alphaMode = MaterialAlphaMode::Opaque;
    material.doubleSided = false;
    material.albedoColor = color;
    material.roughness = roughness;
    material.metallic = metallic;
    material.emissive = emission;
    return material;
}

std::string Asset(const std::filesystem::path& parent, const char* file) {
    const auto path = (parent / file).u8string();
    return {path.begin(), path.end()};
}

std::array<Material3D, Count> Materials(const std::filesystem::path& assets) {
    std::array materials{Material({.58f, .58f, .58f, 1}, .72f),
                         Material({.69f, .67f, .63f, 1}, .61f),
                         Material({.47f, .48f, .48f, 1}, .82f),
                         Material({.37f, .41f, .47f, 1}, .31f, .48f),
                         Material({.26f, .34f, .45f, 1}, .21f, .31f),
                         Material({.74f, .54f, .26f, 1}, .23f, .50f),
                         Material({.22f, .27f, .24f, 1}, .84f),
                         Material({.82f, .57f, .31f, 1}, .42f, 0, {1.5, .72, .31}),
                         Material({.69f, .55f, .38f, 1}, .44f, 0, {.51, .27, .12}),
                         Material({.61f, .73f, .78f, 1}, .32f, 0, {.57, .82, 1.12}),
                         Material({.72f, .1f, .08f, 1}, .32f, 0, {2.1, .15, .07}),
                         Material({.44f, .48f, .85f, 1}, .33f, 0, {.46, .59, 1.9}),
                         Material({.62f, .69f, .74f, 1}, .31f, .12f),
                         Material({.61f, .39f, .23f, 1}, .38f, .21f, {.35, .16, .076}),
                         Material({.33f, .48f, .60f, 1}, .46f, .08f, {.09, .21, .34}),
                         Material(White, .86f),
                         Material(White, .67f),
                         Material({.36f, .42f, .47f, 1}, .46f, .16f),
                         Material({.78f, .56f, .36f, 1}, .44f, 0, {.94, .44, .20}),
                         Material({.52f, .44f, .33f, 1}, .51f, 0, {.21, .105, .047}),
                         Material({.54f, .65f, .73f, 1}, .48f, 0, {.22, .39, .57}),
                         Material({.32, .48, .57, .76}, .95f, 0, {.025, .047, .065})};
    materials[Wake].alphaMode = MaterialAlphaMode::Blend;
    for (const auto layer : {Paving, Road}) {
        auto& material = materials[layer];
        const auto path = assets / (layer == Paving ? "RockyGravel" : "FrontierAsphalt");
        material.baseColorTexture = Asset(path, "albedo.jpg");
        material.normalTexture = Asset(path, "normal.png");
        material.roughnessTexture = Asset(path, "roughness.png");
        material.normalScale = layer == Paving ? .32f : .48f;
        material.specularAntialiasing = true;
    }
    const auto applyMaps = [&](Layer layer, const char* base, const char* normal,
                               const char* roughness, float normalScale) {
        auto& material = materials[layer];
        const auto path = assets / "HangangView";
        material.baseColorTexture = Asset(path, base);
        material.normalTexture = Asset(path, normal);
        material.roughnessTexture = Asset(path, roughness);
        material.normalScale = normalScale;
        material.specularAntialiasing = true;
    };
    applyMaps(Concrete, "concrete-albedo.png", "concrete-normal.png", "concrete-roughness.png",
              .62f);
    applyMaps(Timber, "wood-albedo.png", "wood-normal.png", "wood-roughness.png", .74f);
    return materials;
}

class Layout {
public:
    void Waterfront() {
        city[Stone].Box({0, -4.9, -76}, {540, 1.6, 201}, {.34f, .43f, .43f, 1});
        city[Concrete].Box({0, .3, -145}, {527, 2.1, 19}, {.54f, .56f, .57f, 1}, 0, 2.0);
        city[Road].Box({0, 1.44, -147}, {500, .16, 14}, White, 0, 2.6);
        city[Paving].Box({0, 1.05, 36}, {276, 2.1, 13.8}, {.69f, .76f, .81f, 1}, 0, 1.6);
        for (int stair = 0; stair < 4; ++stair)
            city[Concrete].Box({0, .25 * stair, 24.8 + stair * .92}, {272, .38 + .5 * stair, 1.55},
                               {.62f, .64f, .65f, 1}, 0, 1.75);
        Promenade();
        for (int i = -49; i <= 49; ++i) {
            const double x = i * 4.67;
            city[Steel].Box({x, 2.3, -136.4}, {.07, 1.6, .07});
            city[i % 4 ? Warm : Cool].Box({x, 3.12, -136.45}, {.19, .09, .13});
        }
    }

    void Skyline() {
        for (int k = 0; k < 2; ++k) {
            for (int i = 0; i < 72; ++i) {
                const double x = -235 + i * 6.6 + Range(-2, 2);
                const double depth = -175 - k * 29 + Range(-8, 8);
                const double cluster = std::pow(std::max(0., std::sin(x * .055 + 1.1)), 1.5);
                const auto height = Range(7, 26) + cluster * Range(5, 32) + k * 3;
                if (x > 38 && x < 95 && k == 0)
                    continue;
                const auto facade =
                    i % 4 == 0 ? Facade::Masonry : (i % 3 == 0 ? Facade::Terraced : Facade::Office);
                Building(x, depth, Range(4, 7), Range(5, 11), height, facade);
            }
        }
        for (int i = 0; i < 16; ++i)
            Building(-131 + 9.6 * i, -154 + Range(-2, 3), Range(6.1, 8.2), Range(5, 8),
                     Range(10, 22), i % 3 ? Facade::Masonry : Facade::Terraced);

        Building(54, -169, 13.3, 11, 65, Facade::Landmark);
        city[Gold].Box({54, 70, -169}, {12.7, 2.6, 10.7});
        city[Warm].Box({54, 71.37, -169}, {12.75, .10, 10.7});
        city[Steel].Box({56.2, 74.6, -170.5}, {.2, 6, .2});
        city[Red].Box({56.2, 77.65, -170.5}, {.31, .35, .31});
        Building(82, -197, 10.8, 9.4, 52, Facade::Office);
        Building(97, -203, 10.3, 9.6, 44, Facade::Terraced);
        for (int i = 0; i < 4; ++i) {
            city[Glass].Box({82 - i * .6, 54 + i * 1.45, -197}, {7.8 - i, 1.6, 7.8 - i});
            city[Cool].Box({82 - i * .6, 54.7 + i * 1.45, -193.1 - i * .5}, {7.8 - i, .12, .08});
        }
        Hills(-254, 23, {.42f, .49f, .63f, 1});
        Hills(-315, 36, {.51f, .57f, .69f, 1});
        Tower(-81, -259, 27.7);
    }

    void Bridge() {
        const Vec3 start{-76, 0, 10}, end{34, 0, -140};
        const auto direction = (end - start).Normalized();
        const Vec3 across{-direction.z, 0, direction.x};
        const auto yaw = std::atan2(direction.z, direction.x);
        const auto length = std::sqrt((end - start).Dot(end - start));
        const auto location = [&](double s, double y, double lateral) {
            return start + direction * s + across * lateral + Vec3{0, y, 0};
        };
        const auto part = [&](Layer layer, double s, double y, double lateral, Vec3 size,
                              Vec4 color = White) {
            city[layer].Box(location(s, y, lateral), size, color, yaw);
        };
        part(Concrete, length * .5, 6.1, 0, {length, 1.04, 10.2}, {.56f, .63f, .71f, 1});
        part(Steel, length * .5, 5.35, 0, {length, .49, 8.4});
        part(Road, length * .5, 6.73, 0, {length, .20, 8.4});
        for (double side : {-1, 1}) {
            part(Concrete, length * .5, 6.76, side * 4.56, {length, .28, 1.01});
            part(Steel, length * .5, 7.53, side * 4.99, {length, .16, .17});
            part(CopperRail, length * .5, 7.365, side * 5.045, {length - .6, .18, .108});
            part(Steel, length * .5, 7.12, side * 4.99, {length, .08, .10});
            part(Steel, length * .5, 6.53, side * 5.095, {length, .23, .18}, {.67f, .73f, .79f, 1});
            part(SoftWarm, length * .5, 6.35, side * 5.116, {length - 2.2, .073, .038},
                 {.85f, .76f, .63f, 1});
        }
        int pier = 0;
        for (double s = 15; s < length - 10; s += 22, ++pier) {
            part(Concrete, s, 1.41, 0, {2.4, 8.1, 2.9}, {.56f, .61f, .68f, 1});
            part(Concrete, s, 4.88, 0, {3.8, .81, 7.6}, {.59f, .65f, .72f, 1});
            part(Concrete, s, 4.38, 0, {2.78, .31, 3.14}, {.60f, .66f, .73f, 1});
            for (double side : {-1, 1}) {
                const auto layer = pier % 3 == 1 ? PierLight : SoftWarm;
                part(layer, s, 4.48, side * 2.76, {3.0, .041, 1.64});
                if (pier % 2) {
                    part(Steel, s, 3.71, side * 1.48, {1.37, .84, .14});
                    part(PierLight, s, 3.71, side * 1.56, {1.19, .65, .06});
                }
            }
        }
        for (double s = 1; s < length; s += 2.35) {
            for (double side : {-1, 1})
                part(Steel, s, 7.17, side * 4.99, {.085, .78, .086});
            if (static_cast<int>(s / 2.35) % 5 == 0) {
                const double side = (static_cast<int>(s / 2.35) % 2) ? -1 : 1;
                part(Steel, s, 8.74, side * 4.7, {.096, 3.69, .095});
                part(Steel, s, 10.55, side * 4, {.15, .10, 1.7});
                part(Warm, s, 10.49, side * 3.36, {.52, .07, .27});
            }
            if (static_cast<int>(s / 2.35) % 4 == 0)
                part(Stone, s, 6.844, 0, {1.42, .009, .08}, {.77f, .70f, .37f, 1});
        }
        for (int i = 0; i < 38; ++i) {
            const double s = Range(7, length - 8);
            const double lane = (i % 2 ? 1 : -1) * (i % 3 ? 1.2 : 3.06);
            const double facing = lane > 0 ? 1 : -1;
            const auto paint = static_cast<float>(Range(.57, .95));
            part(Hull, s, 7.12, lane, {2.6, .44, 1.1}, {paint, .66f, .73f, 1});
            part(Glass, s - .14 * facing, 7.43, lane, {1.23, .32, .91});
            for (double offset : {-.37, .37}) {
                part(Red, s - 1.314 * facing, 7.15, lane + offset, {.043, .07, .16});
                part(Cool, s + 1.314 * facing, 7.15, lane + offset, {.043, .07, .16});
            }
        }
    }

    void Ferry() {
        constexpr std::array hull{Vec2{-6.5, 1.64}, Vec2{-5.4, 2.14}, Vec2{3.65, 2.16},
                                  Vec2{5.7, 1.46}, Vec2{7.05, .10}};
        const auto hullBand = [&](Layer layer, double bottom, double top, double inset,
                                  Vec4 color) {
            auto& geometry = boat[layer];
            const double lowerLength = layer == Hull ? 1 : .96;
            for (std::size_t i = 1; i < hull.size(); ++i) {
                const auto a = hull[i - 1], b = hull[i];
                const Vec3 p{a.x, top, a.y}, q{b.x, top, b.y};
                const Vec3 r{b.x * lowerLength, bottom, b.y * inset};
                const Vec3 s{a.x * lowerLength, bottom, a.y * inset};
                geometry.Quad(s, r, q, p, color);
                geometry.Quad({r.x, r.y, -r.z}, {s.x, s.y, -s.z}, {p.x, p.y, -p.z},
                              {q.x, q.y, -q.z}, color);
                if (layer == Hull)
                    geometry.Quad(p, q, {q.x, q.y, -q.z}, {p.x, p.y, -p.z}, color);
            }
            const auto first = hull.front(), last = hull.back();
            geometry.Quad({first.x * lowerLength, bottom, -first.y * inset},
                          {first.x * lowerLength, bottom, first.y * inset}, {first.x, top, first.y},
                          {first.x, top, -first.y}, color);
            geometry.Quad({last.x * lowerLength, bottom, last.y * inset},
                          {last.x * lowerLength, bottom, -last.y * inset}, {last.x, top, -last.y},
                          {last.x, top, last.y}, color);
        };
        hullBand(Steel, -.25, .19, .79, {.36f, .47f, .63f, 1});
        hullBand(Hull, .19, .74, 1, {.83f, .87f, .94f, 1});
        boat[Hull].Box({-.48, 1.27, 0}, {8.8, 1.06, 3.32});
        boat[Glass].Box({.15, 2.09, 0}, {6.3, .67, 2.91});
        boat[Hull].Box({.15, 2.51, 0}, {6.85, .17, 3.24});
        boat[Steel].Box({1.84, 2.98, 0}, {.08, .85, .08});
        boat[Red].Box({1.84, 3.43, 0}, {.1, .12, .1});
        for (double side : {-1, 1}) {
            boat[Cool].Box({-.87, .65, side * 2.163}, {9.0, .041, .037});
            boat[SoftWarm].Box({-.25, 1.78, side * 1.692}, {8.87, .036, .044});
            for (int i = -4; i <= 4; ++i)
                boat[Warm].Box({i * .84 - .45, 1.44, side * 1.671}, {.63, .39, .019});
        }
        auto& wake = boat[Wake];
        for (double side : {-1, 1}) {
            const auto point = [side](double t, double edge) {
                return Vec3{-6.3 - 19 * t, .065,
                            side * (1.26 + 5.4 * t + .19 * std::sin(t * 12) +
                                    edge * (.40 + .55 * t))};
            };
            const auto opacity = [](double t) {
                return .47 * std::min(1., t * 9) * (1 - t) * (1 - .65 * t);
            };
            constexpr int segments = 16;
            for (int i = 0; i < segments; ++i) {
                const double first = double(i) / segments, last = double(i + 1) / segments;
                for (double flank : {-1, 1}) {
                    const double begin = side * flank < 0 ? flank : 0;
                    const double end = side * flank < 0 ? 0 : flank;
                    wake.Quad(point(first, begin), point(last, begin), point(last, end),
                              point(first, end), White);
                    const auto start = wake.vertices.size() - 4;
                    wake.vertices[start].color.w = begin == 0 ? opacity(first) : 0;
                    wake.vertices[start + 1].color.w = begin == 0 ? opacity(last) : 0;
                    wake.vertices[start + 2].color.w = end == 0 ? opacity(last) : 0;
                    wake.vertices[start + 3].color.w = end == 0 ? opacity(first) : 0;
                }
            }
        }
    }

    Batch city, boat;

private:
    void Promenade() {
        constexpr double waterEdge = 29.45;
        constexpr double grade = 2.1;
        constexpr Vec4 anodized{.48f, .57f, .66f, 1};
        for (int section = -63; section <= 63; ++section) {
            const int tint = (section * section + 7 * section + 17) % 11;
            const float tone = .69f + .017f * float(tint);
            const double x = section * 2.14, offset = section * .381;
            city[Concrete].ChamferedBeam({x, grade + .051, waterEdge}, {2.128, .106, .76}, .023,
                                         {tone, tone * 1.02f, tone * 1.08f, 1}, {1.82, 1.82},
                                         {offset, .64 * offset});
        }
        city[Steel].Box({0, grade + .018, waterEdge + .51}, {272, .036, .038}, anodized);
        for (double z : {31.45, 32.45, 36.9}) {
            city[Concrete].Box({0, grade + .008, z}, {264, .016, .056}, {.37f, .45f, .51f, 1});
        }
        for (int row = 0; row < 8; ++row) {
            const double z = 30.04 + row * .46;
            for (int i = -31; i <= 47; ++i) {
                const double x = i * 1.30 + (row % 2) * .65;
                const float tint =
                    .72f + .04f * static_cast<float>((i * i + i * row + row * row) % 5);
                city[Paving].Quad(
                    {x - .639, grade + .012, z + .22}, {x + .639, grade + .012, z + .22},
                    {x + .639, grade + .012, z - .22}, {x - .639, grade + .012, z - .22},
                    {tint * .91f, tint * .98f, tint, 1}, .80, .29);
            }
        }
        const auto rail = [&](double first, double last) {
            for (double x = first; x < last; x += 1.7) {
                city[CoatedSteel].Box({x, grade + .52, waterEdge}, {.082, .93, .12}, anodized);
                city[CoatedSteel].Box({x, grade + .11, waterEdge}, {.25, .067, .25}, anodized);
            }
            const double center = (first + last) * .5;
            const double length = last - first + .10;
            city[CoatedSteel].ChamferedBeam({center, grade + 1.01, waterEdge}, {length, .079, .13},
                                            .016, {.77f, .82f, .88f, 1}, {2.0, .12});
            city[CoatedSteel].Box({center, grade + .72, waterEdge}, {length, .041, .052}, anodized);
            city[CoatedSteel].Box({center, grade + .38, waterEdge}, {length, .043, .064}, anodized);
        };
        rail(-119, 15.8);
        rail(24.2, 119);
        for (int i = -11; i <= 10; ++i) {
            const double x = 13.95 + i * 10.8;
            const double z = waterEdge + .73;
            city[Steel].Ring({x, grade, z}, .36, .146, .104, anodized, 8);
            city[Steel].Ring({x, grade + .32, z}, 2.77, .066, .044, anodized, 8);
            city[Steel].Box({x, grade + 3.10, z + .29}, {.13, .073, .72}, anodized);
            city[Steel].Box({x, grade + 3.05, z + .62}, {.31, .12, .51}, anodized);
            city[Warm].Box({x, grade + 2.979, z + .64}, {.265, .033, .45});
        }
        for (int i = -85; i <= 85; ++i) {
            const double x = 1.35 * i;
            city[Steel].Box({x, grade + .020, 30.94}, {.31, .035, .106}, anodized);
            city[SoftWarm].Box({x, grade + .035, 30.94}, {.235, .016, .037});
        }
        for (double x : {-14.7, -1.9, 15.5, 24.95, 41.2, 54.0, 66.8}) {
            constexpr double z = 31.36;
            for (double end : {-1.03, 1.03}) {
                city[CoatedSteel].Box({x + end, grade + .045, z}, {.165, .09, .52}, anodized);
                for (double foot : {-.18, .18})
                    city[CoatedSteel].ChamferedBeam({x + end, grade + .256, z + foot},
                                                    {.106, .37, .085}, .014, anodized, {1.0, 1.0});
                city[CoatedSteel].Box({x + end, grade + .438, z}, {.124, .04, .50}, anodized);
                city[CoatedSteel].Box({x + end, grade + .65, z + .25}, {.075, .47, .084}, anodized);
            }
            const auto slat = [&](int id, double y, double depth, double height, double width) {
                const double variation = x * .311 + id * .427;
                const float tone = .86f + .045f * static_cast<float>((id * 7) % 4);
                city[Timber].ChamferedBeam({x, grade + y, z + depth}, {2.51, height, width}, .010,
                                           {tone, tone * .96f, tone * .90f, 1}, {2.06, .11},
                                           {variation, variation * .59});
            };
            for (int i = -2; i <= 2; ++i)
                slat(i + 2, .48, i * .105, .061, .09);
            for (int i = 0; i < 3; ++i)
                slat(i + 5, .61 + i * .097, .27 + i * .023, .079, .049);
        }
    }

    double Range(double low, double high) {
        return low + (high - low) * std::generate_canonical<double, 32>(random_);
    }

    double Detail() {
        return std::generate_canonical<double, 32>(detailRandom_);
    }

    void Roof(double x, double y, double z, double width, double depth, double height,
              Facade facade, Vec4 tint) {
        const bool landmark = facade == Facade::Landmark;
        const double rim = facade == Facade::Office ? .18 : .35;
        city[landmark ? Gold : Steel].Box({x, y + rim * .5, z}, {width + .16, rim, depth + .16},
                                          tint);
        if (landmark)
            return;
        const double setback = (Detail() - .5) * width * .38;
        const double ventHeight = .44 + Detail() * .87;
        const Vec3 housing{x + setback, y + rim + ventHeight * .5, z - depth * .11};
        city[facade == Facade::Office ? Steel : Stone].Box(
            housing, {width * .43, ventHeight, depth * .42}, tint);
        if (facade == Facade::Terraced)
            city[Glass].Box({x - setback, y + rim + .32, z + depth * .25},
                            {width * .28, .64, depth * .18}, tint);
        if (height > 32 && Detail() < .58) {
            const double antenna = 1.1 + Detail() * 2.4;
            const double tipY = y + rim + ventHeight + antenna;
            city[Steel].Box({housing.x, tipY - antenna * .5, housing.z}, {.073, antenna, .073});
            city[Red].Box({housing.x, tipY, housing.z}, {.15, .13, .15});
        } else if (height > 20 && Detail() < .28) {
            city[SoftWarm].Box({housing.x, housing.y, housing.z + depth * .211},
                               {width * .21, .12, .03});
        }
    }

    void Building(double x, double z, double width, double depth, double height, Facade facade) {
        const bool masonry = facade == Facade::Masonry;
        const bool terraced = facade == Facade::Terraced;
        const bool landmark = facade == Facade::Landmark;
        const Layer structure = landmark ? Gold : (masonry || terraced ? Stone : Glass);
        const float shade = .66f + static_cast<float>(Detail()) * .34f;
        const Vec4 tint = masonry ? Vec4{shade, shade * .84f, shade * .72f, 1}
                                  : Vec4{shade * .76f, shade * .88f, shade, 1};
        constexpr double base = 1.4;
        const int floors = std::max(2, int(height / (masonry ? 2.88 : 2.51)));
        const int upperFloors = terraced ? std::max(1, floors / 4) : 0;
        const int mainFloors = floors - upperFloors;
        const double f = height / floors;
        const double side = x < 22 ? 1 : -1;
        const auto tower = [&](double level, int count, double span, double length) {
            const double rise = count * f;
            const double top = level + rise;
            const double left = x - span * .5, right = x + span * .5;
            const double face = z + length * .5, back = z - length * .5;
            const double paneSide = x + side * span * .5, wallSide = x - side * span * .5;
            const double firstDepth = -length * .5, lastDepth = length * .5;
            const double from = z - side * lastDepth, to = z - side * firstDepth;
            const int bays = std::max(2, int(span / (masonry ? 1.28 : 1.85)));
            const int sideBays = std::max(2, int(length / 2.35));
            const double bay = span / bays, panelDepth = length / sideBays;
            const double halfW = bay * (masonry ? .255 : (landmark ? .31 : .445));
            const double halfH = f * (masonry ? .29 : (landmark ? .36 : .22));
            const auto frontPanel = [&](Layer layer, double a, double b, double low, double high,
                                        Vec4 color) {
                city[layer].Quad({a, low, face}, {b, low, face}, {b, high, face}, {a, high, face},
                                 color);
            };
            const auto sidePanel = [&](Layer layer, double a, double b, double low, double high) {
                const double first = z + (side > 0 ? b : a), last = z + (side > 0 ? a : b);
                city[layer].Quad({paneSide, low, first}, {paneSide, low, last},
                                 {paneSide, high, last}, {paneSide, high, first}, tint);
            };
            auto& wall = city[structure];
            wall.Quad({right, level, back}, {left, level, back}, {left, top, back},
                      {right, top, back}, tint);
            wall.Quad({left, top, face}, {right, top, face}, {right, top, back}, {left, top, back},
                      tint);
            wall.Quad({left, level, back}, {right, level, back}, {right, level, face},
                      {left, level, face}, tint);
            wall.Quad({wallSide, level, from}, {wallSide, level, to}, {wallSide, top, to},
                      {wallSide, top, from}, tint);
            double frontSill = level, sideSill = level;
            for (int floor = 0; floor < count; ++floor) {
                const double y = level + (floor + .53) * f;
                const double frontLow = y - halfH, frontHigh = y + halfH;
                const double sideLow = y - .53, sideHigh = y + .53;
                const bool occupied = Detail() < (masonry ? .61 : .50);
                const double warmChance = occupied ? .42 : .14;
                const double brightChance = warmChance * (landmark ? .53 : .29);
                const auto window = [&] {
                    const double light = Detail();
                    if (light < brightChance * .57)
                        return Warm;
                    if (light < brightChance)
                        return WindowAmber;
                    if (light < warmChance * .85)
                        return SoftWarm;
                    if (light < warmChance)
                        return WindowDimWarm;
                    const double coolChance = masonry ? .035 : .15;
                    if (light < warmChance + coolChance * .48)
                        return Cool;
                    return light < warmChance + coolChance ? WindowDimCool : Glass;
                };
                if (masonry || terraced || floor % 3 == 0) {
                    city[masonry ? Stone : Steel].Box(
                        {x, y - f * .43, face + .02},
                        {span + .03, masonry ? .14 : .082, masonry ? .19 : .061}, tint);
                }
                frontPanel(structure, left, right, frontSill, frontLow, tint);
                double frontEdge = left;
                for (int j = 0; j < bays; ++j) {
                    const double across = left + (j + .5) * bay;
                    const double a = across - halfW, b = across + halfW;
                    const auto layer = window();
                    const float contrast = .42f + static_cast<float>(Detail()) * .42f;
                    const Vec4 glazing{contrast * .83f, contrast * .91f, contrast, 1};
                    frontPanel(structure, frontEdge, a, frontLow, frontHigh, tint);
                    if (layer != Glass && contrast < .52f) {
                        const double blindEdge = y + (contrast - .44) * f;
                        frontPanel(layer, a, b, frontLow, blindEdge, glazing);
                        frontPanel(Glass, a, b, blindEdge, frontHigh,
                                   {glazing.x * .86f, glazing.y * .90f, glazing.z, 1});
                    } else {
                        frontPanel(layer, a, b, frontLow, frontHigh, glazing);
                    }
                    frontEdge = b;
                }
                frontPanel(structure, frontEdge, right, frontLow, frontHigh, tint);
                frontSill = frontHigh;
                sidePanel(structure, firstDepth, lastDepth, sideSill, sideLow);
                double sideEdge = firstDepth;
                for (int j = 0; j < sideBays; ++j) {
                    const double mid = firstDepth + (j + .5) * panelDepth;
                    const double a = mid - panelDepth * .30, b = mid + panelDepth * .30;
                    sidePanel(structure, sideEdge, a, sideLow, sideHigh);
                    sidePanel(window(), a, b, sideLow, sideHigh);
                    sideEdge = b;
                }
                sidePanel(structure, sideEdge, lastDepth, sideLow, sideHigh);
                sideSill = sideHigh;
            }
            frontPanel(structure, left, right, frontSill, top, tint);
            sidePanel(structure, firstDepth, lastDepth, sideSill, top);
            if (landmark || masonry) {
                for (int j = 1; j < bays; ++j)
                    city[landmark ? Gold : Stone].Box(
                        {x - span * .5 + j * bay, level + rise * .5, face + .042},
                        {masonry ? .095 : .074, rise, .078}, tint);
            }
        };
        tower(base, mainFloors, width, depth);
        if (upperFloors) {
            const double terrace = base + mainFloors * f;
            city[Stone].Box({x, terrace, z}, {width + .18, .19, depth + .18}, tint);
            tower(terrace, upperFloors, width * .76, depth * .74);
        }
        Roof(x, base + height, z, terraced ? width * .76 : width, terraced ? depth * .74 : depth,
             height, facade, tint);
    }

    void Hills(double z, double height, Vec4 tint) {
        const auto hill = [&](double x) {
            return height + height * .33 * std::sin(x * .019 + z * .026) +
                   height * .21 * std::cos(x * .041) + 8 * std::exp(-std::pow((x + 81) / 42, 2));
        };
        for (int i = -65; i < 65; ++i) {
            const auto x = i * 5., next = x + 5;
            city[Hill].Quad({x, -1, z + 25}, {next, -1, z + 25}, {next, hill(next), z},
                            {x, hill(x), z}, tint);
            city[Hill].Quad({x, hill(x), z}, {next, hill(next), z}, {next, 0, z - 37},
                            {x, 0, z - 37}, tint);
        }
    }

    void Tower(double x, double z, double y) {
        const auto point = [&](double height) { return Vec3{x, y + height, z}; };
        city[Stone].Ring(point(-4), 29, 2.1, 1.3, {.60f, .52f, .51f, 1});
        city[Steel].Ring(point(25), 1.8, 1.5, 5.05, White, 28);
        city[Warm].Ring(point(26.8), .76, 5.05, 5.01, {.87f, .65f, .49f, 1}, 28);
        city[Glass].Ring(point(27.56), 3.0, 5.01, 4.81, White, 28);
        city[Blue].Ring(point(30.56), .55, 4.81, 4.7, {.8f, .73f, 1, 1}, 28);
        city[Steel].Ring(point(31.11), 2.6, 4.69, 1.15, White, 28);
        city[Red].Ring(point(33.71), 5.3, .65, .23, {.70f, .66f, .60f, 1});
        city[Warm].Ring(point(39.01), 2.4, .24, .075, {.72f, .67f, .60f, 1});
    }

    std::mt19937 random_{0x48414e};
    std::mt19937 detailRandom_{0x53454f55};
};
} // namespace

void HangangGeometry::Upload(LuxEngine::GpuDevice& device, const std::filesystem::path& assets) {
    Layout layout;
    layout.Waterfront();
    layout.Skyline();
    layout.Bridge();
    layout.Ferry();
    const auto materials = Materials(assets);
    const auto upload = [&](const Batch& geometries, bool ferry) {
        for (std::size_t i = 0; i < geometries.size(); ++i) {
            const auto& geometry = geometries[i];
            if (geometry.indices.empty())
                continue;
            auto& surface = surfaces_.emplace_back();
            surface.motionId = ferry ? i + 1 : 0;
            surface.material = materials[i];
            if (!surface.mesh.Upload(&device, geometry.vertices, geometry.indices))
                throw std::runtime_error("한강 장면 메시를 GPU에 올리지 못했습니다.");
        }
    };
    upload(layout.city, false);
    upload(layout.boat, true);
}

void HangangGeometry::Draw(LuxEngine::Renderer3D::Context& renderer, double seconds) const {
    const double phase = seconds * .063;
    const double forward = std::sin(phase), across = std::cos(phase);
    const auto ferry = Mat4::Translate({-4 + 54 * forward, .042 * std::sin(seconds * 2.4),
                                        -46 + 12 * (across - 1)}) *
                       Mat4::RotateY(std::atan2(12 * forward, 54 * across));
    const auto identity = Mat4::Identity();
    for (const auto& surface : surfaces_) {
        if (surface.motionId)
            renderer.DrawMeshInstance(surface.mesh, ferry, surface.material, surface.motionId);
        else
            renderer.DrawMesh(surface.mesh, identity, surface.material);
    }
}

void HangangGeometry::Release() {
    surfaces_.clear();
}
