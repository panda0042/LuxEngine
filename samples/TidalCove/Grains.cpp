#include "Cove.hpp"
#include <algorithm>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace Cove {
namespace {
constexpr size_t Batch = 256;
constexpr double Phi = 1.61803398875;
constexpr std::array<Vec3, 12> Shape{{{-1, Phi, 0},
                                      {1, Phi, 0},
                                      {-1, -Phi, 0},
                                      {1, -Phi, 0},
                                      {0, -1, Phi},
                                      {0, 1, Phi},
                                      {0, -1, -Phi},
                                      {0, 1, -Phi},
                                      {Phi, 0, -1},
                                      {Phi, 0, 1},
                                      {-Phi, 0, -1},
                                      {-Phi, 0, 1}}};
constexpr std::array<uint32, 60> Faces{0, 11, 5, 0, 5,  1,  0,  1,  7,  0,  7, 10, 0, 10, 11,
                                       1, 5,  9, 5, 11, 4,  11, 10, 2,  10, 7, 6,  7, 1,  8,
                                       3, 9,  4, 3, 4,  2,  3,  2,  6,  3,  6, 8,  3, 8,  9,
                                       4, 9,  5, 2, 4,  11, 6,  2,  10, 8,  6, 7,  9, 8,  1};

double MineralHash(uint32 seed) {
    seed = (seed ^ (seed >> 16)) * 0x7feb352du;
    seed = (seed ^ (seed >> 15)) * 0x846ca68bu;
    return double(seed ^ (seed >> 16)) / 4294967296.;
}

void WriteGrain(Vertex3D* dst, const SandGrain& g, std::span<const Vec3> shape = Shape) {
    const double a = std::cos(g.angle), b = std::sin(g.angle);
    const double rotation = MineralHash(g.id) * 6.2831853;
    const double c = std::cos(rotation), s = std::sin(rotation);
    const double tone = MineralHash(g.id + 1423);
    const double light = (tone < .045 ? .066 : .23 + .43 * tone) * (1 - .45 * g.moisture);
    const double warmth = MineralHash(g.id + 416);
    const double stretch = .56 + .79 * MineralHash(g.id + 1402);
    const Vec4 color{float(light * (1.13 + .27 * warmth)), float(light * (.77 + .25 * warmth)),
                     float(light * (.43 + .48 * warmth)), 1};
    for (uint32 i = 0; i < shape.size(); ++i) {
        const auto& v = shape[i];
        const double y = .73 * v.y * a - v.z * b;
        const double z = .73 * v.y * b + v.z * a;
        const Vec3 local{c * stretch * v.x - s * z, y, s * stretch * v.x + c * z};
        const double chip = MineralHash(g.id * 97 + i);
        const double scale = .41 + chip * .22;
        dst[i].position = g.position + local * (g.radius * scale);
        dst[i].normal = local.Normalized();
        dst[i].color = color;
    }
}
} // namespace

SandSupport World::Support(double x, double z) const {
    if (sites.empty())
        return {Bed(x, z)};
    const int i = Cell(x), j = Cell(z + 1.47);
    const double dx = axis[i + 1] - axis[i], dz = axis[j + 1] - axis[j];
    const double u = std::clamp((x - axis[i]) / dx, 0., 1.);
    const double v = std::clamp((z + 1.47 - axis[j]) / dz, 0., 1.);
    const auto height = [&](int ix, int iz) {
        return sites[iz * Grid::Side + ix].bedHeight + bed.Height(axis[ix], axis[iz] - 1.47);
    };
    const auto right = height(i + 1, j), far = height(i, j + 1);
    double h, sx, sz;
    if (u + v <= 1) {
        const auto base = height(i, j);
        sx = right - base;
        sz = far - base;
        h = base + u * sx + v * sz;
    } else {
        const auto base = height(i + 1, j + 1);
        sx = base - far;
        sz = base - right;
        h = base - (1 - u) * sx - (1 - v) * sz;
    }
    const double surface = Surface(sites[j * Grid::Side + i], axis[i], axis[j] - 1.47);
    return {h, {-sx / dx, 1, -sz / dz}, std::max(0., surface - h)};
}

