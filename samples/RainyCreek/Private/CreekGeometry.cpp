#include <RainyCreek/CreekGeometry.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace RainyCreek {
namespace {
namespace le = LuxEngine;

constexpr float HalfWidth = 18.0f;
constexpr float HalfLength = 22.0f;
constexpr float StreamHalfWidth = 1.15f;
constexpr float TwoPi = std::numbers::pi_v<float> * 2.0f;
constexpr unsigned RainDropCount = 350;
constexpr std::uint32_t RainSeed = 0x71a39c2du;

float SmoothStep(float value) {
    value = std::clamp(value, 0.0f, 1.0f);
    return value * value * (3.0f - 2.0f * value);
}

float PhaseAngle(unsigned phase, unsigned phaseCount) {
    if (phaseCount == 0)
        throw std::invalid_argument("애니메이션 단계 수는 1 이상이어야 합니다.");
    return static_cast<float>(phase % phaseCount) / static_cast<float>(phaseCount) * TwoPi;
}

le::Vec3 Normal(float x, float y, float z) {
    const float length = std::sqrt(x * x + y * y + z * z);
    if (length < 1e-8f)
        return {0.0f, 1.0f, 0.0f};
    return {x / length, y / length, z / length};
}

le::Vec3 FaceNormal(const le::Vec3& a, const le::Vec3& b, const le::Vec3& c) {
    const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
    const float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
    return Normal(uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx);
}

void Quad(CpuMesh& mesh, const std::array<le::Vec3, 4>& positions) {
    const auto first = static_cast<le::uint32>(mesh.vertices.size());
    const auto normal = FaceNormal(positions[0], positions[1], positions[2]);
    const std::array<le::Vec2, 4> uvs{{{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}}};
    for (size_t i = 0; i < positions.size(); ++i)
        mesh.vertices.push_back({positions[i], normal, uvs[i]});
    for (const auto index : {0u, 1u, 2u, 0u, 2u, 3u})
        mesh.indices.push_back(first + index);
}

void Triangle(CpuMesh& mesh, const std::array<le::Vec3, 3>& positions) {
    const auto normal = FaceNormal(positions[0], positions[1], positions[2]);
    for (size_t i = 0; i < positions.size(); ++i) {
        mesh.indices.push_back(static_cast<le::uint32>(mesh.vertices.size()));
        mesh.vertices.push_back(
            {positions[i], normal, {static_cast<float>(i == 1), static_cast<float>(i == 2)}});
    }
}

void Box(CpuMesh& mesh, float halfX, float bottom, float top, float halfZ) {
    Quad(mesh, {{{-halfX, bottom, halfZ},
                 {halfX, bottom, halfZ},
                 {halfX, top, halfZ},
                 {-halfX, top, halfZ}}});
    Quad(mesh, {{{halfX, bottom, -halfZ},
                 {-halfX, bottom, -halfZ},
                 {-halfX, top, -halfZ},
                 {halfX, top, -halfZ}}});
    Quad(mesh, {{{halfX, bottom, halfZ},
                 {halfX, bottom, -halfZ},
                 {halfX, top, -halfZ},
                 {halfX, top, halfZ}}});
    Quad(mesh, {{{-halfX, bottom, -halfZ},
                 {-halfX, bottom, halfZ},
                 {-halfX, top, halfZ},
                 {-halfX, top, -halfZ}}});
    Quad(
        mesh,
        {{{-halfX, top, halfZ}, {halfX, top, halfZ}, {halfX, top, -halfZ}, {-halfX, top, -halfZ}}});
    Quad(mesh, {{{-halfX, bottom, -halfZ},
                 {halfX, bottom, -halfZ},
                 {halfX, bottom, halfZ},
                 {-halfX, bottom, halfZ}}});
}

void Timber(CpuMesh& mesh, double length, double thickness, double width, const le::Vec3& origin,
            double slope, const le::Vec4& color) {
    CpuMesh section;
    Box(section, static_cast<float>(length * .5), static_cast<float>(-thickness * .5),
        static_cast<float>(thickness * .5), static_cast<float>(width * .5));
    const double cosine = std::cos(slope), sine = std::sin(slope);
    const auto rotate = [&](const le::Vec3& value) {
        return le::Vec3{value.x * cosine - value.y * sine, value.x * sine + value.y * cosine,
                        value.z};
    };
    const auto first = static_cast<le::uint32>(mesh.vertices.size());
    for (auto vertex : section.vertices) {
        vertex.position = origin + rotate(vertex.position);
        vertex.normal = rotate(vertex.normal);
        vertex.color = color;
        mesh.vertices.push_back(vertex);
    }
    for (const auto index : section.indices)
        mesh.indices.push_back(first + index);
}

void Cylinder(CpuMesh& mesh, float radius, float bottom, float top) {
    constexpr unsigned sides = 12;
    for (unsigned i = 0; i < sides; ++i) {
        const float a = TwoPi * static_cast<float>(i) / static_cast<float>(sides);
        const float b = TwoPi * static_cast<float>(i + 1) / static_cast<float>(sides);
        const le::Vec3 p{radius * std::cos(a), bottom, radius * std::sin(a)};
        const le::Vec3 q{radius * std::cos(b), bottom, radius * std::sin(b)};
        Quad(mesh, {{{q.x, bottom, q.z}, {p.x, bottom, p.z}, {p.x, top, p.z}, {q.x, top, q.z}}});
        Triangle(mesh, {{{0.0f, top, 0.0f}, {q.x, top, q.z}, {p.x, top, p.z}}});
        Triangle(mesh, {{{0.0f, bottom, 0.0f}, p, q}});
    }
}

float Random(std::uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state >> 8) / 16777216.0f;
}

