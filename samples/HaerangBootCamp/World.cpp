#include "World.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace BootCamp {
namespace {
using LuxEngine::Mat4;
using LuxEngine::Vertex3D;
constexpr double Pi = std::numbers::pi, Tau = 2 * Pi;

double Smooth(double a, double b, double x) {
    const double t = std::clamp((x - a) / (b - a), 0., 1.);
    return t * t * (3 - 2 * t);
}

double Hash(double x, double y = 0) {
    const double s = std::sin(x * 12.9898 + y * 78.233) * 43758.5453;
    return s - std::floor(s);
}

double Noise(double x, double z) {
    const double ix = std::floor(x), iz = std::floor(z), fx = x - ix, fz = z - iz;
    const double ux = fx * fx * (3 - 2 * fx), uz = fz * fz * (3 - 2 * fz);
    const double a = Hash(ix, iz), b = Hash(ix + 1, iz), c = Hash(ix, iz + 1),
                 d = Hash(ix + 1, iz + 1);
    return a + (b - a) * ux + (c - a) * uz + (a - b - c + d) * ux * uz;
}

double Fbm(double x, double z) {
    double sum = 0, amp = .5, freq = 1;
    for (int i = 0; i < 5; ++i) {
        sum += amp * Noise(x * freq, z * freq);
        freq *= 2.03;
        amp *= .5;
    }
    return sum;
}

// 사각 영역 안쪽 1, 바깥으로 feather m에 걸쳐 0
double BoxMask(double x, double z, double x0, double x1, double z0, double z1, double feather) {
    const double dx = std::max({x0 - x, 0., x - x1});
    const double dz = std::max({z0 - z, 0., z - z1});
    return 1 - Smooth(0, feather, std::hypot(dx, dz));
}

Vec4 Shade(Vec4 c, double k) {
    return {float(c.x * k), float(c.y * k), float(c.z * k), c.w};
}

// 놀이 구역: 평평하게 다지는 곳
double PlayMask(double x, double z) {
    return std::max({BoxMask(x, z, -48, 48, -40, 46, 14),    // 연병장·생활관
                     BoxMask(x, z, -72, -40, -116, 44, 10),  // 유격장
                     BoxMask(x, z, 26, 66, -150, -10, 10),   // 사격장
                     BoxMask(x, z, 70, 108, -60, -8, 10),    // 투척장
                     BoxMask(x, z, -48, 108, -12, 52, 10)}); // 길
}
} // namespace

// ================================================================ MeshData
void MeshData::Append(const MeshData& other) {
    const auto base = uint32_t(vertices.size());
    vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end());
    for (const auto i : other.indices)
        indices.push_back(base + i);
}

void MeshData::AppendTransformed(const MeshData& other, const Mat4& m) {
    const auto base = uint32_t(vertices.size());
    for (auto v : other.vertices) {
        v.position = m.TransformPoint(v.position);
        v.normal = m.TransformDirection(v.normal).Normalized();
        vertices.push_back(v);
    }
    for (const auto i : other.indices)
        indices.push_back(base + i);
}