void World::BeginFracture() {
    Reset();
    if (!particles.Configure(8, 474))
        throw std::runtime_error("젖은 모래 덩어리 초기화 실패");
    Vec3 center{-.407, 0, 1.601};
    center.y = Support(center.x, center.z).height;
    SandBurst clod{center + Vec3{-.003, .014, -.002}, 0, .02, .85, 8, {.043, -.25, .018}};
    suspendedVolume = particles.Emit(clod, 1.e-6);
    if (particles.Grains().size() != 1 || particles.Grains()[0].units != 8)
        throw std::runtime_error("젖은 모래 덩어리 생성 실패");
    fractureSite = center;
}

View World::FractureView(double seconds) const {
    const auto center = fractureSite.value();
    const double approach = std::clamp((.056 - seconds) / .056, 0., 1.);
    return {center + Vec3{-.014, .053, .031},
            center + Vec3{0, .0036 + .012 * approach * approach, 0}, 22};
}

void World::StepGrains(double dt) {
    if (particles.Grains().empty())
        return;
    if (!particles.Advance(dt, [this](double x, double z) { return Support(x, z); }))
        throw std::runtime_error("모래 입자 계산 실패");
    particles.Collect([this](const SandGrain& g) {
        if (!bed.Deposit(g.position.x, g.position.z, g.Volume()))
            return false;
        deformed = true;
        suspendedVolume -= g.Volume();
        return true;
    });
}

void World::PrepareClod(GpuDevice& gpu) {
    clodVertices.clear();
    constexpr int segments = 9;
    for (const auto& grain : particles.Grains()) {
        for (uint32 unit = 0; unit < grain.units; ++unit) {
            const auto g = grain.Part(unit);
            const double cs = std::cos(g.angle), sn = std::sin(g.angle);
            const double scale = .74 + .50 * MineralHash(g.id * 173);
            const double warmth = MineralHash(g.id + 121);
            const double tone = .31 + .6 * MineralHash(g.id + 61);
            auto point = [&](Vec3 v) {
                const auto n = v.Normalized();
                const double offset = 1 + .106 * std::cos(4.9 * n.x + 3.76 * n.z + g.id) +
                                      .066 * std::sin(8.8 * n.y - 2.3 * n.x + g.id * 1.82) +
                                      .051 * std::cos(10.7 * n.z - 5.3 * n.x) +
                                      .019 * std::sin(22.3 * n.x + 10.3 * n.y - 6.1 * n.z + g.id);
                const Vec3 p{n.x * scale + .18 * n.y, n.y * .93, n.z * (1.53 - .6 * scale)};
                return Vec3{cs * p.x - sn * p.y, sn * p.x + cs * p.y, p.z} * offset;
            };
            auto facet = [&](Vec3 a, Vec3 b, Vec3 c) {
                const auto normal = (b - a).Cross(c - a).Normalized();
                const double shine = tone * (.91 + .12 * std::sin(normal.y * 23 + normal.x * 18));
                for (const auto& p : {a, b, c}) {
                    Vertex3D v;
                    v.position = g.position + p * g.radius;
                    v.normal = (normal * .36 + p.Normalized() * .64).Normalized();
                    v.color = {float(shine * (1.09 + .32 * warmth)), float(shine),
                               float(shine * (1.13 - .46 * warmth)), 1};
                    const double u = cs * p.x + sn * p.y, vLocal = cs * p.y - sn * p.x;
                    v.texCoords = {u * .063 + .087 * p.z + g.id * .31, vLocal * .094 + .061 * p.z};
                    clodVertices.push_back(v);
                }
            };
            for (size_t face = 0; face < Faces.size(); face += 3) {
                const Vec3 a = Shape[Faces[face]], b = Shape[Faces[face + 1]],
                           c = Shape[Faces[face + 2]];
                const auto at = [&](int i, int j) {
                    return point(a * (segments - i - j) + b * i + c * j);
                };
                for (int i = 0; i < segments; ++i) {
                    for (int j = 0; j < segments - i; ++j) {
                        const auto ab = at(i + 1, j), ac = at(i, j + 1);
                        facet(at(i, j), ab, ac);
                        if (i + j + 1 < segments)
                            facet(ab, at(i + 1, j + 1), ac);
                    }
                }
            }
        }
    }
    clodVisible = !clodVertices.empty();
    if (!clodVisible)
        return;
    if (clodMesh.GetIndexCount() != clodVertices.size()) {
        std::vector<uint32> indices(clodVertices.size());
        std::iota(indices.begin(), indices.end(), 0u);
        if (!clodMesh.UploadStreamed(&gpu, clodVertices, indices))
            throw std::runtime_error("모래 덩어리 초기화 실패");
    } else if (!clodMesh.UpdateVertices(clodVertices)) {
        throw std::runtime_error("모래 덩어리 갱신 실패");
    }
}