struct RainDrop {
    float x, z, start, length, width;
};

RainDrop NextRainDrop(std::uint32_t& random) {
    return {(Random(random) * 2.f - 1.f) * (HalfWidth - .1f),
            (Random(random) * 2.f - 1.f) * (HalfLength - .1f), Random(random),
            .16f + Random(random) * .17f, .0045f + Random(random) * .0025f};
}

void AppendRainStreak(CpuMesh& mesh, const RainDrop& drop, double bottom, double top) {
    constexpr float leanX = .035f, leanZ = .012f;
    const float x = drop.x, z = drop.z, width = drop.width;
    Quad(mesh, {{{x - width, bottom, z},
                 {x + width, bottom, z},
                 {x + leanX + width, top, z + leanZ},
                 {x + leanX - width, top, z + leanZ}}});
    Quad(mesh, {{{x, bottom, z + width},
                 {x, bottom, z - width},
                 {x + leanX, top, z + leanZ - width},
                 {x + leanX, top, z + leanZ + width}}});
}

float SurfaceHeight(float x, float z) {
    const float ground = TerrainHeight(x, z);
    return std::abs(x - StreamCenter(z)) < StreamHalfWidth ? std::max(ground, WaterHeight() + .012f)
                                                           : ground;
}

float ForestFloor(float x, float z) {
    const float distance = std::max(std::abs(x) - HalfWidth, std::abs(z) - HalfLength);
    const float ridges =
        1.25f + .83f * std::sin(x * .16f - z * .09f) + .70f * std::cos(x * .115f + z * .17f);
    return TerrainHeight(x, z) + SmoothStep(distance / 8.f) * ridges;
}