void MeshData::Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 color, Vec2 uva, Vec2 uvb, Vec2 uvc,
                    Vec2 uvd) {
    const Vec3 n = (b - a).Cross(c - a).Normalized();
    const auto base = uint32_t(vertices.size());
    vertices.push_back({a, n, uva, color});
    vertices.push_back({b, n, uvb, color});
    vertices.push_back({c, n, uvc, color});
    vertices.push_back({d, n, uvd, color});
    indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

void MeshData::Box(Vec3 c, Vec3 s, Vec4 color, double tile) {
    const double x0 = c.x - s.x / 2, x1 = c.x + s.x / 2, y0 = c.y - s.y / 2, y1 = c.y + s.y / 2,
                 z0 = c.z - s.z / 2, z1 = c.z + s.z / 2;
    const auto uv = [&](double u, double v) { return Vec2{u / tile, v / tile}; };
    Quad({x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, color, uv(x0, z1), uv(x1, z1),
         uv(x1, z0), uv(x0, z0));
    Quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, color, uv(x0, z0), uv(x1, z0),
         uv(x1, z1), uv(x0, z1));
    Quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, color, uv(x0, y0), uv(x1, y0),
         uv(x1, y1), uv(x0, y1));
    Quad({x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, color, uv(-x1, y0), uv(-x0, y0),
         uv(-x0, y1), uv(-x1, y1));
    Quad({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, color, uv(-z1, y0), uv(-z0, y0),
         uv(-z0, y1), uv(-z1, y1));
    Quad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, color, uv(z0, y0), uv(z1, y0),
         uv(z1, y1), uv(z0, y1));
}

bool MeshData::Upload(LuxEngine::GpuDevice& device, LuxEngine::Mesh3D& mesh) const {
    return mesh.Upload(&device, vertices, indices);
}

uint64_t MeshData::Bytes() const {
    return vertices.size() * sizeof(Vertex3D) + indices.size() * sizeof(uint32_t);
}

// ================================================================ 배치
double LaneX(int lane) {
    constexpr double offsets[]{0, -1, 1, 2};
    return Layout::CourseStart.x + offsets[std::clamp(lane, 0, 3)] * Layout::LaneGap;
}

Vec3 CoursePoint(double s, int lane) {
    return {LaneX(lane), 0, Layout::CourseStart.z - s};
}

double TerrainHeight(double x, double z) {
    // 언덕결
    double h = (Fbm(x * .018, z * .018) - .5) * 3.2 + (Fbm(x * .09 + 7, z * .09) - .5) * .5;
    // 멀리 둘러싼 산(바다 쪽은 비운다)
    const double r = std::hypot(x - 20, z + 10);
    const double mountain = Smooth(190, 290, r) * (1 - Smooth(90, 150, x));
    h += mountain * (18 + 34 * Fbm(x * .011 + 3, z * .011 - 5));
    // 놀이 구역은 평평하게
    h *= 1 - PlayMask(x, z);
    // 사격장 뒤 흙 둔덕(표적 뒤 거리 112~124m)
    {
        const double zr = Layout::RangeLine.z;
        const double across = BoxMask(x, z, 24, 64, zr - 124, zr - 112, 6);
        h += across * 5.5;
    }
    // 투척호(참호): 사선 바닥까지 판다
    {
        const auto& t = Layout::ThrowLine;
        h = std::min(h, h + (t.y - .02) * BoxMask(x, z, t.x - 6, t.x + 6, t.z - .9, t.z + .9, .9));
        // 수류탄 구덩이(지름 5m) 둘레 낮은 둑
        const double d = std::hypot(x - t.x, z - (t.z - Throwing::PitDistance));
        h += -.45 * (1 - Smooth(0, 2.4, d)) + .35 * (Smooth(1.8, 2.6, d) - Smooth(2.6, 3.6, d));
    }
    // 해변: 바다 쪽으로 내려간다
    const double beach = Smooth(108, 150, x);
    h = h * (1 - beach) + beach * (.6 - (x - 108) * .028);
    if (x > 150)
        h -= std::min(7., (x - 150) * .06);
    return h;
}

Vec3 TerrainNormal(double x, double z) {
    constexpr double e = .6;
    const double dx = TerrainHeight(x + e, z) - TerrainHeight(x - e, z);
    const double dz = TerrainHeight(x, z + e) - TerrainHeight(x, z - e);
    return Vec3{-dx, 2 * e, -dz}.Normalized();
}

// ================================================================ 지형
MeshData Terrain() {
    MeshData m;
    constexpr double X0 = -280, X1 = 420, Z0 = -330, Z1 = 300, Cell = 3;
    const int nx = int((X1 - X0) / Cell) + 1, nz = int((Z1 - Z0) / Cell) + 1;
    m.vertices.reserve(size_t(nx) * nz);
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            const double x = X0 + i * Cell, z = Z0 + j * Cell;
            const double h = TerrainHeight(x, z);
            const double sand = Smooth(104, 124, x);
            // 넓은 얼룩(타일 반복 숨기기) + 야산은 풀색, 놀이 구역은 흙색
            const double play = PlayMask(x, z);
            const double macro = .84 + .2 * Fbm(x * .03 + 11, z * .03);
            const double wild = (1 - play) * (1 - sand);
            Vec4 c{float(macro * (1 - .26 * wild)), float(macro * (1 + .02 * wild)),
                   float(macro * (1 - .38 * wild)), float(sand)};
            const double mountain = Smooth(150, 260, std::hypot(x - 20, z + 10));
            c = {float(c.x * (1 - .45 * mountain)), float(c.y * (1 - .32 * mountain)),
                 float(c.z * (1 - .5 * mountain)), c.w};
            if (h < -.2) // 물에 젖은 모래
                c = {c.x * .72f, c.y * .72f, c.z * .7f, c.w};
            m.vertices.push_back({{x, h, z}, TerrainNormal(x, z), {x / 4.5, z / 4.5}, c});
        }
    for (int j = 0; j + 1 < nz; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
            const uint32_t a = uint32_t(j * nx + i), b = a + 1, c = a + uint32_t(nx), d = c + 1;
            m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
        }
    return m;
}

