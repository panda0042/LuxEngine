#include "Landscape.hpp"
#include <LuxEngine/LuxEngine.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <algorithm>
#include <stdexcept>

namespace Haeundae {
void ConfigureBeach(Render3DSettings& s, bool rayTracing, bool dlss, bool quality) {
    s.shadows = true;
    s.cascadedShadows = true;
    s.virtualShadows = true;
    s.shadowRange = 370;
    s.shadowResolution = 4096;
    s.shadowNormalBias = .018f;
    s.shadowLightAngularRadius = .0065f;
    s.gtaoRadius = 1.22f;
    s.contactShadowDistance = 1.26f;
    s.gpuFrustumCulling = true;
    s.temporalAntialiasing = true;
    s.dlss = dlss;
    s.dlssQuality = dlss && quality;
    s.dlssPreset = DlssPreset::Quality;
    auto& rays = s.rayTracing;
    rays.shadows = rays.reflections = rays.refractions = rayTracing;
    rays.inheritWaterReflections = false;
    rays.waterReflections = rays.indirectDiffuse = rays.denoiser = rayTracing;
    rays.indirectStrength = .21f;
    rays.maxDistance = 1800;
    rays.maxBounces = 1;
}

void SetSky(Render3DSettings& s, const std::filesystem::path& assets, bool dusk, bool cloudy) {
    s.showSkybox = true;
    s.environmentPath =
        Utf8(dusk ? assets / "LakesideOcean" / "wasteland_clouds_puresky_4k.hdr"
                  : assets / "HaeundaeSky" /
                        (cloudy ? "kloppenheim_03_puresky_4k.hdr"
                                : "kloofendal_48d_partly_cloudy_puresky_4k.hdr"));
    s.environmentIntensity = dusk ? .37f : cloudy ? .86f : 1.19f;
    s.environmentRotation = dusk ? 23.f : cloudy ? -79.f : -12.f;
    s.environmentColor = dusk ? Vec3{.44, .37, .32} : Vec3{.23, .34, .48};
    s.waterReflection = {s.environmentPath, s.environmentRotation,
                         dusk     ? .31f
                         : cloudy ? .82f
                                  : 1.14f,
                         512, true};
    const double az = ToRadians((dusk     ? 35.903
                                 : cloudy ? 36.079
                                          : 34.233) +
                                s.environmentRotation);
    const double el = ToRadians(dusk ? 7.69 : cloudy ? 58.667 : 47.856);
    s.sun.direction = {-std::cos(el) * std::cos(az), -std::sin(el),
                       -std::cos(el) * std::sin(az)};
    s.sun.color = dusk ? Vec3{1, .66, .37} : Vec3{1, .962, .873};
    s.sun.intensity = dusk ? 3.15f : cloudy ? 3.35f : 3.74f;
    s.fog.color = dusk ? Vec3{.73, .58, .52} : Vec3{.61, .76, .88};
    s.fog.density = dusk ? .00052f : cloudy ? .00041f : .00032f;
    s.fog.maxDistance = 4100;
    s.fog.heightFalloff = .0065f;
    s.fog.anisotropy = dusk ? .38f : .18f;
    s.fog.multipleScattering = .145f;
    s.fog.historyWeight = .7f;
    s.fog.densityVariation = .14f;
    s.bloomIntensity = dusk ? .125f : .073f;
    s.bloomThreshold = 1.4f;
    s.bloomFireflySuppression = .26f;
    s.physicallyBasedBloom = true;
    s.colorGrade.saturation = dusk ? 1.11f : 1.14f;
    s.colorGrade.contrast = 1.065f;
    s.vignette = .083f;
    s.localExposure = .115f;
    s.textureLodBias = -.25f;
}

namespace {
using Mip = TextureMipSemantic;

void Map(GpuDevice& gpu, GpuTexture& texture, const std::vector<uint8>& rgba, uint32 w, uint32 h,
         Mip usage) {
    const auto color =
        usage == Mip::OpaqueColor ? TextureColorSpace::Srgb : TextureColorSpace::Linear;
    const bool normal = usage == Mip::NormalMean || usage == Mip::NormalVariance;
    if (rgba.size() != size_t(w) * h * 4 ||
        !texture.Initialize(&gpu, w, h, rgba.data(), TextureFilter::Linear, color,
                            {true, TextureAddressMode::Repeat, true, normal, usage}))
        throw std::runtime_error("해변 재질을 올리지 못했습니다.");
}

void FileMap(GpuDevice& gpu, GpuTexture& texture, const std::filesystem::path& path, Mip usage) {
    int w = 0, h = 0;
    std::vector<uint8> rgba;
    if (!AssetManager::DecodeTextureCpu(Utf8(path), w, h, rgba) || w <= 0 || h <= 0)
        throw std::runtime_error("텍스처를 열 수 없습니다. " + Utf8(path));
    Map(gpu, texture, rgba, uint32(w), uint32(h), usage);
}

void SandSection(Draft& d, double z0) {
    constexpr uint32 columns = 133, rows = 97;
    for (uint32 j = 0; j < rows; ++j) {
        const double z = z0 + j * .5;
        const auto width = Width(z);
        for (uint32 i = 0; i < columns; ++i) {
            const double across = i <= 60    ? std::lerp(-width, -9., i / 60.)
                                  : i <= 108 ? (i - 60.) * .375 - 9.
                                             : 9. + (i - 108.) * (.64 + .17 * (i - 108.));
            const auto p = BeachPoint(across, z);
            const auto n = Vec3{Bed(p.x - .11, z) - Bed(p.x + .11, z), .22,
                                Bed(p.x, z - .11) - Bed(p.x, z + .11)}
                               .Normalized();
            const double damp = .84 + .16 * std::clamp((-across - 3.) / 6., 0., 1.);
            const double tint = 1. + .058 * std::cos(z * .32 + across * .21) +
                                .042 * std::cos(z * .79 - across * .56);
            const auto c = Tint({3.1f, 3.26f, 3.62f, 1}, damp * tint);
            d.vertices.push_back({p, n, SandCoordinates(p, z0), c});
        }
    }
    d.Grid(columns, rows);
}

void Horizon(Draft& d) {
    const auto plane = [&](double x0, double z0, double x1, double z1) {
        const auto count = static_cast<uint32>(d.vertices.size());
        for (double z : {z0, z1})
            for (double x : {x0, x1})
                d.vertices.push_back({{x, -.125, z}, {0, 1, 0}, {x / Patch, z / Patch}});
        d.indices.insert(d.indices.end(),
                         {count, count + 2, count + 1, count + 1, count + 2, count + 3});
    };
    constexpr double far = 9000.;
    plane(10.5 * Patch, -far, far, far);
    plane(-far, -far, -1.5 * Patch, far);
    plane(-1.5 * Patch, -far, 10.5 * Patch, -11.5 * Patch);
    plane(-1.5 * Patch, 11.5 * Patch, 10.5 * Patch, far);
}
} // namespace

void Landscape::UploadSand(GpuDevice& gpu, const std::filesystem::path& assets) {
    const auto base = assets / "TropicalCoast" / "BeachSand";
    FileMap(gpu, scanned_[0], base / "albedo.jpg", Mip::OpaqueColor);
    FileMap(gpu, scanned_[1], base / "normal.jpg", Mip::NormalVariance);
    FileMap(gpu, scanned_[2], base / "roughness.jpg", Mip::PerceptualRoughness);
    const SandGrainSettings grains{2048, 160, .00036, .37, 350159};
    SandSurface tile;
    if (!BuildSandSurface(grains, tile))
        throw std::runtime_error("모래 입자 생성에 실패했습니다.");
    const auto n = grains.resolution;
    Map(gpu, grains_[0], tile.color, n, n, Mip::OpaqueColor);
    Map(gpu, grains_[1], tile.normal, n, n, Mip::NormalVariance);
    Map(gpu, grains_[2], tile.roughness, n, n, Mip::PerceptualRoughness);
    beach_ = Matte(.93f);
    beach_.doubleSided = false;
    beach_.gpuInstancing = false;
    beach_.normalScale = .92f;
    beach_.wettingResponse = 1.;
    beach_.surface.emplace().detailScale = float(SandTile / tile.widthMetres);
    Draft d;
    for (size_t i = 0; i < sand_.size(); ++i) {
        SandSection(d, 48. * double(i) - 744.);
        d.Upload(gpu, sand_[i]);
    }
}

void Landscape::UploadOcean(GpuDevice& gpu, const std::filesystem::path& assets) {
    FileMap(gpu, capillary_, assets / "LakesideOcean" / "coastal-capillary.png", Mip::NormalMean);
    if (!waves_[0].UploadOcean(&gpu, tide_.Ocean()))
        throw std::runtime_error("해수면 스펙트럼을 올리지 못했습니다.");
    for (uint32 i = 1; i < waves_.size(); ++i)
        if (!waves_[i].ShareOceanGrid(&gpu, waves_[0], 1u << i))
            throw std::runtime_error("수면 격자 공유에 실패했습니다.");
    water_ = WaterSurface::MakeMaterial();
    water_.albedoColor = {.014f, .295f, .421f, .95f};
    water_.water->absorption = {.64, .138, .104};
    water_.roughness = .087f;
    water_.normalScale = .36f;
    water_.specularAntialiasing = true;
    water_.doubleSided = true;
    Draft d;
    Horizon(d);
    d.Upload(gpu, horizon_);
    BuildBuoy(d);
    d.Upload(gpu, buoy_);
    BuildDinghy(d, true);
    d.Upload(gpu, yacht_);
    BuildDinghy(d, false);
    d.Upload(gpu, launch_);
    d.Oval({}, {.088, .083, .237}, Porcelain, 11, 6);
    d.Oval({0, .063, .195}, {.065, .07, .078}, Porcelain);
    d.Rod({0, .069, .246}, {0, .053, .34}, .022, Gold, 7, .006);
    d.Quad({-.083, 0, -.096}, {-.123, .02, -.34}, {.123, .02, -.34}, {.083, 0, -.096}, Chrome);
    d.Upload(gpu, gull_);
    d.Quad({.02, .014, -.12}, {.32, .14, -.058}, {.36, .14, .137}, {.023, .02, .123}, Chrome);
    d.Quad({.32, .14, -.058}, {.58, .062, -.157}, {.64, .025, -.029}, {.36, .14, .137}, Porcelain);
    for (int i = 0; i < 5; ++i) {
        const double x = .57 + .011 * i, z = -.132 + .029 * i;
        d.Quad({x, .054, z - .03}, {x + .15, -.026, z - .09}, {x + .172, -.037, z - .075},
               {x, .054, z + .028}, Navy);
    }
    d.Upload(gpu, wing_);
}

void Landscape::Initialize(GpuDevice& gpu, const std::filesystem::path& assets, double start) {
    tide_.Initialize(start);
    UploadOcean(gpu, assets);
    UploadSand(gpu, assets);
    InitSpray(gpu);
    district_.BuildBeach(assets);
    district_.BuildCity(assets);
    district_.BuildForest(assets);
}

void Landscape::Prepare(double dt) {
    if (!tide_.Advance(dt) || !waves_[0].UpdateOcean(float(tide_.Time())))
        throw std::runtime_error("수면 시뮬레이션에 실패했습니다.");
}

void Landscape::Draw(Renderer3D::Context& renderer, Vec3 eye, bool fullGrid) {
    const MaterialTextures3D maps{.baseColor = &scanned_[0],
                                  .normal = &scanned_[1],
                                  .roughness = &scanned_[2],
                                  .detailColor = &grains_[0],
                                  .detailNormal = &grains_[1],
                                  .detailRoughness = &grains_[2]};
    for (auto& section : sand_)
        renderer.DrawMeshWithTextures(section, Mat4::Identity(), beach_, maps);
    district_.Draw(renderer);
    auto material = Matte(.42f);
    for (int i = 0; i < BuoyCount; ++i) {
        const auto p = tide_.FloatAt(i);
        const auto wave = tide_.WaterAt(p);
        material.motionInstance = 101 + i;
        renderer.DrawMesh(buoy_,
                          Mat4::Translate(p) * Mat4::RotateZ(-wave.normal.x) *
                              Mat4::RotateX(wave.normal.z),
                          material);
    }
    for (int i = 0; i < 13; ++i) {
        const double x = 195. + 248. * Hash(i + 123);
        const double z = 96. + (i - 6.) * 116. + 57. * std::sin(.016 * tide_.Time() + 2.6 * i);
        const auto wave = tide_.WaterAt({x, 0, z});
        const double s = .93 + 1.37 * Hash(i + 414);
        material.motionInstance = 201 + i;
        const auto m = Place({x, wave.displacement.y, z}, .53 * std::sin(i + 1.), {s, s, s}) *
                       Mat4::RotateX(wave.normal.z * .43) * Mat4::RotateZ(-wave.normal.x * .51);
        renderer.DrawMesh(i % 3 ? yacht_ : launch_, m, material);
    }
    for (int i = 0; i < 16; ++i) {
        const double time = tide_.Time();
        const double along = 146. * (i / 3) - 345.;
        const double phase = time * .077 + i * .73;
        const Vec3 p{52. + 31. * std::cos(phase),
                     8. + 6.2 * Hash(576 + i) + 1.74 * std::sin(phase * 1.74),
                     along + 99. * std::sin(phase)};
        const auto flight = Place(p, std::atan2(-31. * std::sin(phase), 99. * std::cos(phase))) *
                            Mat4::RotateZ(.31 * std::sin(phase));
        material.motionInstance = 1000 + i * 3;
        renderer.DrawMesh(gull_, flight, material);
        const double flap = .064 + .44 * std::sin(time * 15.1 + i * 1.82) *
                                       std::pow(std::max(0., std::cos(phase * 6.)), 2.);
        for (double side : {-1., 1.}) {
            ++material.motionInstance;
            renderer.DrawMesh(wing_, flight * Mat4::Scale({side, 1, 1}) * Mat4::RotateZ(flap),
                              material);
        }
    }
    auto farWater = water_;
    farWater.roughness = .12f;
    renderer.DrawMeshWithTextures(horizon_, Mat4::Identity(), farWater, {.normal = &capillary_});
    oceanTriangles_ = 0;
    for (int iz = -11; iz <= 11; ++iz)
        for (int ix = -1; ix <= 10; ++ix) {
            const Vec3 center{ix * Patch, 0, iz * Patch};
            const double dist = Distance(center, eye);
            const size_t index = fullGrid || dist < 131. ? 0
                                 : dist < 250.           ? 1
                                 : dist < 430.           ? 2
                                 : dist < 720.           ? 3
                                                         : 4;
            oceanTriangles_ += waves_[index].GetIndexCount() / 3;
            renderer.DrawMeshWithTextures(waves_[index], Mat4::Translate(center), water_,
                                          {.normal = &capillary_});
        }
    DrawSpray(renderer, eye);
}

void Landscape::InitSpray(GpuDevice& gpu) {
    constexpr int n = 128;
    std::vector<uint8> pixels(n * n * 4, 255);
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const double u = (2. * i + 1.) / n - 1., v = (2. * j + 1.) / n - 1.;
            const double r = std::max(0., 1. - u * u - v * v);
            const double breakup =
                .44 + .32 * Hash(j * n + i + 17) + .24 * Hash((j / 6) * 30 + i / 6);
            pixels[(j * n + i) * 4 + 3] = uint8(255. * r * r * breakup);
        }
    if (!bubbles_.Initialize(&gpu, n, n, pixels.data(), TextureFilter::Linear,
                             TextureColorSpace::Linear, {.mipmaps = true}))
        throw std::runtime_error("물보라 재질 생성 실패");
    constexpr uint32 limit = 2688;
    drops_.resize(4 * limit);
    std::vector<uint32> indices;
    indices.reserve(limit * 6);
    for (uint32 i = 0; i < 4 * limit; i += 4)
        indices.insert(indices.end(), {i, i + 1, i + 2, i + 2, i + 3, i});
    sprayBuffers_.resize(std::max(2u, gpu.GetInfo().framesInFlight));
    for (auto& mesh : sprayBuffers_)
        if (!mesh.UploadStreamed(&gpu, drops_, indices))
            throw std::runtime_error("물보라 스트림 생성 실패");
}