void Canopy(CpuMesh& mesh, const le::Vec3& origin, float height, float breadth, float tint,
            std::uint32_t& random) {
    auto shape = random;
    Random(random);
    const float leanX = (Random(shape) - .5f) * .077f;
    const float leanZ = (Random(shape) - .5f) * .077f;
    const auto axis = [&](float offset) {
        return le::Vec3{offset * leanX, offset, offset * leanZ} + origin;
    };
    const auto bark = mesh.vertices.size();
    Timber(mesh, .037f * height, .946f * height, .037f * height,
           origin + le::Vec3{0, .473f * height, 0}, 0, {.082f, .063f, .046f, 1});
    for (size_t i = bark; i < mesh.vertices.size(); ++i) {
        auto& position = mesh.vertices[i].position;
        const float offset = static_cast<float>(position.y - origin.y);
        const float fraction = offset / height;
        const auto center = axis(offset);
        position.x = center.x + (position.x - origin.x) * (1.f - .98f * fraction);
        position.z = center.z + (position.z - origin.z) * (1.f - .98f * fraction);
    }

    constexpr std::array<le::Vec2, 10> outline{{{.02, 0},
                                                {.31, -.47},
                                                {.52, -1},
                                                {.62, -.51},
                                                {.82, -.64},
                                                {1, 0},
                                                {.79, .68},
                                                {.61, .49},
                                                {.46, .95},
                                                {.26, .38}}};
    const bool distant = origin.x * origin.x + origin.z * origin.z > 31.f * 31.f;
    const unsigned whorls = distant ? 7u : 9u;
    const float crownBase = .18f + .12f * Random(shape);
    const float rotation = Random(shape) * TwoPi;
    const auto needles = [](float brightness, float tip) {
        return le::Vec4{(.049f + .029f * tip) * brightness, (.107f + .052f * tip) * brightness,
                        (.072f + .022f * tip) * brightness, 1};
    };
    for (unsigned tier = 0; tier < whorls; ++tier) {
        const float layer = static_cast<float>(tier) / static_cast<float>(whorls - 1);
        const float branchLevel = std::lerp(crownBase, .93f, layer);
        const unsigned branches = distant || branchLevel > .84f ? 3u : 5u;
        const float spoke = TwoPi / static_cast<float>(branches);
        for (unsigned branch = 0; branch < branches; ++branch) {
            const float azimuth = rotation + static_cast<float>(tier) * 1.44f +
                                  static_cast<float>(branch) * spoke + (Random(shape) - .5f) * .45f;
            const float y = branchLevel + (Random(shape) - .5f) * .068f * (1.f - layer);
            const float reach =
                height * breadth * std::pow(1.045f - y, .83f) * (.78f + .44f * Random(shape));
            const float width = reach * (.45f + .22f * Random(shape));
            const float drop = std::lerp(-.21f, .17f, layer) + (Random(shape) - .5f) * .26f;
            const float brightness = tint * (.70f + .34f * Random(shape) + .19f * layer);
            const le::Vec3 direction{std::cos(azimuth), 0, std::sin(azimuth)};
            const le::Vec3 tangent{-direction.z, 0, direction.x};
            const auto root = axis(height * y);
            const auto point = [&](float u, float v, float ridge) {
                return root + direction * (u * reach) + tangent * (v * width) +
                       le::Vec3{0, (u * drop * reach + ridge) * (1.f - .15f * std::abs(v)), 0};
            };
            const auto crest = point(.22f, .025f, reach * (.54f + .25f * Random(shape)));
            const float left = .81f + .38f * Random(shape);
            const float right = .81f + .38f * Random(shape);
            std::array<le::Vec3, outline.size()> points{};
            for (size_t edge = 0; edge < outline.size(); ++edge) {
                const auto [u, v] = outline[edge];
                points[edge] = point(
                    static_cast<float>(u), static_cast<float>(v * (v < 0 ? left : right)),
                    reach * (.17f * (1.f - static_cast<float>(u)) + .16f * Random(shape) - .071f));
            }
            for (size_t edge = 0; edge < outline.size(); ++edge) {
                const size_t next = (edge + 1) % outline.size();
                const auto first = mesh.vertices.size();
                Triangle(mesh, {crest, points[next], points[edge]});
                mesh.vertices[first].color = needles(brightness, .37f);
                mesh.vertices[first + 1].color =
                    needles(brightness, static_cast<float>(outline[next].x));
                mesh.vertices[first + 2].color =
                    needles(brightness, static_cast<float>(outline[edge].x));
            }
        }
    }
}

} // namespace

float StreamCenter(float z) {
    return 1.65f * std::sin(z * .16f) + .55f * std::sin(z * .41f + .7f);
}