void World::BuildMacroBed(GpuDevice& gpu) {
    if (macroBed.IsValid())
        return;
    const auto center = fractureSite.value() + Vec3{.002, 0, -.005};
    std::vector<Vec3> shape(Shape.begin(), Shape.end());
    std::array<std::array<uint32, 12>, 12> edges{};
    std::vector<uint32> pattern;
    auto midpoint = [&](uint32 i, uint32 j) {
        auto& mid = edges[std::min(i, j)][std::max(i, j)];
        if (!mid) {
            mid = uint32(shape.size());
            shape.push_back((Shape[i] + Shape[j]).Normalized() * std::sqrt(1 + Phi * Phi));
        }
        return mid;
    };
    for (size_t i = 0; i < Faces.size(); i += 3) {
        const auto a = Faces[i], b = Faces[i + 1], c = Faces[i + 2];
        const auto ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
        pattern.insert(pattern.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
    }
    constexpr uint32 side = 136;
    std::vector<Vertex3D> vertices(side * side * shape.size());
    std::vector<uint32> indices;
    indices.reserve(side * side * pattern.size());
    for (uint32 k = 0; k < side * side; ++k) {
        const auto seed = 0x17000000u + k;
        const double x =
            center.x + (k % side + MineralHash(seed + 7111) * 1.64 - side * .5) * .00058;
        const double z =
            center.z + (k / side + MineralHash(seed + 15007) * 1.64 - side * .5) * .00058;
        const auto ground = Support(x, z);
        SandGrain g;
        g.id = seed;
        g.radius = .000105 + .00029 * MineralHash(seed + 23191);
        const double relief =
            .28 + .29 * std::sin(820 * x + 1750 * z) + .18 * std::cos(425 * z - 675 * x);
        g.position = {x, ground.height + relief * g.radius, z};
        g.angle = MineralHash(seed + 31097) * 6.2831853;
        g.moisture = .13;
        const auto start = uint32(k * shape.size());
        WriteGrain(vertices.data() + start, g, shape);
        for (const auto index : pattern)
            indices.push_back(start + index);
    }
    if (!macroBed.Upload(&gpu, vertices, indices))
        throw std::runtime_error("확대 모래 표면 생성 실패");
}

void World::PrepareGrains(GpuDevice& gpu, Vec3 eye) {
    const bool close = !fractureSite;
    if (close && !fieldLayer.GrainsPerPatch() && !fieldLayer.Initialize(gpu, 64, 56378))
        throw std::runtime_error("모래밭 초기화 실패");
    if (close && allGrains && !wideLayer.GrainsPerPatch() && !wideLayer.Initialize(gpu, 192, 9182))
        throw std::runtime_error("원거리 모래밭 초기화 실패");
    if (time == grainTime && close == closeGrains && eye == grainEye)
        return;
    grainTime = time;
    grainEye = eye;
    closeGrains = close;
    activePages = 0;
    if (fractureSite) {
        BuildMacroBed(gpu);
        PrepareClod(gpu);
        return;
    }
    grainVertices.resize(Batch * Shape.size());
    size_t used = 0;
    const auto flush = [&]() {
        if (used == 0)
            return;
        for (size_t i = used * Shape.size(); i < grainVertices.size(); ++i)
            grainVertices[i] = grainVertices[0];
        if (activePages == grainPages.size()) {
            std::vector<uint32> indices;
            indices.reserve(Batch * Faces.size());
            for (uint32 i = 0; i < Batch; ++i)
                for (const auto index : Faces)
                    indices.push_back(uint32(i * Shape.size()) + index);
            Mesh3D page;
            if (!page.UploadStreamed(&gpu, grainVertices, indices))
                throw std::runtime_error("낱알 메시 생성 실패");
            grainPages.push_back(std::move(page));
        } else if (!grainPages[activePages].UpdateVertices(grainVertices)) {
            throw std::runtime_error("낱알 메시 갱신 실패");
        }
        ++activePages;
        used = 0;
    };
    auto write = [&](const SandGrain& g) {
        WriteGrain(grainVertices.data() + used * Shape.size(), g);
        if (++used == Batch)
            flush();
    };
    for (const auto& grain : particles.Grains()) {
        const auto diff = grain.position - eye;
        if (diff.Dot(diff) < 20.)
            for (uint32 i = 0; i < grain.units; ++i)
                write(grain.Part(i));
    }
    flush();
}

void World::BuildStrand(GpuDevice& gpu) {
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;
    constexpr double tau = 2 * std::numbers::pi;
    for (uint32 k = 0; k < 1650; ++k) {
        const uint32 seed = k * 37 + 44101;
        const auto value = [seed](uint32 channel) { return MineralHash(seed + channel); };
        const double x = 9.8 * value(0) - 4.8;
        const double line = .68 + .17 * std::sin(1.58 * x) + .075 * std::sin(3.92 * x);
        const double z = k % 3 ? line + .68 * (value(1) + value(2) - 1.) : 2.45 * value(1) - .53;
        const auto ground = Support(x, z);
        const bool shell = k % 31 == 0;
        const double size = shell ? .011 + .022 * value(4) : .0018 + .0084 * std::pow(value(3), 3.);
        const double yaw = tau * value(5);
        const auto normal = ground.normal.Normalized();
        const auto side = normal.Cross({std::sin(yaw), 0, std::cos(yaw)}).Normalized();
        const auto along = side.Cross(normal);
        const Vec3 anchor{x, ground.height, z};
        if (std::ranges::any_of(pebbles, [&](const Pebble& stone) {
                const auto d = anchor - Vec3{stone.p.x, ground.height, stone.p.z};
                return d.Dot(d) < (stone.scale + size) * (stone.scale + size);
            }))
            continue;
        const auto start = uint32(vertices.size());
        if (!shell) {
            const double tone = .045 + .49 * std::pow(value(6), 1.83);
            const double warmth = value(7);
            const double squash = .42 + .52 * value(8);
            for (size_t n = 0; n < Shape.size(); ++n) {
                const auto& p = Shape[n];
                const auto d = side * p.x + normal * (.5 * p.y) + along * (squash * p.z);
                const double r = size * (.395 + .124 * value(10 + uint32(n)));
                const double brightness = tone * (.86 + .2 * value(22 + uint32(n)));
                vertices.push_back(
                    {anchor + d * r,
                     d.Normalized(),
                     {},
                     {float(brightness * (.94 + .31 * warmth)), float(brightness * .91),
                      float(brightness * (1. - .47 * warmth)), 1}});
            }
            for (const auto n : Faces)
                indices.push_back(start + n);
            continue;
        }

        constexpr int rings = 7, steps = 36;
        const double warmth = value(6);
        const double ribs = 8 + std::floor(5 * value(7));
        for (int row = 0; row <= rings; ++row) {
            const double t = double(row) / rings;
            for (int col = 0; col <= steps; ++col) {
                const double s = 2. * col / steps - 1.;
                const double groove = std::cos(s * tau * .5 * ribs);
                const double radius = .13 + t * (1.37 + .05 * groove);
                const double arch = std::sin(std::numbers::pi * t);
                const double elevation =
                    .40 * arch * (1 - .73 * s * s) + .045 * groove * t - .04 - .062 * s * s;
                const auto p =
                    anchor + (side * (radius * std::sin(s * .91)) +
                              along * (radius * std::cos(s * .91) - .69) + normal * elevation) *
                                 size;
                const double band = .65 + .13 * groove + .14 * t + .065 * std::cos(21 * t);
                vertices.push_back({p,
                                    normal,
                                    {},
                                    {float(band), float(band * (.57 + .29 * warmth)),
                                     float(band * (.37 + .39 * warmth)), 1}});
                if (row && col) {
                    const auto d = uint32(vertices.size() - 1);
                    const auto a = d - (steps + 2);
                    indices.insert(indices.end(), {a, d - 1, a + 1, a + 1, d - 1, d});
                }
            }
        }
        for (int row = 0; row <= rings; ++row) {
            for (int col = 0; col <= steps; ++col) {
                const uint32 id = start + row * (steps + 1) + col;
                const auto du =
                    vertices[id + (col < steps)].position - vertices[id - (col > 0)].position;
                const auto dv = vertices[id + (row < rings) * (steps + 1)].position -
                                vertices[id - (row > 0) * (steps + 1)].position;
                const Vec3 n = dv.Cross(du);
                if (n.Dot(n) > 1.e-22)
                    vertices[id].normal = n * (1 / std::sqrt(n.Dot(n)));
            }
        }
    }
    if (!strand.Upload(&gpu, vertices, indices))
        throw std::runtime_error("조개와 잔자갈 메시 생성 실패");
}

void World::DrawField(Renderer3D::Context& renderer, const PerspectiveCamera& camera) {
    patches.clear();
    widePatches.clear();
    const auto eye = camera.GetPosition();
    const auto center =
        field ? camera.GetTarget() : eye + (camera.GetTarget() - eye).Normalized() * .58;
    const int cx = int(std::clamp(center.x / Spacing + Grid::Side / 2, 0., Grid::Side - 1.));
    const int cz =
        int(std::clamp((center.z + 1.47) / Spacing + Grid::Side / 2, 0., Grid::Side - 1.));
    const bool full = field || allGrains;
    const int left = allGrains ? 30 : std::max(0, cx - 32);
    const int right = allGrains ? 210 : std::min(Grid::Side - 1, cx + 32);
    const int top = allGrains ? 30 : std::max(0, cz - 32);
    const int bottom = allGrains ? 210 : std::min(Grid::Side - 1, cz + 32);
    const auto add = [&](int i, int j, int step, std::vector<SandPatch>& output) {
        const auto k = uint32(j * Grid::Side + i);
        const auto& p = sand.v[k];
        const auto& a = sand.v[k + step];
        const auto& b = sand.v[k + step * Grid::Side];
        const auto& c = sand.v[k + step * (Grid::Side + 1)];
        if (!full && (a.position.x - p.position.x > .05 || b.position.z - p.position.z > .05))
            return;
        const float moisture = std::clamp((1.f - p.color.x / 1.08f) / .405f, 0.f, 1.f);
        output.push_back(
            {p.position, a.position - p.position, b.position - p.position, 2 * k, moisture});
        output.push_back(
            {c.position, b.position - c.position, a.position - c.position, 2 * k + 1, moisture});
    };
    const int stride = allGrains ? 3 : 1;
    for (int j = top; j < bottom; j += stride) {
        for (int i = left; i < right; i += stride) {
            if (allGrains && (std::abs(j + 1 - cz) > 26 || std::abs(i + 1 - cx) > 26)) {
                add(i, j, stride, widePatches);
                continue;
            }
            for (int dz = 0; dz < stride; ++dz)
                for (int dx = 0; dx < stride; ++dx)
                    add(i + dx, j + dz, 1, patches);
        }
    }
    const auto result = fieldLayer.Draw(renderer, camera, viewportHeight, patches, full);
    if (!result)
        throw std::runtime_error("모래밭 렌더링 실패");
    layerStats = *result;
    if (!widePatches.empty()) {
        const auto wide = wideLayer.Draw(renderer, camera, viewportHeight, widePatches, true);
        if (!wide)
            throw std::runtime_error("원거리 모래밭 렌더링 실패");
        layerStats.patches += wide->patches;
        layerStats.clipped += wide->clipped;
        layerStats.grains += wide->grains;
    }
}
} // namespace Cove
