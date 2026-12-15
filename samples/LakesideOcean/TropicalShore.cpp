#include "TropicalShore.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace LuxEngine;

constexpr double SeaLevel = .16;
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

double TileNoise(double u, double v, uint32 frequency, uint32 seed) {
    const auto x = static_cast<uint32>(u * frequency), z = static_cast<uint32>(v * frequency);
    const double s = Smooth(0, 1, u * frequency - x), t = Smooth(0, 1, v * frequency - z);
    const auto at = [&](uint32 dx, uint32 dz) {
        return Hash(((x + dx) % frequency) * 0x9e3779b9u ^ ((z + dz) % frequency) * 0x85ebca6bu ^
                    seed);
    };
    return std::lerp(std::lerp(at(0, 0), at(1, 0), s), std::lerp(at(0, 1), at(1, 1), s), t);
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

uint8 Byte(double value) {
    return static_cast<uint8>(std::lround(std::clamp(value, 0., 1.) * 255));
}

uint8 Srgb(double linear) {
    return Byte(linear < .0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1. / 2.4) - .055);
}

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

void SurfaceTextures(GpuDevice& gpu, std::array<GpuTexture, 3>& maps, bool stone) {
    constexpr uint32 Size = 512;
    std::vector<std::array<uint8, 4>> color(Size * Size), normal(Size * Size),
        roughness(Size * Size);
    std::vector<double> heights(Size * Size);
    const auto index = [](uint32 x, uint32 z) { return (z % Size) * Size + x % Size; };
    for (uint32 z = 0; z < Size; ++z)
        for (uint32 x = 0; x < Size; ++x) {
            const double u = static_cast<double>(x) / Size, v = static_cast<double>(z) / Size;
            const double broad = TileNoise(u, v, 7, 1427);
            const double small = TileNoise(u, v, 39, 5089);
            const double grain = TileNoise(u, v, 171, 3167);
            const double speck = Hash((x * 0x9e3779b9u) ^ (z * 0x85ebca6bu));
            const auto i = index(x, z);
            Vec3 albedo;
            double rough;
            if (stone) {
                const double mica = Smooth(.86, .99, speck) * Smooth(.40, .68, grain);
                const double dark = Smooth(.52, .85, small) * Smooth(.63, .86, grain);
                const double vein = Smooth(.88, .99, std::cos(Tau * (v * 2 + u + .24 * broad)));
                const double shade = .075 * (broad - .5) + .11 * (grain - .5) + .12 * mica -
                                     .20 * dark + .046 * vein;
                albedo = Vec3{.37, .346, .316} + Vec3{shade, shade, shade * .92};
                rough = .79 + .135 * small - .11 * mica;
                heights[i] = .007 * (broad - .5) + .004 * (small - .5) + .0018 * (grain - .5);
            } else {
                const double shell = Smooth(.95, .999, speck) * Smooth(.47, .78, grain);
                const double pit = Smooth(.77, .95, grain) * (1 - small);
                const double shade = .085 * (broad - .5) + .085 * (small - .5) +
                                     .064 * (grain - .5) + .088 * shell - .13 * pit;
                albedo = Vec3{.77, .709, .588} + Vec3{shade, shade, shade * .91};
                rough = .85 + .115 * small - .09 * shell;
                heights[i] = .0031 * (small - .5) + .0011 * (grain - .5) + .0002 * (speck - .5);
            }
            color[i] = {Srgb(albedo.x), Srgb(albedo.y), Srgb(albedo.z), 255};
            roughness[i] = {Byte(rough), Byte(rough), Byte(rough), 255};
        }
    const double scale = Size / (stone ? 3.2 : 1.65) * .5;
    for (uint32 z = 0; z < Size; ++z)
        for (uint32 x = 0; x < Size; ++x) {
            const double dx = (heights[index(x + Size - 1, z)] - heights[index(x + 1, z)]) * scale;
            const double dz = (heights[index(x, z + Size - 1)] - heights[index(x, z + 1)]) * scale;
            const Vec3 n = Vec3{dx, dz, 1}.Normalized();
            normal[index(x, z)] = {Byte(.5 + .5 * n.x), Byte(.5 + .5 * n.y), Byte(.5 + .5 * n.z),
                                   255};
        }
    constexpr TextureSampling repeat{true, TextureAddressMode::Repeat, true, false};
    constexpr TextureSampling repeatNormal{true, TextureAddressMode::Repeat, true, true,
                                           TextureMipSemantic::NormalVariance};
    if (!maps[0].Initialize(&gpu, Size, Size, color.data(), TextureFilter::Linear,
                            TextureColorSpace::Srgb, repeat) ||
        !maps[1].Initialize(&gpu, Size, Size, normal.data(), TextureFilter::Linear,
                            TextureColorSpace::Linear, repeatNormal) ||
        !maps[2].Initialize(&gpu, Size, Size, roughness.data(), TextureFilter::Linear,
                            TextureColorSpace::Linear, repeat))
        throw std::runtime_error("Could not upload tropical beach materials");
}