namespace {
// 지형 위에 살짝 띄운 평면 조각. alpha(x,z)가 층 가중치
template <typename Alpha>
MeshData Patch(double x0, double x1, double z0, double z1, double cell, double lift, double tile,
               Alpha alpha, Vec4 tint) {
    MeshData m;
    const int nx = int((x1 - x0) / cell) + 1, nz = int((z1 - z0) / cell) + 1;
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            const double x = x0 + i * cell, z = z0 + j * cell;
            // 가장자리는 지형 속으로 살짝 내려 경계를 숨긴다
            const double edge = std::min({x - x0, x1 - x, z - z0, z1 - z});
            const double y = TerrainHeight(x, z) + lift - .06 * (1 - Smooth(0, 1.5, edge));
            const double k = .9 + .14 * Fbm(x * .07, z * .07 + 4);
            m.vertices.push_back({{x, y, z},
                                  TerrainNormal(x, z),
                                  {x / tile, z / tile},
                                  {float(tint.x * k), float(tint.y * k), float(tint.z * k),
                                   float(std::clamp(alpha(x, z), 0., 1.))}});
        }
    for (int j = 0; j + 1 < nz; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
            const uint32_t a = uint32_t(j * nx + i), b = a + 1, c = a + uint32_t(nx), d = c + 1;
            m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
        }
    return m;
}
} // namespace

MeshData ParadeGround() {
    // 해병대 연병장: 다진 모래 마당. 대열 자리는 발자국으로 흙(층)이 드러난다
    return Patch(-36, 36, -30, 30, 1.5, .035, 4,
                 [](double x, double z) {
                     const double feet =
                         BoxMask(x, z, -9, 9, Layout::Formation.z - 4, Layout::Formation.z + 5, 3);
                     return .15 + .45 * feet * Fbm(x * .4, z * .4) + .3 * Fbm(x * .05, z * .05);
                 },
                 {1, 1, 1, 1});
}

MeshData CourseTrack() {
    const double z1 = Layout::CourseStart.z + 6, z0 = Layout::CourseStart.z - CourseLength - 8;
    const double x0 = LaneX(1) - 2.6, x1 = LaneX(3) + 2.6;
    const auto& wire = CourseLayout()[2];
    return Patch(x0, x1, z0, z1, 1, .03, 3.5,
                 [&](double x, double z) {
                     const double s = Layout::CourseStart.z - z;
                     // 철조망 아래와 출발선 근처는 진흙, 나머지는 바퀴자국처럼 군데군데
                     const double pit =
                         Smooth(wire.start - 3, wire.start, s) *
                         (1 - Smooth(wire.start + wire.length, wire.start + wire.length + 3, s));
                     return std::max(pit, .55 * Smooth(.62, .8, Fbm(x * .3, z * .12)));
                 },
                 {.95f, .92f, .88f, 1});
}

