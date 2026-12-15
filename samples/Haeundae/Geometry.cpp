#include "Geometry.hpp"
#include <algorithm>
#include <stdexcept>

namespace Haeundae {

Vec4 Tint(Vec4 c, double brightness) {
    const float k = static_cast<float>(brightness);
    return {c.x * k, c.y * k, c.z * k, c.w};
}

Vec4 MixColor(Vec4 a, Vec4 b, double t) {
    const float k = static_cast<float>(t);
    return {std::lerp(a.x, b.x, k), std::lerp(a.y, b.y, k), std::lerp(a.z, b.z, k), 1};
}

Mat4 Place(Vec3 p, double angle, Vec3 scale) {
    return Mat4::Translate(p) * Mat4::RotateY(angle) * Mat4::Scale(scale);
}

Material3D Matte(float roughness) {
    Material3D result;
    result.alphaMode = MaterialAlphaMode::Opaque;
    result.roughness = roughness;
    result.specularAntialiasing = true;
    result.gpuInstancing = true;
    return result;
}

double Hash(uint32 n) {
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    n *= 0x846ca68bu;
    n ^= n >> 16;
    return double(n >> 8) / 16777216.;
}

std::string Utf8(const std::filesystem::path& path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

void Draft::Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 color, Vec2 tile, Vec2 uv) {
    const uint32 i = static_cast<uint32>(vertices.size());
    const auto n = (b - a).Cross(d - a).Normalized();
    vertices.insert(vertices.end(), {{a, n, uv, color},
                                     {b, n, {uv.x + tile.x, uv.y}, color},
                                     {c, n, uv + tile, color},
                                     {d, n, {uv.x, uv.y + tile.y}, color}});
    indices.insert(indices.end(), {i, i + 1, i + 2, i, i + 2, i + 3});
}

void Draft::Box(Vec3 p, Vec3 size, Vec4 color, Vec2 tile, double yaw) {
    const auto x = Vec3{std::cos(yaw), 0, -std::sin(yaw)} * (size.x * .5);
    const auto z = Vec3{std::sin(yaw), 0, std::cos(yaw)} * (size.z * .5);
    const Vec3 y{0, size.y * .5, 0};
    const auto face = [&](Vec3 q, Vec3 u, Vec3 v) {
        Quad(q - u - v, q + u - v, q + u + v, q - u + v, color, tile);
    };
    face(p + x, z * -1, y);
    face(p - x, z, y);
    face(p + z, x, y);
    face(p - z, x * -1, y);
    face(p + y, z, x);
    face(p - y, x, z);
}

void Draft::Rod(Vec3 a, Vec3 b, double radius, Vec4 color, int sides, double end) {
    if (end < 0)
        end = radius;
    const auto n = (b - a).Normalized();
    const auto u = n.Cross(std::abs(n.y) > .95 ? Vec3{1, 0, 0} : Vec3{0, 1, 0}).Normalized();
    const auto v = n.Cross(u);
    const auto base = static_cast<uint32>(vertices.size());
    for (int i = 0; i <= sides; ++i) {
        const double t = double(i) / sides;
        const auto r = u * std::cos(Tau * t) + v * std::sin(Tau * t);
        const auto normal = (r * Distance(a, b) + n * (radius - end)).Normalized();
        vertices.push_back({a + r * radius, normal, {t, 0}, color});
        vertices.push_back({b + r * end, normal, {t, 1}, color});
        if (i > 0) {
            const uint32 j = base + 2 * (i - 1);
            indices.insert(indices.end(), {j, j + 2, j + 1, j + 2, j + 3, j + 1});
            if (i > 1 && i < sides)
                indices.insert(indices.end(), {base, j + 2, j, base + 1, j + 1, j + 3});
        }
    }
}

void Draft::Oval(Vec3 p, Vec3 r, Vec4 color, int sides, int rows, double rugged) {
    for (int i = 0; i <= rows; ++i) {
        const double v = double(i) / rows;
        const double a = (v - .5) * Tau * .5;
        for (int j = 0; j <= sides; ++j) {
            const double t = double(j) / sides;
            const double b = t * Tau;
            const double dx = std::cos(b) * std::cos(a), dy = std::sin(a),
                         dz = std::sin(b) * std::cos(a);
            const double noise =
                (Hash(i * 141 + ((i == 0 || i == rows) ? 0 : j % sides)) - .5) * rugged;
            const auto n = Vec3{dx / r.x, dy / r.y, dz / r.z}.Normalized();
            vertices.push_back({p + Vec3{dx * r.x, dy * r.y, dz * r.z} * (1. + noise),
                                n,
                                {t, v},
                                Tint(color, .87 + .13 * dy + noise * .53)});
        }
    }
    Grid(uint32(sides + 1), uint32(rows + 1));
}

void Draft::Grid(uint32 columns, uint32 rows) {
    const auto start = static_cast<uint32>(vertices.size()) - columns * rows;
    for (uint32 i = 0; i + 1 < rows; ++i)
        for (uint32 j = 0; j + 1 < columns; ++j) {
            const auto a = start + i * columns + j, b = a + columns;
            indices.insert(indices.end(), {a, b, a + 1, a + 1, b, b + 1});
        }
}

void Draft::Upload(GpuDevice& gpu, Mesh3D& mesh) {
    if (!mesh.Upload(&gpu, vertices, indices))
        throw std::runtime_error("Mesh upload failed");
    vertices.clear();
    indices.clear();
}

Batch& District::Add(Draft& draft, Material3D material, bool placed) {
    auto& batch = batches.emplace_back();
    draft.Upload(gpu, batch.mesh);
    batch.material = std::move(material);
    if (placed)
        batch.models.push_back(Mat4::Identity());
    return batch;
}

size_t District::Count() const {
    size_t count = 0;
    for (const auto& b : batches)
        count += b.models.size();
    return count;
}

void District::Draw(Renderer3D::Context& renderer) {
    for (auto& b : batches)
        for (const auto& m : b.models)
            if (b.maps.baseColor)
                renderer.DrawMeshWithTextures(b.mesh, m, b.material, b.maps);
            else
                renderer.DrawMesh(b.mesh, m, b.material);
}

namespace {
void Umbrella(Draft& d, Vec4 canvas, int scheme) {
    d.Rod({0, -.15, 0}, {0, 2.55, 0}, .023, Porcelain, 10);
    constexpr int panels = 10;
    constexpr int arc = 6;
    const auto position = [](int i, int j, double r) {
        const double k = double(j) / arc;
        const double a = Tau * (i + k) / panels;
        const double sag = std::sin(k * Tau * .5);
        const double y = 2.58 - .24 * r - .36 * r * r - .047 * r * sag;
        const double q = r * (1.53 - .07 * sag);
        return Vec3{std::cos(a) * q, y, std::sin(a) * q};
    };
    for (int i = 0; i < panels; ++i) {
        const auto color = i % 2 || scheme == 1 ? canvas : Porcelain;
        const auto hem = i % 2 || scheme == 1 ? Porcelain : canvas;
        d.Rod({0, 2.43, 0}, position(i, 0, 1.), .012, Chrome, 5);
        d.Rod({0, 2.02, 0}, position(i, 0, .58), .009, Chrome, 4);
        for (int j = 0; j < arc; ++j) {
            constexpr double rings[]{.014, .34, .69, .91, .96, 1.};
            for (int k = 0; k < 5; ++k)
                d.Quad(position(i, j, rings[k]), position(i, j + 1, rings[k]),
                       position(i, j + 1, rings[k + 1]), position(i, j, rings[k + 1]),
                       k == 3 ? hem : color);
            const auto a = position(i, j, 1.), b = position(i, j + 1, 1.);
            const auto drape = [](int k) {
                return Vec3{0, -.09 - .075 * std::sin(Tau * .5 * k / arc), 0};
            };
            d.Quad(a, b, b + drape(j + 1), a + drape(j), color);
        }
    }
    d.Oval({0, 2.59, 0}, {.079, .068, .079}, Porcelain);
    for (double side : {-1., 1.}) {
        const Vec3 p{.14 * side, .255, .565 * side};
        for (double k : {-.332, .332}) {
            const auto o = p + Vec3{0, 0, k};
            d.Rod(o + Vec3{.93, 0, 0}, o + Vec3{-.32, 0, 0}, .025, Porcelain, 5);
            d.Rod(o + Vec3{-.32, 0, 0}, o + Vec3{-.94, .475, 0}, .026, Porcelain, 5);
            for (double h : {-.31, .71})
                d.Rod(o + Vec3{h, -.335, 0}, o + Vec3{h, 0, 0}, .03, Porcelain, 5);
        }
        d.Box(p + Vec3{.304, 0, 0}, {1.235, .05, .632}, Tint(canvas, .67));
        for (int j = 0; j < 8; ++j) {
            const double z = (j - 4) * .079;
            d.Quad(p + Vec3{-.32, 0, z}, p + Vec3{-.32, 0, z + .079},
                   p + Vec3{-.94, .475, z + .079}, p + Vec3{-.94, .475, z},
                   j % 2 ? Porcelain : canvas);
        }
    }
}

void Tower(Draft& d) {
    for (double x : {-1., 1.})
        for (double z : {-1., 1.}) {
            d.Rod({x, -.55, z}, {x * .9, 2.27, z * .9}, .075, Porcelain);
            d.Rod({x * .9, 2.27, z * .9}, {x * .9, 4.52, z * .9}, .044, Signal);
            d.Rod({x * .96, .16, z * .96}, {-x * .9, 2.2, z * .9}, .04, Porcelain);
            d.Rod({x * .96, .16, z * .96}, {x * .9, 2.2, -z * .9}, .04, Porcelain);
        }
    d.Box({0, 2.26, 0}, {2.6, .15, 2.65}, Signal);
    d.Box({0, 4.54, 0}, {2.83, .16, 2.93}, Signal);
    d.Box({0, 4.65, 0}, {2.57, .08, 2.62}, Porcelain);
    d.Box({0, 2.83, 0}, {2., .93, 2.}, Porcelain);
    d.Box({0, 3.31, 0}, {2.17, .12, 2.17}, Signal);
    d.Box({1.012, 2.83, 0}, {.04, .62, .19}, Signal);
    d.Box({1.015, 2.83, 0}, {.04, .19, .62}, Signal);
    for (int j = 0; j < 8; ++j)
        d.Box({-2.23 + j * .12, j * .295, 0}, {.25, .076, .86}, Timber);
    for (double z : {-.42, .42}) {
        d.Rod({-2.28, -.05, z}, {-1.26, 2.23, z}, .06, Porcelain);
        d.Rod({-2.28, .85, z}, {-1.2, 3.13, z}, .043, Porcelain);
        d.Rod({-2.28, -.05, z}, {-2.28, .85, z}, .043, Porcelain);
    }
    d.Rod({-.8, 4.6, 0}, {-.8, 6.35, 0}, .025, Chrome);
    for (int i = 0; i < 8; ++i) {
        const auto flag = [](int j) {
            return Vec3{-.8 - .125 * j, 6.25 - .014 * j, .085 * std::sin(j)};
        };
        const Vec3 offset{0, -.49, 0};
        d.Quad(flag(i), flag(i + 1), flag(i + 1) + offset, flag(i) + offset, Gold);
    }
}

void Shell(Draft& d, Vec4 shade) {
    for (int i = 0; i <= 24; ++i) {
        const double r = .03 + .97 * double(i) / 24;
        for (int j = 0; j <= 80; ++j) {
            const double t = double(j) / 80;
            const double a = (t - .5) * 2.21;
            const double ridge = .5 + .5 * std::cos(17 * Tau * t);
            const double size = r * (.88 + .023 * ridge + .11 * std::cos(a * 2.));
            const auto x = std::sin(a) * size, z = std::cos(a) * size;
            const double y = (.2 * (1 - a * a * .7) + .027 * ridge) * std::sin(r * Tau * .48) +
                             .003 * std::sin(r * 130.);
            const Vec3 n{x * .75 + .35 * std::sin(17 * Tau * t), 1, z - .51};
            const auto c = MixColor(shade, Porcelain, .5 * ridge + .21 * std::sin(r * 23.) + .24);
            d.vertices.push_back({{x, y, z - .45}, n.Normalized(), {t, r}, c});
        }
    }
    d.Grid(81, 25);
    for (uint32 i = 0; i < 76; ++i) {
        const double angle = Tau * Hash(8193 + i);
        const double r = .43 + .85 * std::pow(Hash(790 + 118 * i), 2.);
        const double size = .005 + .012 * Hash(i + 1881);
        const auto c = i % 7 == 0 ? Tint(Timber, .45) : MixColor(Timber, Porcelain, Hash(i + 776));
        d.Oval({std::cos(angle) * r, .003, std::sin(angle) * r}, {size, size * .77, size * .85}, c,
               6, 3, .35);
    }
}
} // namespace

void District::BuildBeach(const std::filesystem::path&) {
    Draft d;
    const Vec4 azure{.021f, .25f, .56f, 1};
    const Vec4 mint{.015f, .46f, .46f, 1};
    const std::array colors{azure, Signal, Gold, mint, Navy};
    std::array<Batch*, 5> rows{};
    auto fabric = Matte(.8f);
    fabric.surface.emplace().model = SurfaceModel::Cloth;
    fabric.surface->sheen = .16f;
    for (size_t i = 0; i < colors.size(); ++i) {
        Umbrella(d, colors[i], int(i));
        rows[i] = &Add(d, fabric, false);
    }
    for (int group = -8; group <= 8; ++group) {
        const int palette = (group + 10) % 5;
        const double start = group * 79.;
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 12; ++col) {
                const double z = start + (col - 5.5) * 4.44;
                const auto p = BeachPoint(-20. - row * 5.16 - 1.4 * std::sin(.031 * z), z);
                rows[palette]->models.push_back(Place(p, std::atan(.00034 * z)));
            }
    }
    Tower(d);
    auto& towers = Add(d, Matte(), false);
    for (int k = -4; k <= 3; ++k)
        towers.models.push_back(Place(BeachPoint(-15.3, 39. + 158 * k), .045 * k));
    Shell(d, {.76f, .28f, .13f, 1});
    auto shellMat = Matte(.38f);
    shellMat.surface.emplace().clearCoat = .24f;
    auto& shells = Add(d, shellMat, false);
    const auto placeShell = [](double d, double z, double size, double yaw) {
        const auto a = SwashPoint(d, z);
        const auto dx = SwashPoint(d + .001, z).y - a.y;
        const auto dz = SwashPoint(d, z + .001).y - a.y;
        return Mat4::Translate(a) * Mat4::RotateZ(std::atan(dx * 1000.)) *
               Mat4::RotateX(-std::atan(dz * 1000.)) * Mat4::RotateY(yaw) *
               Mat4::Scale({size, .94 * size, size});
    };
    for (uint32 i = 0; i < 260; ++i) {
        const double z = Hash(85 + i) * 1440. - 720.;
        const double size = .012 + .041 * Hash(98 + i);
        shells.models.push_back(
            placeShell(-3.35 - Hash(i + 12) * 5.55, z, size, Hash(351 + i) * Tau));
    }
    shells.models.push_back(placeShell(-8.285, 122.976, .019, .38));
    for (int k = 0; k < 4; ++k) {
        const auto color = std::array{Tint(Timber, .53), Porcelain, Tint(Chrome, .44), Timber}[k];
        d.Oval({}, {.58, .26, .42}, color, 8, 4, .41);
        auto& gravel = Add(d, Matte(.62f), false);
        for (uint32 i = 0; i < 173; ++i) {
            const uint32 seed = i * 1009 + k * 1131 + 12;
            const auto size = .003 + .026 * std::pow(Hash(seed + 11), 3);
            const auto p = BeachPoint(-2.9 - 3.5 * Hash(seed), (Hash(seed + 5) - .5) * 1400.);
            gravel.models.push_back(Place(p, Hash(seed + 3) * Tau, {size, size, size}));
        }
    }
}