float TerrainHeight(float x, float z) {
    const float bank = std::clamp(.42f + .12f * std::sin(x * .19f + z * .11f) +
                                      .09f * std::cos(z * .23f - x * .15f),
                                  .2f, .7f);
    const float bed = -.28f + .025f * std::sin(z * .31f);
    const float distance = std::abs(x - StreamCenter(z));
    const float irregular =
        .031f * std::sin(z * 1.45f + x * .7f) + .021f * std::sin(z * 3.1f - x * 1.7f);
    const float toe = SmoothStep((distance + irregular - .69f) / .40f);
    const float slope = SmoothStep((distance + irregular - 1.01f) / .71f);
    const float edge = SmoothStep(1.f - std::abs(distance - StreamHalfWidth) / .14f);
    const float relief =
        (.026f * std::sin(x * 2.3f + z * 2.65f) + .014f * std::cos(x * 4.1f - z * 4.5f)) * toe *
        (1.f - .84f * edge) * (1.f - SmoothStep((distance - 1.40f) / 1.08f));
    return std::lerp(std::lerp(bed, .052f, toe), bank, slope) + relief;
}

float WaterHeight() {
    return .02f;
}

CpuMesh BuildTerrain() {
    CpuMesh mesh;
    constexpr unsigned columns = 72, rows = 88;
    constexpr unsigned outerColumns = 14;
    constexpr float step = .5f, tileSize = 2.0f;
    const auto groundX = [](unsigned column, float center) {
        const float left = center - 3.75f, right = center + 3.75f;
        if (column < outerColumns)
            return std::lerp(-HalfWidth, left, static_cast<float>(column) / outerColumns);
        if (column > columns - outerColumns)
            return std::lerp(right, HalfWidth,
                             static_cast<float>(column - (columns - outerColumns)) / outerColumns);
        return std::lerp(left, right,
                         static_cast<float>(column - outerColumns) / (columns - 2 * outerColumns));
    };
    mesh.vertices.reserve((columns + 1) * (rows + 1));
    mesh.indices.reserve(columns * rows * 6);
    for (unsigned row = 0; row <= rows; ++row) {
        const float pz = -HalfLength + static_cast<float>(row) * step;
        const float center = StreamCenter(pz);
        for (unsigned column = 0; column <= columns; ++column) {
            const float px = groundX(column, center);
            const float height = TerrainHeight(px, pz);
            constexpr float sample = .025f;
            const float dx =
                (TerrainHeight(px + sample, pz) - TerrainHeight(px - sample, pz)) / (2.0f * sample);
            const float dz =
                (TerrainHeight(px, pz + sample) - TerrainHeight(px, pz - sample)) / (2.0f * sample);
            const float distance = std::abs(px - center);
            const float moss = SmoothStep((distance - .96f) / 1.55f) *
                               SmoothStep(.53f + .30f * std::sin(px * 1.2f + pz * .52f) +
                                          .31f * std::sin(px * .62f - pz * 1.14f));
            const float damp = SmoothStep((distance - .64f) / .35f) *
                               (1.f - SmoothStep((height - WaterHeight() - .04f) / .27f));
            const float shade = 1.f - .28f * damp;
            mesh.vertices.push_back({{px, height, pz},
                                     Normal(-dx, 1.0f, -dz),
                                     {px / tileSize, pz / tileSize},
                                     {shade * (1.f - .43f * moss), shade * (1.f - .11f * moss),
                                      shade * (1.f - .34f * moss), 1}});
        }
    }
    for (unsigned row = 0; row < rows; ++row) {
        for (unsigned column = 0; column < columns; ++column) {
            const auto first = row * (columns + 1) + column;
            const auto next = first + columns + 1;
            for (const auto index : {first, next, next + 1, first, next + 1, first + 1})
                mesh.indices.push_back(index);
        }
    }
    return mesh;
}