// ================================================================ 건물
MeshData Barracks(Vec3 c, double L, double D, double H, int floors, MeshData& roof, MeshData& glass,
                  MeshData& trim) {
    MeshData walls;
    const Vec4 wall{.93f, .9f, .82f, 1}, base{.55f, .53f, .5f, 1}, white{.92f, .92f, .9f, 1};
    const double y0 = TerrainHeight(c.x, c.z) - .3;
    walls.Box({c.x, y0 + H / 2, c.z}, {L, H, D}, wall, 3);
    walls.Box({c.x, y0 + .45, c.z}, {L + .12, .9, D + .12}, base, 2); // 걸레받이
    // 층 띠
    for (int f = 1; f < floors; ++f)
        trim.Box({c.x, y0 + H * f / floors, c.z}, {L + .16, .18, D + .16}, white, 1);
    // 창문(앞뒤 긴 면) + 창틀
    const double fh = H / floors;
    for (int f = 0; f < floors; ++f)
        for (double x = -L / 2 + 2.4; x <= L / 2 - 2.2; x += 3.3) {
            if (f == 0 && std::abs(x) < 2.2)
                continue; // 현관
            const double wy = y0 + f * fh + fh * .58;
            for (const double side : {1., -1.}) {
                const double z = c.z + side * (D / 2 + .02);
                const double xa = c.x + x - .8, xb = c.x + x + .8;
                if (side > 0)
                    glass.Quad({xa, wy - .65, z}, {xb, wy - .65, z}, {xb, wy + .65, z},
                               {xa, wy + .65, z}, {.12f, .15f, .17f, 1});
                else
                    glass.Quad({xb, wy - .65, z}, {xa, wy - .65, z}, {xa, wy + .65, z},
                               {xb, wy + .65, z}, {.12f, .15f, .17f, 1});
                trim.Box({c.x + x, wy - .7, z}, {1.8, .1, .2}, white, 1);
                trim.Box({c.x + x, wy + .7, z}, {1.8, .08, .12}, white, 1);
                trim.Box({c.x + x, wy, z}, {.07, 1.3, .1}, white, 1);
            }
        }
    // 현관 캐노피·문
    trim.Box({c.x, y0 + 3.0, c.z + D / 2 + 1.1}, {4.6, .22, 2.2}, white, 1);
    for (const double s : {-1.9, 1.9})
        trim.Box({c.x + s, y0 + 1.5, c.z + D / 2 + 2.0}, {.25, 3, .25}, white, 1);
    glass.Quad({c.x - 1.1, y0 + .3, c.z + D / 2 + .03}, {c.x + 1.1, y0 + .3, c.z + D / 2 + .03},
               {c.x + 1.1, y0 + 2.6, c.z + D / 2 + .03}, {c.x - 1.1, y0 + 2.6, c.z + D / 2 + .03},
               {.08f, .1f, .1f, 1});
    // 박공 지붕(처마 0.6m)
    const double eave = .6, ridge = 2.4, top = y0 + H;
    const double xa = c.x - L / 2 - eave, xb = c.x + L / 2 + eave;
    const double za = c.z - D / 2 - eave, zb = c.z + D / 2 + eave;
    const Vec4 r{.62f, .78f, .66f, 1};
    const auto uv = [](double u, double v) { return Vec2{u / 3, v / 3}; };
    const double slope = std::hypot(D / 2 + eave, ridge);
    roof.Quad({xa, top, zb}, {xb, top, zb}, {xb, top + ridge, c.z}, {xa, top + ridge, c.z}, r,
              uv(xa, 0), uv(xb, 0), uv(xb, slope), uv(xa, slope));
    roof.Quad({xb, top, za}, {xa, top, za}, {xa, top + ridge, c.z}, {xb, top + ridge, c.z}, r,
              uv(xb, 0), uv(xa, 0), uv(xa, slope), uv(xb, slope));
    roof.Quad({xa, top - .25, zb}, {xb, top - .25, zb}, {xb, top, zb}, {xa, top, zb}, Shade(r, .6));
    roof.Quad({xb, top - .25, za}, {xa, top - .25, za}, {xa, top, za}, {xb, top, za}, Shade(r, .6));
    // 박공 벽(삼각형을 납작한 사각형으로)
    for (const double side : {-1., 1.}) {
        const double x = c.x + side * L / 2;
        const Vec3 p0{x, top, c.z - D / 2}, p1{x, top, c.z + D / 2}, p2{x, top + ridge * .98, c.z};
        if (side > 0)
            walls.Quad(p1, p0, p2, p2, wall, uv(p1.z, p1.y), uv(p0.z, p0.y), uv(p2.z, p2.y),
                       uv(p2.z, p2.y));
        else
            walls.Quad(p0, p1, p2, p2, wall, uv(p0.z, p0.y), uv(p1.z, p1.y), uv(p2.z, p2.y),
                       uv(p2.z, p2.y));
    }
    return walls;
}

MeshData GateFrame(MeshData& sign) {
    MeshData m;
    const auto& g = Layout::Gate;
    const Vec4 c{.9f, .88f, .84f, 1};
    const double y = TerrainHeight(g.x, g.z);
    for (const double s : {-7.5, 7.5}) {
        m.Box({g.x + s, y + 3.2, g.z}, {1.6, 6.4, 1.6}, c, 2);
        m.Box({g.x + s, y + 6.55, g.z}, {2.0, .3, 2.0}, c, 2);
    }
    m.Box({g.x, y + 7.5, g.z}, {17.2, 1.9, 1.1}, {.2f, .21f, .22f, 1}, 2);
    // 간판: 바깥(+Z) 쪽과 안쪽 모두
    const double z = g.z + .56, w = 13.2, h = 1.6, cy = y + 7.5;
    sign.Quad({g.x - w / 2, cy - h / 2, z}, {g.x + w / 2, cy - h / 2, z},
              {g.x + w / 2, cy + h / 2, z}, {g.x - w / 2, cy + h / 2, z}, {1, 1, 1, 1});
    const double zi = g.z - .56;
    sign.Quad({g.x + w / 2, cy - h / 2, zi}, {g.x - w / 2, cy - h / 2, zi},
              {g.x - w / 2, cy + h / 2, zi}, {g.x + w / 2, cy + h / 2, zi}, {1, 1, 1, 1});
    // 위병소
    m.Box({g.x + 11, y + 1.4, g.z - 2}, {3, 2.8, 3}, c, 2);
    m.Box({g.x + 11, y + 2.95, g.z - 2}, {3.6, .3, 3.6}, {.3f, .32f, .3f, 1}, 2);
    return m;
}