void Landscape::DrawSpray(Renderer3D::Context& renderer, Vec3 eye) {
    sprayCount_ = 0;
    const double time = tide_.Time();
    if (std::abs(eye.x - Beach.ShoreX(eye.z)) > 166. || eye.y > 98.)
        return;
    const int start = int(std::floor(eye.z * 2.));
    constexpr std::array<Vec2, 4> uv{{{0., 0.}, {0., 1.}, {1., 1.}, {1., 0.}}};
    for (int offset = 0; offset <= 368 && sprayCount_ < drops_.size() / 4; ++offset) {
        const int i = start + (offset % 2 ? (offset + 1) / 2 : -offset / 2);
        const uint32 id = uint32(i) * 14989u;
        const double z = .5 * i + .21 * Hash(id + 1);
        const auto x = Beach.CrestX(z, time, SurfHeight);
        if (!x)
            continue;
        const auto breaker = Beach.Sample({*x, z}, time, SurfHeight).value();
        const auto base = tide_.Ocean().Sample({*x + .5 * Patch, z + .5 * Patch}).value();
        const double y = breaker.displacement.y + base.displacement.y;
        const Vec3 origin{*x + breaker.displacement.x, y, z};
        const auto distance = Distance(origin, eye);
        if (distance > 120. || y < Bed(origin.x, z) + .026)
            continue;
        const auto forward = (eye - origin).Normalized();
        const auto side = Vec3{0, 1, 0}.Cross(forward).Normalized();
        const auto up = forward.Cross(side);
        const double strength = std::clamp((breaker.foam - .09) * 1.38, 0., 1.);
        for (uint32 j = 0; j < 12 && sprayCount_ < drops_.size() / 4; ++j) {
            const uint32 seed = id + j * 251;
            const double cycle = time * (2.14 + 1.36 * Hash(seed + 13)) + Hash(seed + 23);
            const double phase = cycle - std::floor(cycle);
            const double age = phase * .435;
            const auto random = seed + uint32(std::floor(cycle)) * 106093u;
            const double speed = .97 + 1.52 * Hash(random + 29);
            const double lift = speed * age - .5 * 9.81 * age * age;
            const bool mist = j < 4;
            const Vec3 pos = origin + Vec3{-.19 + age * (1.3 - 2.4 * Hash(random + 31)),
                                           .018 + lift * (mist ? .36 : .84),
                                           (Hash(random + 47) - .5) * (.55 + age * 1.8)};
            if (pos.y < Bed(pos.x, pos.z) + .016)
                continue;
            const auto radius =
                (.38 + .88 * Hash(random + 54)) * (mist ? .14 + .062 * phase : .024);
            const double fade = std::clamp(1.0 - distance / 120., 0., 1.);
            const float alpha =
                float(strength * std::sin(.5 * Tau * phase) * fade * (mist ? .57 : .86));
            if (alpha < .022f)
                continue;
            for (int k = 0; k < 4; ++k) {
                const auto p = pos + side * ((uv[k].x - .5) * radius * 2.28) +
                               up * ((uv[k].y - .5) * radius * 1.72);
                drops_[4 * sprayCount_ + k] = {p, {0, 1, 0}, uv[k], {.84f, .92f, .97f, alpha}};
            }
            ++sprayCount_;
        }
    }
    if (sprayCount_ == 0)
        return;
    const Vertex3D empty{drops_[0].position, {0, 1, 0}, {}, {0, 0, 0, 0}};
    std::fill(drops_.begin() + 4 * sprayCount_, drops_.end(), empty);
    const auto next = (sprayIndex_ + 1) % sprayBuffers_.size();
    if (!sprayBuffers_[next].UpdateVertices(drops_))
        throw std::runtime_error("물보라 갱신 실패");
    sprayIndex_ = next;
    auto spray = Matte(1.f);
    spray.gpuInstancing = false;
    spray.alphaMode = MaterialAlphaMode::Blend;
    spray.emissive = {.13, .17, .19};
    renderer.DrawMeshWithTextures(sprayBuffers_[next], Mat4::Identity(), spray,
                                  {.baseColor = &bubbles_});
}
} // namespace Haeundae