GroundNormalMap BuildGroundNormals(std::span<const le::uint8> rgba, int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        rgba.size() != 4 * static_cast<size_t>(width) * height)
        return {};
    const int normalWidth = std::min(width, 512), normalHeight = std::min(height, 512);
    std::array<float, 256> linear{};
    for (size_t i = 0; i < linear.size(); ++i) {
        const float srgb = static_cast<float>(i) / 255.0f;
        linear[i] = srgb <= .04045f ? srgb / 12.92f : std::pow((srgb + .055f) / 1.055f, 2.4f);
    }
    std::vector<float> heights(static_cast<size_t>(normalWidth) * normalHeight);
    const double scaleX = double(width) / normalWidth, scaleY = double(height) / normalHeight;
    for (int y = 0; y < normalHeight; ++y) {
        const double top = y * scaleY, bottom = std::min(double(height), (y + 1) * scaleY);
        for (int x = 0; x < normalWidth; ++x) {
            const double left = x * scaleX, right = std::min(double(width), (x + 1) * scaleX);
            double light = 0;
            for (int sy = static_cast<int>(top); sy < static_cast<int>(std::ceil(bottom)); ++sy) {
                const double row = std::min(bottom, double(sy + 1)) - std::max(top, double(sy));
                for (int sx = static_cast<int>(left); sx < static_cast<int>(std::ceil(right));
                     ++sx) {
                    const double area =
                        row * (std::min(right, double(sx + 1)) - std::max(left, double(sx)));
                    const size_t offset = 4 * (static_cast<size_t>(sy) * width + sx);
                    light +=
                        area * (.2126 * linear[rgba[offset]] + .7152 * linear[rgba[offset + 1]] +
                                .0722 * linear[rgba[offset + 2]]);
                }
            }
            heights[static_cast<size_t>(y) * normalWidth + x] =
                static_cast<float>(light / ((right - left) * (bottom - top)));
        }
    }
    GroundNormalMap normals{static_cast<le::uint32>(normalWidth),
                            static_cast<le::uint32>(normalHeight),
                            std::vector<le::uint8>(heights.size() * 4, 255)};
    const auto luminance = [&](int x, int y) {
        return heights[static_cast<size_t>((y + normalHeight) % normalHeight) * normalWidth +
                       (x + normalWidth) % normalWidth];
    };
    for (int y = 0; y < normalHeight; ++y) {
        for (int x = 0; x < normalWidth; ++x) {
            const auto normal = le::Vec3{1.8 * (luminance(x - 1, y) - luminance(x + 1, y)),
                                         1.8 * (luminance(x, y - 1) - luminance(x, y + 1)), 1}
                                    .Normalized();
            const size_t offset = 4 * (static_cast<size_t>(y) * normalWidth + x);
            const std::array channels{normal.x, normal.y, normal.z};
            for (size_t channel = 0; channel < channels.size(); ++channel)
                normals.pixels[offset + channel] =
                    static_cast<le::uint8>(std::lround((channels[channel] * .5 + .5) * 255));
        }
    }
    return normals;
}

le::WaterSurface BuildWater(bool detailed) {
    const le::uint32 columns = detailed ? 28 : 8;
    const le::uint32 rows = detailed ? 256 : 176;
    constexpr double Tau = 2 * std::numbers::pi;
    std::vector<double> centers(rows + 1);
    for (le::uint32 row = 0; row <= rows; ++row) {
        const float z = -HalfLength + static_cast<float>(row) * (HalfLength * 2 / rows);
        centers[row] = StreamCenter(z);
    }
    const double k1 = std::hypot(1.3, 2.1), k2 = std::hypot(3.4, -1.4);
    const std::array<le::WaterWave, 2> waves{{
        {{1.3, 2.1}, .012, Tau / k1, -Tau / k1},
        {{3.4, -1.4}, .006, Tau / k2, 2 * Tau / k2},
    }};
    const std::array<le::WaterWave, 4> fineWaves{{
        {{1.3, 2.1}, .0095, Tau / k1, -Tau / k1},
        {{3.4, -1.4}, .004, Tau / k2, 2 * Tau / k2},
        {{.67, -.74}, .0028, .92, 2.76, .7},
        {{-.25, -.97}, .0015, .71, 2.84, 1.9},
    }};
    le::WaterSurface surface;
    if (!surface.Configure({{2 * StreamHalfWidth, 2 * HalfLength}, columns, rows, WaterHeight()},
                           detailed ? std::span<const le::WaterWave>(fineWaves) : waves, centers))
        throw std::runtime_error("Rainy Creek 수면을 구성하지 못했습니다.");
    return surface;
}