MeshData Flag(double time, double width, double height) {
    MeshData m;
    constexpr int Nx = 16, Ny = 8;
    for (int j = 0; j <= Ny; ++j)
        for (int i = 0; i <= Nx; ++i) {
            const double u = double(i) / Nx, v = double(j) / Ny;
            const double wave = std::sin(u * 7 - time * 5.2 + v * .8) * .16 * u +
                                std::sin(u * 13 - time * 8.1) * .04 * u;
            const double droop = -.12 * u * u;
            m.vertices.push_back(
                {{u * width, -v * height + droop, wave},
                 Vec3{-std::cos(u * 7 - time * 5.2) * .16 * 7 * u / width, 0, 1}.Normalized(),
                 {u, v},
                 {1, 1, 1, 1}});
        }
    for (int j = 0; j < Ny; ++j)
        for (int i = 0; i < Nx; ++i) {
            const uint32_t a = uint32_t(j * (Nx + 1) + i), b = a + 1, c = a + Nx + 1, d = c + 1;
            m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
        }
    return m;
}

MeshData UnitQuad() {
    MeshData m;
    m.Quad({-.5, -.5, 0}, {.5, -.5, 0}, {.5, .5, 0}, {-.5, .5, 0}, {1, 1, 1, 1}, {0, 1}, {1, 1},
           {1, 0}, {0, 0});
    return m;
}

MeshData UnitCylinder(uint32_t segments) {
    MeshData m;
    for (uint32_t i = 0; i <= segments; ++i) {
        const double a = Tau * i / segments, x = std::cos(a), z = std::sin(a);
        m.vertices.push_back({{x, 0, z}, {x, 0, z}, {double(i) / segments, 0}, {1, 1, 1, 1}});
        m.vertices.push_back({{x, 1, z}, {x, 0, z}, {double(i) / segments, 1}, {1, 1, 1, 1}});
    }
    for (uint32_t i = 0; i < segments; ++i) {
        const uint32_t a = i * 2, b = a + 1, c = a + 2, d = a + 3;
        m.indices.insert(m.indices.end(), {a, b, c, c, b, d});
    }
    return m;
}

MeshData Sphere(uint32_t segments) {
    MeshData m;
    const uint32_t rings = segments / 2;
    for (uint32_t j = 0; j <= rings; ++j)
        for (uint32_t i = 0; i <= segments; ++i) {
            const double t = Pi * j / rings, p = Tau * i / segments;
            const Vec3 n{std::sin(t) * std::cos(p), std::cos(t), std::sin(t) * std::sin(p)};
            m.vertices.push_back({n, n, {double(i) / segments, double(j) / rings}, {1, 1, 1, 1}});
        }
    for (uint32_t j = 0; j < rings; ++j)
        for (uint32_t i = 0; i < segments; ++i) {
            const uint32_t a = j * (segments + 1) + i, b = a + 1, c = a + segments + 1, d = c + 1;
            m.indices.insert(m.indices.end(), {a, b, c, b, d, c});
        }
    return m;
}

MeshData Disc(uint32_t segments) {
    MeshData m;
    m.vertices.push_back({{0, 0, 0}, {0, 1, 0}, {.5, .5}, {1, 1, 1, 1}});
    for (uint32_t i = 0; i <= segments; ++i) {
        const double a = Tau * i / segments;
        m.vertices.push_back({{std::cos(a), 0, std::sin(a)},
                              {0, 1, 0},
                              {.5 + .5 * std::cos(a), .5 + .5 * std::sin(a)},
                              {1, 1, 1, 1}});
    }
    for (uint32_t i = 1; i <= segments; ++i)
        m.indices.insert(m.indices.end(), {0, i + 1, i});
    return m;
}