Vec2 PhotographicSandUv(double x, double z) {
    constexpr double tile = 2.6;
    const double across = (.8 * x + .6 * z) / tile;
    const double along = (-.6 * x + .8 * z) / tile;
    const double u = across + .36 * std::sin(.85 * along + 1.9) + .24 * std::sin(1.18 * along + .4);
    const double v = along + .42 * std::sin(.73 * u + .4) + .19 * std::sin(1.43 * u + 1.7);
    return {u + .17, v};
}

Geometry Beach(bool wet, bool photographic) {
    const uint32 width = photographic ? 93u : 67u;
    const uint32 rows = photographic ? 301u : 189u;
    Geometry out;
    out.vertices.reserve(width * rows);
    out.indices.reserve((width - 1) * (rows - 1) * 6);
    const double step = (188 * 1.35) / (rows - 1);
    for (uint32 row = 0; row < rows; ++row) {
        const double z = -164 + static_cast<double>(row) * step;
        const double shore = TropicalShoreline(z);
        for (uint32 column = 0; column < width; ++column) {
            const double u = static_cast<double>(column) / (width - 1);
            const double d = -1.85 + (wet ? 145 * std::pow(u, 2.18) : -71 * std::pow(1 - u, 2.12));
            const double x = shore + d;
            const double y = TropicalBed(x, z);
            const auto normal = Vec3{TropicalBed(x - .035, z) - TropicalBed(x + .035, z), .07,
                                     TropicalBed(x, z - .035) - TropicalBed(x, z + .035)}
                                    .Normalized();
            const double damp =
                Smooth(photographic ? -4.5 : -3.4, -.1, d) * (1 - .58 * Smooth(.2, 3, d));
            const double mottled =
                .5 + .28 * std::sin(.47 * x - .21 * z) + .19 * std::cos(.28 * x + .68 * z);
            const double reef =
                Smooth(3.4, 10., d) * (1 - .64 * Smooth(18., 42., d)) * Smooth(.32, .86, mottled);
            const double dune = 1 - .12 * Smooth(-7., -31., d);
            const double tint =
                dune * (1 - (photographic ? .43 : .45) * damp) * (.92 + .10 * mottled);
            const Vec3 pale{tint, tint * (1 - .035 * damp), tint * (1 - .09 * damp)};
            const Vec3 colored = pale * (1 - .52 * reef) + Vec3{.23, .34, .27} * reef;
            const Vec2 uv =
                photographic ? PhotographicSandUv(x, z) : Vec2{x / 1.65 + .17, z / 1.65};
            out.vertices.push_back({{x, y, z}, normal, uv, Color(colored)});
            if (column + 1 < width && row + 1 < rows) {
                const uint32 a = row * width + column, b = a + width;
                out.indices.insert(out.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
    }
    return out;
}

struct RockSpec {
    double x, z;
    Vec3 radius;
    double rotation;
};

Mat4 ScannedRockTransform(const RockSpec& rock, size_t asset) {
    struct ScanBounds {
        Vec3 centerAtBed;
        Vec3 span;
    };

    constexpr std::array scans{ScanBounds{{-.1121, -.0736, -.0333}, {1.2721, 1.0038, 1.8303}},
                               ScanBounds{{-.0031, -.0019, -.0178}, {.1689, .1437, .3203}}};
    const auto& scan = scans[asset];
    const auto& radius = rock.radius;
    const auto& span = scan.span;
    const double bed = TropicalBed(rock.x, rock.z) - .24 * radius.y;
    return Mat4::Translate({rock.x, bed, rock.z}) * Mat4::RotateY(rock.rotation) *
           Mat4::Scale({2 * radius.x / span.x, 1.74 * radius.y / span.y, 2 * radius.z / span.z}) *
           Mat4::Translate(scan.centerAtBed * -1);
}

void Boulder(Geometry& out, const RockSpec& rock, uint32 seed, bool foreground) {
    const uint32 Rings = foreground ? 25u : 17u, Sides = foreground ? 40u : 28u;
    const auto start = static_cast<uint32>(out.vertices.size());
    const double lean = .15 * (2 * Hash(seed + 22) - 1);
    const double yaw = rock.rotation;
    const double c = std::cos(yaw), s = std::sin(yaw);
    const double baseY = TropicalBed(rock.x, rock.z);
    const double damp = Smooth(-3., .6, rock.x - TropicalShoreline(rock.z));
    const double repeat = static_cast<double>(std::lround(Tau * rock.radius.z / 3.2));
    const auto surface = [&](double theta, double phi) {
        const Vec3 n{std::sin(theta) * std::cos(phi), std::cos(theta),
                     std::sin(theta) * std::sin(phi)};
        const double phase = rock.rotation * 4;
        const double shape = 1 + .093 * std::sin(n.x * 5.8 + n.y * 3.1 + n.z * 4.7 + phase) +
                             .057 * std::cos(n.x * 8.7 - n.y * 6.9 + n.z * 7.3 + phase) +
                             .027 * std::sin(n.x * 17.4 + n.y * 8.6 - n.z * 11.1 + phase);
        const auto axis = [](double value) {
            return std::copysign(std::pow(std::abs(value), .85), value);
        };
        const double x = shape * axis(n.x) * rock.radius.x + lean * n.y * rock.radius.y;
        const double y = shape * axis(n.y) * rock.radius.y;
        const double z = shape * axis(n.z) * rock.radius.z;
        return Vec3{rock.x + x * c + z * s, baseY + .49 * rock.radius.y + y,
                    rock.z - x * s + z * c};
    };
    for (uint32 ring = 0; ring <= Rings; ++ring)
        for (uint32 column = 0; column <= Sides; ++column) {
            const double u = static_cast<double>(column) / Sides;
            const double v = static_cast<double>(ring) / Rings;
            const double theta = Pi * v, phi = Tau * u;
            const auto p = surface(theta, phi);
            const double safeTheta = std::clamp(theta, .001, Pi - .001);
            const auto along = surface(safeTheta, phi + .003) - surface(safeTheta, phi - .003);
            const auto down = surface(safeTheta + .001, phi) - surface(safeTheta - .001, phi);
            const auto normal = along.Cross(down).Normalized();
            const double wet = (1 - Smooth(SeaLevel - .08, SeaLevel + .86, p.y)) * damp;
            const double shade = (.85 + .17 * Hash(seed + 13)) * (1 - .40 * wet);
            const double mineral = .027 * std::sin(p.x * 4 + p.y * 1.9 - p.z * 1.2);
            const auto tint = Color({shade + mineral, shade + .5 * mineral, shade - .4 * mineral});
            out.vertices.push_back(
                {p,
                 normal,
                 {u * repeat + .17 * seed, v * Pi * rock.radius.y / 3.2 + .23 * seed},
                 tint});
            if (ring < Rings && column < Sides) {
                const uint32 a = start + ring * (Sides + 1) + column, b = a + Sides + 1;
                if (ring != 0)
                    out.indices.insert(out.indices.end(), {a, a + 1, b});
                if (ring + 1 != Rings)
                    out.indices.insert(out.indices.end(), {a + 1, b + 1, b});
            }
        }
}

void Blade(Geometry& out, Vec3 start, Vec3 end, double width, double ridge, Vec3 green) {
    const Vec3 tangent = (end - start).Normalized();
    const Vec3 anchor = std::abs(tangent.y) < .94 ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 side = anchor.Cross(tangent).Normalized();
    const Vec3 normal = tangent.Cross(side).Normalized();
    const Vec3 center = start + (end - start) * .43;
    const auto i = static_cast<uint32>(out.vertices.size());
    out.vertices.push_back({start, normal, {}, Color(green * .63)});
    out.vertices.push_back(
        {center - side * width, (normal - side * .26).Normalized(), {}, Color(green * .84)});
    out.vertices.push_back({center + normal * ridge, normal, {}, Color(green * 1.06)});
    out.vertices.push_back(
        {center + side * width, (normal + side * .26).Normalized(), {}, Color(green * .93)});
    out.vertices.push_back({end, normal, {}, Color(green * .90 + Vec3{.014, .007, 0})});
    out.indices.insert(out.indices.end(), {i, i + 1, i + 2, i, i + 2, i + 3, i + 1, i + 4, i + 2,
                                           i + 2, i + 4, i + 3});
}

void Palm(Geometry& wood, Geometry& leaves, double x, double z, double height, double lean,
          double turn, uint32 seed) {
    constexpr uint32 Sides = 11;
    const uint32 rings = static_cast<uint32>(height * 14);
    const Vec3 base{x, TropicalBed(x, z) - .04, z};
    const auto trunk = [&](double t) {
        return base + Vec3{lean * std::pow(t, 1.46), height * t,
                           .39 * lean * std::sin(t * 2.5 + turn) * t};
    };
    const auto first = static_cast<uint32>(wood.vertices.size());
    for (uint32 i = 0; i <= rings; ++i) {
        const double t = static_cast<double>(i) / rings;
        const double ring = i % 2 ? 1.03 : .98;
        const double radius = ring * (.12 + .047 * (1 - t) + .18 * std::exp(-t * 18));
        for (uint32 j = 0; j <= Sides; ++j) {
            const double angle = Tau * j / Sides;
            const Vec3 n{std::cos(angle), .045, std::sin(angle)};
            const double tone =
                (i % 2 ? .90 : 1.04) * (.90 + .16 * Hash(seed + i * 57 + j % Sides));
            const Vec3 color =
                (Vec3{.29, .23, .174} * (1 - .42 * t) + Vec3{.148, .24, .072} * (.42 * t)) * tone;
            wood.vertices.push_back({trunk(t) + n * radius, n.Normalized(), {}, Color(color)});
            if (i < rings && j < Sides) {
                const uint32 a = first + i * (Sides + 1) + j, b = a + Sides + 1;
                wood.indices.insert(wood.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
    }
    const auto crown = trunk(1);
    constexpr uint32 Fronds = 12, Pairs = 18;
    for (uint32 f = 0; f < Fronds; ++f) {
        const double roll = Hash(seed + 13 * f), phase = f * 2.39996 + turn + .42 * roll;
        const Vec3 radial{std::cos(phase), 0, std::sin(phase)};
        const Vec3 side{-radial.z, 0, radial.x};
        const double span = (1.72 + 1.19 * roll) * (.67 + .046 * height);
        const double droop = .48 + .77 * Hash(seed + 97 * f);
        const auto stem = [&](double t) {
            const double arch = span * (.30 * std::sin(Pi * t) - .49 * droop * t * t);
            return crown + radial * (span * t) + Vec3{.28 * t * t, arch, 0};
        };
        const Vec3 green{.035 + .050 * roll, .148 + .092 * roll, .036 + .034 * roll};
        for (uint32 p = 0; p < Pairs; ++p) {
            const double t = .13 + .82 * p / Pairs;
            const double shape = .21 * (1 - t) + .93 * std::pow(std::sin(Pi * t), .75);
            for (const double sign : {-1., 1.}) {
                const double variation =
                    .83 + .32 * Hash(seed + f * 8761 + p * 117 + (sign < 0 ? 47 : 0));
                const double spread = span * (.20 + .08 * roll) * shape * variation;
                const Vec3 stemPoint = stem(t);
                const Vec3 tip = stemPoint + side * (spread * sign) +
                                 radial * (span * (.089 + .065 * t)) -
                                 Vec3{0, spread * (.24 + .19 * t), 0};
                Blade(leaves, stemPoint, tip, .038 * shape * variation, .024 * shape,
                      green * variation);
            }
        }
        for (uint32 p = 0; p < 7; ++p)
            Blade(leaves, stem(p / 7.), stem((p + 1) / 7.), .018 * (1 - p / 7.), .014, green * .84);
    }
}

void SeasideGrass(Geometry& leaves, double x, double z, double size, uint32 seed) {
    const Vec3 start{x, TropicalBed(x, z) - .012, z};
    for (uint32 i = 0; i < 7; ++i) {
        const double angle = Tau * Hash(seed + i * 37);
        const double variation = .45 + .55 * Hash(seed + i * 41 + 17);
        const double h = size * variation;
        const double spread = h * (.25 + .85 * Hash(seed + i * 71));
        const Vec3 tip = start + Vec3{spread * std::cos(angle), h, spread * std::sin(angle)};
        const Vec3 green{.076 + .12 * variation, .153 + .086 * variation, .044 + .044 * variation};
        Blade(leaves, start, tip, .063 * h, .039 * h, green);
    }
}

void Broadleaf(Geometry& leaves, double x, double z, double size, uint32 seed) {
    const Vec3 base{x, TropicalBed(x, z) - .04, z};
    for (uint32 i = 0; i < 9; ++i) {
        const double angle = i * 2.399963 + Tau * Hash(seed + i * 91);
        const double shape = .47 + .53 * Hash(seed + i * 81);
        const Vec3 radial{std::cos(angle), 0, std::sin(angle)};
        const auto stalk = base + Vec3{0, size * (.26 + .22 * shape), 0} + radial * (size * .14);
        const auto tip = stalk + radial * (size * shape * .83) + Vec3{0, size * shape * .34, 0};
        const auto color = Vec3{.085, .235, .072} * (.69 + .39 * shape);
        Blade(leaves, base, stalk, .013 * size, .012 * size, color * .79);
        Blade(leaves, stalk, tip, .22 * size * shape, .10 * size * shape, color);
    }
}
} // namespace

double TropicalShoreline(double z) {
    const double headland = (z + 47) / 13;
    return -8.5 + 1.25 * std::sin((z + 6) * .067) + .55 * std::sin((z - 2) * .103) +
           2.85 * std::exp(-headland * headland);
}

double TropicalBed(double x, double z) {
    const double d = x - TropicalShoreline(z);
    if (d > 0) {
        const double channel = .21 * std::sin(z * .26 - d * .16) * Smooth(3, 13, d);
        return SeaLevel - std::min(.073 * d + .00145 * d * d, 13.0) + channel;
    }
    const double inland = -d;
    const double dune = (.49 + .27 * std::sin(z * .12 + x * .17)) * Smooth(2, 13, inland);
    const double relief =
        (.057 * std::sin(x * .91 + z * .71) + .04 * std::cos(x * 1.27 - z * .48)) *
        Smooth(.8, 7, inland);
    return SeaLevel + std::min(inland, 47.) * (.084 + .012 * std::cos(z * .051)) + dune + relief;
}

void TropicalShore::Upload(LuxEngine::GpuDevice& device, bool photographic) {
    photographic_ = photographic;
    scannedRocks_.clear();
    const auto assets = AssetDirectory();
    sandMaterial_ = {};
    sandMaterial_.alphaMode = MaterialAlphaMode::Opaque;
    sandMaterial_.doubleSided = false;
    sandMaterial_.specularAntialiasing = true;
    sandMaterial_.roughness = .99f;
    sandMaterial_.normalScale = photographic ? .88f : .69f;
    if (photographic) {
        const auto coast = assets / "TropicalCoast";
        if (!LoadSurfaceMaterial(coast / "BeachSand", "normal.jpg", "roughness.jpg", sandMaterial_))
            throw std::runtime_error("Could not read TropicalCoast photographed beach materials");
        const std::array paths{coast / "Boulder01" / "boulder_01_2k.gltf",
                               coast / "Rock07" / "rock_07_2k.gltf"};
        for (size_t i = 0; i < paths.size(); ++i) {
            if (!std::filesystem::is_regular_file(paths[i]))
                throw std::runtime_error("Could not find TropicalCoast rock geometry");
            rockAssets_[i] = Utf8Path(paths[i]);
        }
    } else {
        SurfaceTextures(device, sand_, false);
    }
    rockMaterial_ = {};
    rockMaterial_.alphaMode = MaterialAlphaMode::Opaque;
    rockMaterial_.doubleSided = false;
    rockMaterial_.specularAntialiasing = true;
    rockMaterial_.roughness = 1.f;
    rockMaterial_.normalScale = .87f;
    rockMaterial_.triplanarScale = 1.f / 3.2f;
    if (!photographic) {
        if (LoadSurfaceMaterial(assets / "TropicalRock", "normal.png", "roughness.png",
                                rockMaterial_))
            rockMaterial_.triplanarScale = 1.f / 1.5f;
        else
            SurfaceTextures(device, granite_, true);
    }
    Beach(false, photographic).Upload(device, beach_, "Could not upload the tropical sand");
    Beach(true, photographic).Upload(device, shallows_, "Could not upload the tropical shallows");
    Geometry stone, wood, leaves;
    constexpr std::array stones{RockSpec{-13.7, 5.1, {1.51, .83, 1.28}, .67},
                                RockSpec{-12.6, 3.2, {.86, .48, .70}, .21},
                                RockSpec{-15.6, 2.5, {1.18, .62, .98}, 2.12},
                                RockSpec{-11.2, -13.9, {2.70, 2.25, 2.21}, .58},
                                RockSpec{-8.48, -15.9, {2.08, 1.51, 1.76}, 1.14},
                                RockSpec{-13.8, -17.5, {3.32, 3.04, 2.58}, 1.93},
                                RockSpec{-7.76, -18.8, {1.39, .95, 1.34}, 3.02},
                                RockSpec{-6.02, -16.3, {1.05, .63, .88}, .22},
                                RockSpec{-9.8, -19.3, {2.19, 1.90, 2.41}, .14},
                                RockSpec{-10.0, -23.5, {1.06, .59, .84}, .81},
                                RockSpec{-5.12, -25.4, {.85, .68, 1.09}, 1.91},
                                RockSpec{-11.8, -35.0, {2.92, 2.30, 2.83}, 2.36},
                                RockSpec{-7.26, -40.9, {2.93, 2.52, 2.68}, .37},
                                RockSpec{-5.02, -42.7, {2.32, 1.39, 1.97}, 1.25},
                                RockSpec{-9.15, -45.8, {3.87, 3.73, 2.71}, .48},
                                RockSpec{-4.04, -47.1, {2.34, 1.61, 2.03}, .93},
                                RockSpec{-6.91, -51.0, {3.38, 2.41, 3.89}, 1.49},
                                RockSpec{-2.01, -48.9, {.94, .71, .97}, 2.61},
                                RockSpec{-10.8, -53.9, {4.22, 4.02, 3.93}, .35},
                                RockSpec{-14.5, -58.8, {3.73, 3.11, 4.18}, .88}};
    if (photographic) {
        constexpr std::array foreground{RockSpec{-11.70, 5.4, {1.46, .83, 1.15}, .42},
                                        RockSpec{-10.52, 3.75, {.66, .37, .83}, 1.65},
                                        RockSpec{-13.2, 4.4, {.78, .48, .69}, 2.82},
                                        RockSpec{-9.75, 2.64, {.32, .20, .41}, 4.1}};
        for (size_t i = 0; i < foreground.size(); ++i) {
            const size_t asset = i == 0 ? 0 : 1;
            scannedRocks_.push_back({ScannedRockTransform(foreground[i], asset), asset});
        }
        for (size_t i = 3; i < stones.size(); ++i) {
            const size_t asset = i == 3 || i == 5 || i == 14 || i == 18 ? 0 : 1;
            scannedRocks_.push_back({ScannedRockTransform(stones[i], asset), asset});
        }
        for (uint32 i = 0; i < 12; ++i) {
            const double z = std::lerp(-64., 7., Hash(i * 3911 + 223));
            const double x = TropicalShoreline(z) - std::lerp(.6, 9., Hash(i * 6983 + 391));
            const double size = .09 + .22 * std::pow(Hash(i * 971 + 47), 2);
            const RockSpec rock{x, z, {size, size * .44, size * .81}, Tau * Hash(i * 2311 + 78)};
            scannedRocks_.push_back({ScannedRockTransform(rock, 1), 1});
        }
    } else {
        for (uint32 index = 0; index < stones.size(); ++index)
            Boulder(stone, stones[index], 37 + index, index < 3);
        stone.Upload(device, rocks_, "Could not upload the granite outcrops");
    }

    Palm(wood, leaves, -15.7, -17.0, 6.8, 1.78, .8, 3151);
    Palm(wood, leaves, -13.05, -21.7, 8.05, 1.69, 2.1, 4177);
    Palm(wood, leaves, -14.65, -27.4, 7.05, .68, 1.36, 3201);
    Palm(wood, leaves, -12.65, -42.4, 8.82, 2.10, 2.6, 315);
    Palm(wood, leaves, -11.45, -49.3, 7.6, 1.55, 1.7, 2231);
    Palm(wood, leaves, -15.28, -55.0, 9.8, 2.01, 1.4, 3271);
    Palm(wood, leaves, -17.96, -62.8, 7.6, 1.47, 1.9, 881);

    for (uint32 i = 0; i < 67; ++i) {
        const double z = std::lerp(-64., 13., Hash(i * 5701 + 230));
        const double x = TropicalShoreline(z) - std::lerp(4.8, 15.8, Hash(i * 7919 + 134));
        if (photographic && z > 5 && x > -16)
            continue;
        SeasideGrass(leaves, x, z, .16 + .68 * Hash(i * 7907 + 579), 673 + 13491 * i);
    }
    SeasideGrass(leaves, -15.2, 4.2, .26, 818);
    if (photographic) {
        Palm(wood, leaves, -14.4, -10.1, 6.1, 2.9, 3.7, 4613);
        Palm(wood, leaves, -16.9, -13.1, 7.8, 1.8, 2.6, 5323);
        Palm(wood, leaves, -16.1, -35.9, 8.4, 1.4, .6, 1217);
        Palm(wood, leaves, -18.1, -46.1, 9.3, 2.3, 2.8, 2311);
        constexpr std::array groves{Vec2{-14.1, 3.8},   Vec2{-14.1, -11.6}, Vec2{-16.7, -18.9},
                                    Vec2{-16.9, -23.4}, Vec2{-17.4, -33.7}, Vec2{-13.9, -39.6},
                                    Vec2{-16.2, -50.3}, Vec2{-19.1, -58.8}};
        for (size_t i = 0; i < groves.size(); ++i) {
            const auto seed = static_cast<uint32>(731 + i * 1571);
            const auto patch = groves[i];
            for (uint32 j = 0; j < 13; ++j) {
                const auto plantSeed = seed + j * 311;
                const double angle = Tau * Hash(plantSeed);
                const double radius = 2.3 * std::sqrt(Hash(plantSeed + 31));
                const double x = patch.x + radius * std::cos(angle);
                const double z = patch.y + radius * std::sin(angle);
                const double size = .27 + .89 * Hash(plantSeed + 43);
                if (j % 3 == 0)
                    Broadleaf(leaves, x, z, size, plantSeed);
                else
                    SeasideGrass(leaves, x, z, size * .64, plantSeed);
            }
        }
    }
    wood.Upload(device, trunks_, "Could not upload the palm trunks");
    leaves.Upload(device, leaves_, "Could not upload the tropical foliage");
}

void TropicalShore::Draw(LuxEngine::Renderer3D::Context& renderer, bool continuousSand) {
    const auto model = Mat4::Identity();
    auto material = sandMaterial_;
    const MaterialTextures3D sand{&sand_[0], &sand_[1], &sand_[2]};
    if (photographic_)
        renderer.DrawMesh(beach_, model, material);
    else
        renderer.DrawMeshWithTextures(beach_, model, material, sand);
    if (!continuousSand) {
        material.roughness = photographic_ ? .56f : .62f;
        material.normalScale = photographic_ ? .62f : .45f;
    }
    if (photographic_)
        renderer.DrawMesh(shallows_, model, material);
    else
        renderer.DrawMeshWithTextures(shallows_, model, material, sand);
    if (photographic_) {
        Material3D scanned;
        scanned.specularAntialiasing = true;
        for (const auto& rock : scannedRocks_)
            if (!renderer.DrawMeshAsset(rockAssets_[rock.asset], rock.transform, scanned, 0))
                throw std::runtime_error(renderer.GetLastAssetError());
    } else if (rockMaterial_.baseColorTexture.empty()) {
        renderer.DrawMeshWithTextures(rocks_, model, rockMaterial_,
                                      {&granite_[0], &granite_[1], &granite_[2]});
    } else {
        renderer.DrawMesh(rocks_, model, rockMaterial_);
    }
    material = {};
    material.alphaMode = MaterialAlphaMode::Opaque;
    material.doubleSided = false;
    material.specularAntialiasing = true;
    material.normalScale = .87f;
    material.roughness = .92f;
    renderer.DrawMesh(trunks_, model, material);
    material.roughness = .69f;
    material.doubleSided = true;
    renderer.DrawMesh(leaves_, model, material);
}

void TropicalShore::Release() {
    scannedRocks_.clear();
    rockAssets_ = {};
    for (auto* mesh : {&beach_, &shallows_, &rocks_, &trunks_, &leaves_})
        mesh->Release();
    for (auto* textures : {&sand_, &granite_})
        for (auto& map : *textures)
            map.Release();
}