CpuMesh BuildRain(unsigned phase, unsigned phaseCount) {
    const float angle = PhaseAngle(phase, phaseCount);
    const float cycle = angle / TwoPi;
    CpuMesh mesh;
    mesh.vertices.reserve(RainDropCount * 8);
    mesh.indices.reserve(RainDropCount * 12);
    auto random = RainSeed;
    constexpr float fallHeight = static_cast<float>(RainFallHeight);
    for (unsigned i = 0; i < RainDropCount; ++i) {
        const auto drop = NextRainDrop(random);
        const float y = fallHeight * (1.f - std::fmod(drop.start + cycle, 1.f));
        const float bottom = std::max(y - drop.length * .5f, SurfaceHeight(drop.x, drop.z) + .035f);
        const float top = std::min(y + drop.length * .5f, fallHeight);
        if (top > bottom + .02f)
            AppendRainStreak(mesh, drop, bottom, top);
    }
    return mesh;
}

CpuMesh BuildContinuousRain(unsigned phase, unsigned phaseCount) {
    if (!phaseCount)
        throw std::invalid_argument("애니메이션 단계 수는 1 이상이어야 합니다.");
    CpuMesh mesh;
    mesh.vertices.reserve(RainDropCount * 8);
    mesh.indices.reserve(RainDropCount * 12);
    auto random = RainSeed;
    for (unsigned i = 0; i < RainDropCount; ++i) {
        const auto drop = NextRainDrop(random);
        const auto start = static_cast<std::uint64_t>(static_cast<double>(drop.start) * phaseCount);
        const auto step = (start + phase % phaseCount) % phaseCount;
        const double y = RainFallHeight * (1. - static_cast<double>(step) / phaseCount);
        AppendRainStreak(mesh, drop, y - drop.length * .5, y + drop.length * .5);
    }
    return mesh;
}

CpuMesh BuildLampPost() {
    CpuMesh mesh;
    Cylinder(mesh, .15f, 0.0f, .07f);
    Cylinder(mesh, .118f, .07f, .13f);
    Cylinder(mesh, .078f, .13f, .4f);
    Cylinder(mesh, .055f, .4f, 2.10f);
    Cylinder(mesh, .072f, 1.91f, 1.97f);
    Cylinder(mesh, .081f, 2.01f, 2.05f);
    Box(mesh, .18f, 2.05f, 2.10f, .18f);
    Box(mesh, .20f, 2.42f, 2.46f, .20f);
    for (const float x : {-.145f, .145f}) {
        for (const float z : {-.145f, .145f}) {
            CpuMesh pillar;
            Box(pillar, .018f, 2.10f, 2.42f, .018f);
            const auto first = static_cast<le::uint32>(mesh.vertices.size());
            for (auto vertex : pillar.vertices) {
                vertex.position.x += x;
                vertex.position.z += z;
                mesh.vertices.push_back(vertex);
            }
            for (const auto index : pillar.indices)
                mesh.indices.push_back(first + index);
        }
    }
    const le::Vec3 peak{0.0f, 2.61f, 0.0f};
    Triangle(mesh, {{{-.23f, 2.46f, .23f}, {.23f, 2.46f, .23f}, peak}});
    Triangle(mesh, {{{.23f, 2.46f, .23f}, {.23f, 2.46f, -.23f}, peak}});
    Triangle(mesh, {{{.23f, 2.46f, -.23f}, {-.23f, 2.46f, -.23f}, peak}});
    Triangle(mesh, {{{-.23f, 2.46f, -.23f}, {-.23f, 2.46f, .23f}, peak}});
    Cylinder(mesh, .028f, 2.565f, 2.61f);
    return mesh;
}

CpuMesh BuildLampGlass() {
    CpuMesh mesh;
    Box(mesh, .125f, 2.10f, 2.40f, .125f);
    return mesh;
}