MeshData Ring(double inner, uint32_t segments) {
    MeshData m;
    for (uint32_t i = 0; i <= segments; ++i) {
        const double a = Tau * i / segments, x = std::cos(a), z = std::sin(a);
        m.vertices.push_back({{x * inner, 0, z * inner}, {0, 1, 0}, {0, 0}, {1, 1, 1, 1}});
        m.vertices.push_back({{x, 0, z}, {0, 1, 0}, {1, 0}, {1, 1, 1, 1}});
    }
    for (uint32_t i = 0; i < segments; ++i) {
        const uint32_t a = i * 2, b = a + 1, c = a + 2, d = a + 3;
        m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
    }
    return m;
}

MeshData LaneMarkers() {
    MeshData m;
    const auto& r = Layout::RangeLine;
    const Vec4 white{.92f, .9f, .85f, 1}, red{.7f, .1f, .08f, 1};
    // 사선 흰 줄 + 레인 기둥(빨강/흰 줄무늬)
    m.Box({r.x, TerrainHeight(r.x, r.z) + .03, r.z + .4}, {30, .04, .25}, white, 1);
    for (int lane = -3; lane <= 3; ++lane) {
        const double x = r.x + lane * 4.2 + 2.1;
        for (const double d : {0., 25., 50., 100.}) {
            const double z = r.z - d, y = TerrainHeight(x, z);
            for (int k = 0; k < 4; ++k)
                m.Box({x, y + .2 + k * .4, z}, {.12, .4, .12}, k % 2 ? white : red, 1);
        }
    }
    return m;
}

// ================================================================ 흩뿌림
std::vector<Scatter> GrassClumps() {
    std::vector<Scatter> out;
    for (int i = 0; i < 5200 && out.size() < 800; ++i) {
        const double x = -150 + 280 * Hash(i * 1.37, 2.1), z = -190 + 300 * Hash(i * 2.71, 5.3);
        const double play = PlayMask(x, z);
        const double clump = Fbm(x * .05 + 3, z * .05);
        if (play > .35 || x > 112 || clump < .42 || Hash(i, 9) > .5 + .6 * (1 - play))
            continue;
        // 무리 지어 난다: 근처에 몇 포기 더
        for (int k = 0; k < 3; ++k) {
            const double px = x + (Hash(i, k + 1) - .5) * 2.2, pz = z + (Hash(i, k + 7) - .5) * 2.2;
            out.push_back({{px, TerrainHeight(px, pz) - .03, pz},
                           Hash(i, k + 3) * Tau,
                           .8 + .7 * Hash(i, k + 4)});
        }
    }
    return out;
}

std::vector<Scatter> Boulders() {
    std::vector<Scatter> out;
    for (int i = 0; i < 400 && out.size() < 46; ++i) {
        const double x = -180 + 300 * Hash(i * 3.1, 1.7), z = -220 + 330 * Hash(i * 1.9, 4.4);
        if (PlayMask(x, z) > .05 || x > 140 || out.size() >= 30)
            continue;
        out.push_back({{x, TerrainHeight(x, z) - .4, z}, Hash(i, 2) * Tau, .7 + 1.6 * Hash(i, 3)});
    }
    // 해변 바위
    for (int i = 0; i < 14; ++i) {
        const double z = -150 + i * 22 + 9 * Hash(i, 5), x = 128 + 20 * Hash(i, 6);
        if (std::abs(z - Layout::BoatLane) < 18)
            continue;
        out.push_back({{x, TerrainHeight(x, z) - .5, z}, Hash(i, 7) * Tau, .9 + 1.2 * Hash(i, 8)});
    }
    return out;
}

std::vector<Scatter> Crates() {
    // 사격장·투척장 탄약 상자 더미
    const auto& r = Layout::RangeLine;
    const auto& t = Layout::ThrowLine;
    std::vector<Scatter> out;
    for (int i = 0; i < 4; ++i)
        out.push_back({{r.x - 17 + (i % 2) * .9, TerrainHeight(r.x - 17, r.z + 3) + (i / 2) * .5,
                        r.z + 3 + (i % 2) * .2},
                       .1 * i,
                       1});
    for (int i = 0; i < 3; ++i)
        out.push_back({{t.x + 8 + i * .95, TerrainHeight(t.x + 8, t.z + 4), t.z + 4}, .05 * i, 1});
    return out;
}
} // namespace BootCamp