void BuildBuoy(Draft& d) {
    d.Oval({0, .015, 0}, {.31, .29, .31}, Signal, 18, 10);
    d.Rod({0, -.055, 0}, {0, .05, 0}, .315, Porcelain, 20);
    d.Rod({0, .267, 0}, {0, .413, 0}, .077, Navy, 12);
    d.Rod({0, .402, 0}, {0, .466, 0}, .063, Gold, 12);
}

void BuildDinghy(Draft& d, bool sail) {
    for (double side : {-1., 1.}) {
        for (int k = 0; k < 13; ++k) {
            const auto sidePoint = [&](int i, double t) {
                const double u = 2. * i / 13. - 1.;
                const double width =
                    (.79 + .45 * t) * (1. - .92 * std::pow(std::abs(u), u < 0 ? 8 : 2.3));
                return Vec3{side * width, -.38 + t + .2 * u * u, u * 4.2};
            };
            for (int j = 0; j < 3; ++j) {
                constexpr double levels[]{0, .42, .53, 1};
                d.Quad(sidePoint(k, levels[j]), sidePoint(k + 1, levels[j]),
                       sidePoint(k + 1, levels[j + 1]), sidePoint(k, levels[j + 1]),
                       j == 0   ? Signal
                       : j == 1 ? Navy
                                : Porcelain);
            }
            d.Rod(sidePoint(k, 1.), sidePoint(k + 1, 1.), .055, Timber, 5);
        }
    }
    d.Box({0, .56, -.36}, {1.95, .18, 5.95}, Timber);
    d.Box({0, .89, -.71}, {1.74, .71, 2.78}, Porcelain);
    d.Box({0, 1.04, -.71}, {1.78, .33, 2.83}, Navy);
    if (sail) {
        d.Rod({0, .6, 1}, {0, 11.6, 1}, .078, Porcelain, 8, .04);
        d.Rod({0, 1.7, 1}, {0, 1.7, -3.75}, .068, Chrome);
        for (double side : {-1., 1.})
            for (int j = 0; j < 12; ++j) {
                const auto sailPoint = [=](int i, double t) {
                    const double p = i / 12.;
                    return Vec3{.62 * std::sin(Tau * .5 * p) * (1 - t), 1.87 + 9.26 * t,
                                1. + side * p * (1. - t) * (side < 0 ? 4.7 : 2.82)};
                };
                for (int i = 0; i < 10; ++i) {
                    const auto a = i * .098, b = (i + 1) * .098;
                    d.Quad(sailPoint(j, a), sailPoint(j + 1, a), sailPoint(j + 1, b),
                           sailPoint(j, b),
                           i == 6   ? Signal
                           : i == 5 ? Navy
                                    : Porcelain);
                }
            }
    } else {
        d.Box({0, 1.34, -.7}, {2.19, .15, 3.25}, Porcelain);
        d.Rod({0, 1.4, 0}, {0, 3.4, 0}, .06, Chrome);
    }
}
} // namespace Haeundae