CpuMesh BuildFootbridge() {
    constexpr float centerZ = -2.1f;
    constexpr double halfSpan = 2.17;
    constexpr int planks = 24;
    constexpr double step = 2 * halfSpan / planks;
    const double centerX = StreamCenter(centerZ);
    const auto deck = [](double x) { return .57 + .23 * (1 - x * x / (halfSpan * halfSpan)); };
    CpuMesh mesh;
    std::uint32_t random = 0x31bc6f85u;
    for (int i = 0; i < planks; ++i) {
        const double x = -halfSpan + (i + .5) * step;
        const float shade = .60f + .34f * Random(random);
        const double z = centerZ + (Random(random) - .5) * .036;
        const auto angle = std::atan2(deck(x + step * .5) - deck(x - step * .5), step);
        Timber(mesh, step - .008, .074, 1.36, {centerX + x, deck(x), z}, angle,
               {shade, shade * .92f, shade * .81f, 1});
    }
    constexpr double capLength = .42;
    constexpr double postLength = .27, postWidth = .22;
    for (const double bank : {-1., 1.}) {
        const double x = bank * (halfSpan - .24);
        const double worldX = centerX + x;
        const double deckHeight = deck(x);
        const double slope =
            std::atan2(deck(x + capLength * .5) - deck(x - capLength * .5), capLength);
        Timber(mesh, capLength, .092, 1.42, {worldX, deckHeight - .066, centerZ}, slope,
               {.55f, .47f, .38f, 1});
        for (const double side : {-1., 1.}) {
            const double z = centerZ + side * .43;
            const double top = deckHeight - .097;
            double bottom = top - .12;
            for (const double dx : {-postLength * .5, 0., postLength * .5})
                for (const double dz : {-postWidth * .5, 0., postWidth * .5})
                    bottom = std::min(
                        bottom, static_cast<double>(TerrainHeight(static_cast<float>(worldX + dx),
                                                                  static_cast<float>(z + dz))) -
                                    .08);
            Timber(mesh, postLength, top - bottom, postWidth, {worldX, (top + bottom) * .5, z}, 0,
                   {.44f, .38f, .31f, 1});
        }
    }
    constexpr int segments = 4;
    for (const double side : {-1., 1.}) {
        const auto post = [&](double x, double height) {
            return le::Vec3{centerX + x, deck(x) + height, centerZ + side * .59};
        };
        for (int i = 0; i <= segments; ++i) {
            const double x = -halfSpan + .12 + i * (halfSpan - .12) * .5;
            Timber(mesh, .123, .92, .136, post(x, .412), 0, {.61f, .55f, .46f, 1});
            if (i == segments)
                continue;
            const double next = x + (halfSpan - .12) * .5;
            for (double height : {.38, .77}) {
                const auto a = post(x, height), b = post(next, height);
                const auto span = b - a;
                Timber(mesh, std::hypot(span.x, span.y), .085, .10, (a + b) * .5,
                       std::atan2(span.y, span.x), {.72f, .66f, .55f, 1});
            }
        }
    }
    return mesh;
}

CpuMesh BuildForestBackdrop() {
    CpuMesh mesh;
    std::uint32_t random = 0x6e38a5d9u;
    for (int z = -54; z < 54; z += 2) {
        for (int x = -48; x < 48; x += 2) {
            if (x >= -HalfWidth && x < HalfWidth && z >= -HalfLength && z < HalfLength)
                continue;
            const auto p = [](float a, float b) { return le::Vec3{a, ForestFloor(a, b), b}; };
            const auto from = mesh.vertices.size();
            Quad(mesh, {p(float(x), float(z)), p(float(x), float(z + 2)),
                        p(float(x + 2), float(z + 2)), p(float(x + 2), float(z))});
            const float shade = .72f + .28f * Random(random);
            for (size_t i = from; i < mesh.vertices.size(); ++i)
                mesh.vertices[i].color = {.077f * shade, .115f * shade, .091f * shade, 1};
        }
    }
    for (int row = -50; row <= 50; row += 4) {
        for (int column = -44; column <= 44; column += 4) {
            const float x = column + (Random(random) - .5f) * 3.6f;
            const float z = row + (Random(random) - .5f) * 3.6f;
            const float distance = std::abs(x - StreamCenter(z));
            if ((z > -12.f && std::abs(x) < 13.f) || (std::abs(z) < 15.f && distance < 6.2f) ||
                (std::abs(z) < 21.f && distance < 3.7f) || Random(random) < .18f)
                continue;
            const float height = 4.5f + 6.3f * Random(random);
            const float breadth = .22f + .105f * Random(random);
            const float tint = .58f + .74f * Random(random);
            Canopy(mesh, {x, ForestFloor(x, z) - .065f, z}, height, breadth, tint, random);
        }
    }
    for (unsigned patch = 0; patch < 72; ++patch) {
        const float z = -21.f + 30.f * Random(random);
        if (std::abs(z + 2.1f) < .9f)
            continue;
        const float side = patch % 2 == 0 ? -1.f : 1.f;
        const float bankDistance = .96f + .75f * Random(random);
        const float spread = .27f + .28f * Random(random);
        const float heightScale = .66f + .42f * Random(random);
        const float dryness = Random(random) * Random(random);
        const int blades = 5 + static_cast<int>(5.f * Random(random));
        for (int blade = 0; blade < blades; ++blade) {
            const float bz = z + (Random(random) - .5f) * spread;
            const float bx =
                StreamCenter(bz) + side * (bankDistance + (Random(random) - .5f) * .35f);
            const le::Vec3 base{bx, TerrainHeight(bx, bz) - .048f, bz};
            const float h = (.19f + .40f * Random(random)) * heightScale;
            const float yaw = Random(random) * TwoPi;
            const float bladeWidth = .008f + .011f * Random(random);
            const float lean = h * (.23f + .46f * Random(random));
            const le::Vec3 width{bladeWidth * std::cos(yaw), 0, bladeWidth * std::sin(yaw)};
            const le::Vec3 bend{lean * std::sin(yaw) + side * .17f * h, h, -lean * std::cos(yaw)};
            const le::Vec3 middle = base + le::Vec3{bend.x * .27, h * .57, bend.z * .27};
            const le::Vec3 narrow = width * .64;
            const auto first = mesh.vertices.size();
            Quad(mesh, {base - width, base + width, middle + narrow, middle - narrow});
            Triangle(mesh, {middle - narrow, middle + narrow, base + bend});
            const float shade = .77f + .23f * Random(random);
            for (size_t i = first; i < mesh.vertices.size(); ++i) {
                const float t = static_cast<float>(
                    std::clamp((mesh.vertices[i].position.y - base.y) / h, 0., 1.));
                mesh.vertices[i].color = {shade * (.038f + (.074f + .060f * dryness) * t),
                                          shade * (.092f + (.14f - .028f * dryness) * t),
                                          shade * (.044f + .031f * t), 1};
            }
        }
    }
    for (unsigned stone = 0; stone < 96; ++stone) {
        const float z = -16.f + 24.f * Random(random);
        const float side = stone % 2 == 0 ? -1.f : 1.f;
        const float x = StreamCenter(z) + side * (.91f + .71f * Random(random));
        const float radius = .075f + .14f * Random(random);
        const float yaw = Random(random) * TwoPi;
        const float shade = .065f + .13f * Random(random);
        const le::Vec3 crest{x + .18f * radius * std::cos(yaw),
                             TerrainHeight(x, z) + radius * (.29f + .23f * Random(random)),
                             z + .23f * radius * std::sin(yaw)};
        std::array<le::Vec3, 5> rim{};
        for (size_t i = 0; i < rim.size(); ++i) {
            const float angle = yaw + static_cast<float>(i) * (TwoPi / rim.size());
            const float distance = radius * (.68f + .36f * Random(random));
            const float px = x + std::cos(angle) * distance;
            const float pz = z + std::sin(angle) * distance;
            rim[i] = {px, std::min<double>(TerrainHeight(px, pz) - .037f, crest.y - .04), pz};
        }
        for (size_t i = 0; i < rim.size(); ++i) {
            const auto first = mesh.vertices.size();
            Triangle(mesh, {crest, rim[(i + 1) % rim.size()], rim[i]});
            const float face = shade * (.80f + .24f * Random(random));
            mesh.vertices[first].color = {shade, shade * .97f, shade * .89f, 1.f};
            mesh.vertices[first + 1].color =
                mesh.vertices[first + 2].color = {face * .70f, face * .74f, face * .70f, 1.f};
        }
    }
    return mesh;
}

} // namespace RainyCreek
