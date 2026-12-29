#include "Cove.hpp"
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Renderer/Renderer3D/StaticInstanceIndex.hpp>
#include <SDL3/SDL_filesystem.h>
#include <algorithm>
#include <numbers>
#include <stdexcept>

namespace Cove {
namespace {
constexpr double Tau = 2 * std::numbers::pi;

double Hash(int n) {
    double s = std::sin(n * 129.33 + 1.15) * 8107.;
    return s - std::floor(s);
}

double smooth(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3 - 2 * x);
}

double Turbulence(double x, double y) {
    const int i = int(std::floor(x)), j = int(std::floor(y));
    const double u = smooth(x - i), v = smooth(y - j);
    const auto row = [&](int k) {
        const int n = i + 173 * k;
        return std::lerp(Hash(n), Hash(n + 1), u);
    };
    return std::lerp(row(j), row(j + 1), v);
}

void require(bool ok, const std::string& error) {
    if (!ok)
        throw std::runtime_error(error);
}

void oval(GpuDevice& gpu, Mesh3D& mesh, bool detailed) {
    int n = detailed ? 56 : 9, m = detailed ? 34 : 6;
    std::vector<Vertex3D> verts;
    std::vector<uint32> idx;
    auto shape = [&](double a, double b) {
        Vec3 p = {std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b)};
        if (!detailed)
            return p;
        const double d = .97 + .065 * std::sin(p.x * 4 + p.z * 2) * std::cos(p.y * 3) +
                         .055 * std::cos(p.y * 4. + p.x * 1.2) * std::sin(p.z * 5) +
                         .019 * std::cos(11 * p.x - 3 * p.z + 4 * p.y) +
                         .009 * std::sin(21 * p.z + 9 * p.y);
        return Vec3{p.x + .08 * p.y, p.y * 1.04, p.z * .9} * d;
    };
    for (int j = 0; j <= m; j++)
        for (int i = 0; i <= n; i++) {
            double a = i * Tau / n, b = (j / double(m) - .5) * Tau * .5;
            Vec3 p = shape(a, b);
            auto normal = (shape(a, b + .005) - shape(a, b - .005))
                              .Cross(shape(a + .005, b) - shape(a - .005, b))
                              .Normalized();
            if (j == 0 || j == m)
                normal = Up * (j == 0 ? -1. : 1.);
            verts.push_back({p, normal, {double(i) / n, double(j) / m}});
            if (i < n && j < m) {
                const auto k = uint32(j * (n + 1) + i), v = k + n + 1;
                idx.insert(idx.end(), {k, v, k + 1, k + 1, v, v + 1});
            }
        }
    require(mesh.Upload(&gpu, verts, idx), "돌 메시 생성 실패");
}
} // namespace

std::string Path(const std::filesystem::path& p) {
    auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

std::filesystem::path AssetRoot() {
    const auto* base = SDL_GetBasePath();
    if (!base)
        throw std::runtime_error("실행 폴더가 없습니다.");
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(base))) /
           "assets";
}

Render3DSettings Lighting() {
    Render3DSettings s;
    s.environmentPath = Path(AssetRoot() / "LakesideOcean/wasteland_clouds_puresky_4k.hdr");
    s.environmentRotation = -58;
    s.showSkybox = true;
    s.environmentIntensity = .29f;
    s.environmentColor = {.34, .46, .63};
    s.dynamicAtmosphere = true;
    s.atmosphereSolarIrradiance = 5.1f;
    s.aerosolDensity = 1.24f;
    s.cloudCoverage = 0;
    s.sun = {{.78, -.67, .94}, {1, .879, .737}, 6.6f};
    s.shadowResolution = 2048;
    s.shadowRange = 16.f;
    s.shadowNormalBias = .001f;
    s.shadowDepthBias = .00005f;
    s.shadowLightAngularRadius = .009f;
    s.temporalAntialiasing = true;
    s.temporalSharpness = .32f;
    s.gtaoRadius = .4f;
    s.contactShadowDistance = .22f;
    s.colorGrade.saturation = .97f;
    s.colorGrade.contrast = 1.078f;
    s.vignette = .088f;
    s.colorGrade.gamma = {1.065f, 1.064f, 1.083f};
    s.colorGrade.lift = {.003f, .004f, .007f};
    s.bloomIntensity = .085f;
    s.physicallyBasedBloom = true;
    s.bloomFireflySuppression = .16f;
    s.bloomRadius = 1.14f;
    s.bloomScatter = .7f;
    s.localExposure = .09f;
    s.waterReflection.environmentPath =
        Path(AssetRoot() / "LakesideOcean/wasteland_clouds_puresky_4k.hdr");
    s.waterReflection.intensity = .53f;
    s.waterReflection.faceSize = 512;
    s.windVelocity = {1.2, .5};
    return s;
}

Render3DSettings OceanLighting(bool sunset, bool enhanced) {
    auto s = Lighting();
    s.dynamicAtmosphere = false;
    s.environmentPath =
        Path(AssetRoot() / (sunset ? "TidalCove/rocky_ridge_puresky_4k.hdr"
                                   : "HaeundaeSky/kloofendal_48d_partly_cloudy_puresky_4k.hdr"));
    s.environmentRotation = sunset ? -130.f : -115.f;
    s.environmentIntensity = sunset ? .39f : .96f;
    s.environmentColor = sunset ? Vec3{.33, .39, .51} : Vec3{.24, .43, .64};
    s.waterReflection = {s.environmentPath, s.environmentRotation, sunset ? .41f : .79f, 512, true};
    const double az = ToRadians((sunset ? 50.079 : 34.233) + s.environmentRotation);
    const double el = ToRadians(sunset ? 5.795 : 47.856);
    s.sun = {{-std::cos(el) * std::cos(az), -std::sin(el), -std::cos(el) * std::sin(az)},
             sunset ? Vec3{1., .454, .217} : Vec3{1., .913, .798},
             sunset ? 4.65f : 6.1f};
    s.shadowLightAngularRadius = .0047f;
    if (!enhanced) {
        s.colorGrade.saturation = 1.09f;
        s.colorGrade.contrast = 1.105f;
        s.bloomIntensity = .064f;
        s.bloomFireflySuppression = .31f;
        s.localExposure = .14f;
        s.vignette = .072f;
        return s;
    }
    s.temporalSharpness = .24f;
    s.localExposure = sunset ? .31f : .22f;
    s.bloomIntensity = sunset ? .084f : .068f;
    s.bloomRadius = sunset ? 1.32f : .95f;
    s.bloomScatter = sunset ? .74f : .59f;
    s.bloomFireflySuppression = sunset ? .5f : .68f;
    s.vignette = sunset ? .09f : .06f;
    s.colorGrade.temperatureK = sunset ? 7850.f : 6720.f;
    s.colorGrade.shadows = sunset ? std::array{-.13f, .01f, .28f} : std::array{-.07f, .08f, .15f};
    s.colorGrade.midtones =
        sunset ? std::array{.22f, .045f, -.02f} : std::array{-.02f, .053f, .018f};
    s.colorGrade.highlights =
        sunset ? std::array{.005f, -.2f, -.32f} : std::array{-.08f, -.17f, -.245f};
    s.colorGrade.saturation = sunset ? 1.12f : 1.06f;
    s.colorGrade.vibrance = sunset ? .23f : .245f;
    s.colorGrade.contrast = sunset ? 1.12f : 1.14f;
    s.colorGrade.gamma =
        sunset ? std::array{1.15f, 1.12f, 1.10f} : std::array{1.03f, 1.045f, 1.07f};
    s.colorGrade.lift = {.001f, .003f, .006f};
    s.colorGradingLut =
        Path(AssetRoot() / (sunset ? "TidalCove/Sunset.cube" : "TidalCove/Daylight.cube"));
    s.colorGradingStrength = sunset ? .94f : .81f;
    return s;
}

void World::SetOcean(bool active) {
    Reset();
    ocean = active;
    if (ocean) {
        require(swell.Configure({3.6, .74, .17}), "해안 너울 설정 실패");
        seaPaint.albedoColor = {.008f, .216f, .271f, 1};
        seaPaint.roughness = .068f;
        seaPaint.normalScale = .50f;
        seaPaint.water->absorption = {.87, .196, .142};
        film.Reset();
        filmTime = -1;
        UpdateFilm();
    } else {
        seaPaint.albedoColor = {.019f, .158f, .187f, 1};
        seaPaint.roughness = .089f;
        seaPaint.normalScale = .33f;
        seaPaint.water->absorption = {.61, .215, .14};
    }
}

bool World::IsOcean() const {
    return ocean;
}

void World::Grid::Normals(RowJobs& workers) {
    const int n = Side;
    const int rows = int(v.size() / n);
    workers.Run(0, rows, [&](int begin, int end) {
        for (int j = begin; j < end; j++)
            for (int i = 0; i < n; i++) {
                const int k = j * n + i;
                const auto u = v[k + (i < n - 1)].position - v[k - (i > 0)].position;
                const auto w = v[k + (j < rows - 1) * n].position - v[k - (j > 0) * n].position;
                const auto normal = w.Cross(u).Normalized();
                v[k].normal = normal.Dot(normal) < .5 ? Up : normal;
            }
    });
}

void World::Grid::Sync(GpuDevice& gpu) {
    const int n = Side;
    if (mesh.IsValid()) {
        require(mesh.UpdateVertices(v), "해안 메시 갱신 오류");
        return;
    }
    std::vector<uint32> idx;
    for (uint32 j = 0; j + 1 < v.size() / n; j++)
        for (uint32 i = 0; i < n - 1; i++) {
            uint32 k = j * n + i;
            idx.insert(idx.end(), {k, k + n, k + 1, k + 1, k + n, k + n + 1});
        }
    require(mesh.UploadStreamed(&gpu, v, idx), "해안 격자 초기화 실패");
}

void World::InitSimulation() {
    jobs = std::make_unique<RowJobs>();
    seaPaint = WaterSurface::MakeMaterial();
    for (int i = 0; i < Grid::Side; ++i) {
        const double s = (i - Grid::Side / 2) * Spacing;
        const double a = std::max(0., std::abs(s) - 3.33);
        axis[i] = s + std::copysign(a * a * (.64 + 256 * std::pow(a / 1.11, 9)), s);
    }
    sites.resize(Grid::Side * Grid::Side);
    for (int j = 0; j < Grid::Side; ++j)
        for (int i = 0; i < Grid::Side; ++i) {
            auto& site = sites[j * Grid::Side + i];
            site = SampleSite(axis[i], axis[j] - 1.47);
            const double x = axis[i], z = axis[j] - 1.47;
            site.shade = .57 * std::sin(3.6 * x + z * 9.4 + std::cos(x * 1.7)) +
                         .28 * std::cos(z * 15.7 - 4.7 * x) + .15 * std::sin(z * 34 + 15.6 * x);
        }
    sand.v.resize(sites.size());
    water.v.resize(sites.size());
    sources.resize(OpenWaterSources);
    for (int i = 0; i < int(sources.size()); ++i)
        sources[i] = {Hash(i + 9401) * 10 - 5, -1.18 - Hash(i + 674) * 4.45, Hash(i + 87) * .51};
    InitReef();
    InitSpray();
    contacts.resize(Grid::Side * WetRows);
    require(film.Configure(Grid::Side, WetRows, Spacing), "해안 수막 초기화 실패");
    Reset();
}

void World::Init(GpuDevice& gpu) {
    InitSimulation();
    auto assets = AssetRoot();
    auto coast = assets / "TropicalCoast";
    auto sandRoot = coast / "BeachSand";
    sandPaint.alphaMode = MaterialAlphaMode::Opaque;
    sandPaint.normalTexture = Path(sandRoot / "normal.jpg");
    sandPaint.roughnessTexture = Path(sandRoot / "roughness.jpg");
    sandPaint.normalScale = 1.f;
    sandPaint.roughness = .91f;
    sandPaint.albedoColor = {2.16f, 1.91f, 1.73f, 1};
    sandPaint.specularAntialiasing = true;
    const SandGrainSettings grainSettings{2048, 176, .00043, .42, 80411};
    SandSurface tile;
    require(BuildSandSurface(grainSettings, tile), "모래 입자 생성 실패");
    const auto resolution = grainSettings.resolution;
    using Mip = TextureMipSemantic;
    auto upload = [&](size_t index, const std::vector<uint8>& map, Mip usage) {
        auto space =
            usage == Mip::OpaqueColor ? TextureColorSpace::Srgb : TextureColorSpace::Linear;
        require(grains[index].Initialize(
                    &gpu, resolution, resolution, map.data(), TextureFilter::Linear, space,
                    {true, TextureAddressMode::Repeat, true, usage == Mip::NormalVariance, usage}),
                "모래 입자 업로드 실패");
    };
    upload(0, tile.color, Mip::OpaqueColor);
    upload(1, tile.normal, Mip::NormalVariance);
    upload(2, tile.roughness, Mip::PerceptualRoughness);
    sandPaint.surface.emplace().detailScale = float(1. / (.77 * tile.widthMetres));
    wetSandPaint = sandPaint;
    wetSandPaint.terrainLayer.emplace().baseColorTexture = Path(sandRoot / "albedo.jpg");
    wetSandPaint.terrainLayer->roughnessTexture = sandPaint.roughnessTexture;
    wetSandPaint.normalScale = .82f;
    const std::array<uint8, 4> polished{44, 44, 44, 255};
    require(wetRoughness.Initialize(&gpu, 1, 1, polished.data(), TextureFilter::Linear,
                                    TextureColorSpace::Linear),
            "젖은 모래 거칠기 초기화 실패");
    int w = 0, h = 0;
    std::vector<uint8> bytes;
    require(AssetManager::DecodeTextureCpu(Path(sandRoot / "albedo.jpg"), w, h, bytes) &&
                sandColor.Initialize(
                    &gpu, w, h, bytes.data(), TextureFilter::Linear, TextureColorSpace::Srgb,
                    {true, TextureAddressMode::Repeat, true, false, Mip::OpaqueColor}),
            "해변 모래 색상 맵을 읽을 수 없습니다.");
    require(AssetManager::DecodeTextureCpu(Path(assets / "LakesideOcean/coastal-capillary.png"), w,
                                           h, bytes) &&
                capillary.Initialize(
                    &gpu, w, h, bytes.data(), TextureFilter::Linear, TextureColorSpace::Linear,
                    {true, TextureAddressMode::Repeat, true, true, TextureMipSemantic::NormalMean}),
            "잔물결 맵을 읽을 수 없습니다.");
    seaPaint.albedoColor = {.019f, .158f, .187f, 1};
    seaPaint.roughness = .089f;
    seaPaint.normalScale = .33f;
    seaPaint.water->absorption = {.61, .215, .14};
    seaPaint.doubleSided = true;
    for (int i = 0; i < 2; i++) {
        const auto folder = coast / (i ? "Rock07" : "Boulder01");
        const std::string n = i ? "rock_07" : "boulder_01";
        std::string error;
        const auto model = ModelAsset::Load(Path(folder / (n + "_2k.gltf")), error);
        require(model && !model->submeshes.empty(), "해변 바위 읽기 실패 " + error);
        const auto& source = model->submeshes.front();
        const auto center = (source.boundsMin + source.boundsMax) * .5;
        const auto dims = source.boundsMax - source.boundsMin;
        auto& item = stones[i];
        std::vector<Vertex3D> vertices;
        for (const auto& v : source.vertices)
            vertices.push_back({(v.position - center) * (2. / std::max({dims.x, dims.y, dims.z})),
                                v.normal, v.texCoords});
        require(item.mesh.Upload(&gpu, vertices, source.indices), "바위 업로드 오류");
        auto& mat = item.paint;
        mat.alphaMode = MaterialAlphaMode::Opaque;
        mat.baseColorTexture = Path(folder / "textures" / (n + "_diff_2k.jpg"));
        mat.normalTexture = Path(folder / "textures" / (n + "_nor_gl_2k.jpg"));
        mat.normalScale = .74f;
        mat.roughness = .81f;
        mat.specularAntialiasing = true;
    }
    oval(gpu, handStone, true);
    oval(gpu, particle, false);
    stonePaint.alphaMode = MaterialAlphaMode::Opaque;
    stonePaint.triplanarScale = 3.7f;
    stonePaint.normalScale = .75f;
    stonePaint.roughness = .78f;
    stonePaint.baseColorTexture = Path(assets / "TropicalRock/albedo.jpg");
    stonePaint.normalTexture = Path(assets / "TropicalRock/normal.png");
    stonePaint.albedoColor = {1.87f, 2.08f, 2.49f, 1};
    stonePaint.motionInstance = 101;
    InitParticles(gpu);
    BuildStrand(gpu);
}

void World::InitReef() {
    pebbles = {{{4.75, 0, -.29}, 1.32, .5, 0},  {{4.33, 0, -1.48}, .76, 1.31, 1},
               {{3.43, 0, -.61}, .33, -.54, 0}, {{3.68, 0, .54}, .55, -.3, 1},
               {{3.07, 0, .77}, .24, 2.4, 0},   {{2.71, 0, .21}, .17, .71, 1},
               {{2., 0, -2.6}, .63, 1.3, 1},    {{-1.08, 0, -.24}, .19, 2.7, 1},
               {{2.48, 0, -1.08}, .29, 2.1, 1}, {{1.63, 0, .95}, .108, 1., 0},
               {{1.92, 0, .47}, .12, .41, 1},   {{-.53, 0, -.38}, .08, 3., 0}};
    for (int i = 1; i <= 123; i++) {
        const double x = Hash(i) * 12 - 4., z = Hash(i + 313) * 7 - 3;
        const auto scale = .007 + .043 * std::pow(Hash(i + 223), 3);
        pebbles.push_back({{x, 0, z}, scale, 6.28 * Hash(i + 118), i % 2});
    }
    for (int i = 0; i < 12; i++)
        pebbles.push_back({{6 + i * 1.6, 0, Hash(i + 33) * 3 - .55},
                           .56 + Hash(i) * 1.7,
                           Hash(i + 37) * 6,
                           i % 2});
    reef = {{{12.4, -.72, -14.1}, 3.1, 1.2, 0},  {{16.5, -.64, -16.3}, 4.3, .45, 1},
            {{10.3, -.32, -13.7}, 1.52, 3.2, 1}, {{8.87, -.74, -12.8}, 1.45, 2.7, 0},
            {{7.23, -.63, -12.4}, 1.11, .4, 1},  {{5.8, -.62, -10.8}, 1.12, 1.6, 0},
            {{20.6, -1.1, -17.2}, 6.3, 3.4, 0},  {{25.3, -1.6, -19.7}, 7.1, 4.4, 1},
            {{33.2, -1.1, -20.7}, 9.5, 1.6, 0},  {{2.05, -.22, -2.64}, .76, .51, 0},
            {{2.77, -.28, -2.88}, .61, 1.45, 1}, {{3.15, -.30, -2.18}, .58, 2.65, 0},
            {{3.56, -.15, -2.06}, .84, 1.37, 1}, {{-4.9, -.68, -9.3}, 1.37, 2.1, 1},
            {{-5.9, -.48, -9.65}, 1.8, .37, 0},  {{-6.82, -.51, -8.35}, 1.31, .65, 1}};
    std::vector<Vec3> centers;
    centers.reserve(sites.size());
    for (double z : axis)
        for (double x : axis)
            centers.emplace_back(x, 0, z - 1.47);
    StaticInstanceIndex grid;
    require(grid.Build(centers), "해안 격자 색인 생성 실패");
    std::vector<uint32> nearby;
    const auto influence = [&](const Pebble& stone) {
        if (stone.scale < .075 || stone.p.z > 1.2)
            return;
        const Vec3 anchor{stone.p.x, 0, stone.p.z};
        const double radius = stone.scale;
        const double width = radius * .57 + .105;
        require(grid.QuerySphere(anchor, radius + width * 1.6, nearby), "암초 영향 범위 오류");
        for (const auto id : nearby) {
            const auto delta = centers[id] - anchor;
            const double distance = std::sqrt(delta.Dot(delta));
            auto& site = sites[id];
            const double edge = radius * (.89 + .105 * site.shade);
            const double ring = 1 - smooth(std::abs(distance - edge) / width);
            site.reef = std::max(site.reef, ring * smooth(radius / .26));
        }
    };
    std::ranges::stable_sort(pebbles, {}, &Pebble::type);
    std::ranges::stable_sort(reef, {}, &Pebble::type);
    for (const auto& stone : pebbles)
        influence(stone);
    for (const auto& stone : reef)
        influence(stone);
}

void World::InitParticles(GpuDevice& gpu) {
    std::vector<uint8> bytes(128 * 128 * 4);
    for (int j = 0; j < 128; j++)
        for (int i = 0; i < 128; i++) {
            const double x = (i - 63.5) / 64., z = (j - 63.5) / 64.;
            auto k = (j * 128 + i) * 4;
            bytes[k] = bytes[k + 1] = bytes[k + 2] = 255;
            bytes[k + 3] = uint8(255 * std::pow(std::max(0., 1. - x * x - z * z), 2));
        }
    require(soft.Initialize(&gpu, 128, 128, bytes.data(), TextureFilter::Linear,
                            TextureColorSpace::Linear),
            "부유물 텍스처 업로드 실패");
    for (int j = 0; j < 128; ++j) {
        for (int i = 0; i < 128; ++i) {
            const double u = (i - 63.5) / 64., v = (j - 63.5) / 64.;
            const double x = u + .16 * Turbulence(v * 6.5, u * 4.3);
            const double y = v - .15 * Turbulence(u * 5.8, v * 4.7);
            const double density = .34 * Turbulence(7 * x, 5 * y) +
                                   .29 * Turbulence(13 * y, 17 * x) +
                                   .21 * Turbulence(27 * x, 33 * y) + .16 * Hash(j * 128 + i);
            const double falloff = smooth(1 - u * u - v * v);
            bytes[(j * 128 + i) * 4 + 3] = uint8(255 * falloff * smooth((density - .34) * 3.1));
        }
    }
    require(aerosol.Initialize(&gpu, 128, 128, bytes.data(), TextureFilter::Linear,
                               TextureColorSpace::Linear, {true, TextureAddressMode::Repeat, true}),
            "물안개 텍스처 업로드 실패");
    const std::array<Vertex3D, 4> quad{{{{-1, -1, 0}, {0, 0, 1}, {0, 1}},
                                        {{1, -1, 0}, {0, 0, 1}, {1, 1}},
                                        {{1, 1, 0}, {0, 0, 1}, {1, 0}},
                                        {{-1, 1, 0}, {0, 0, 1}, {0, 0}}}};
    require(cloudQuad.Upload(&gpu, quad, std::array<uint32, 6>{0, 1, 2, 0, 2, 3}),
            "모래 구름 생성 실패");
    std::vector<uint32> indices;
    for (uint32 i = 0; i < Suspended + Disturbed; ++i) {
        const auto k = i * 4;
        sedimentVertices.insert(sedimentVertices.end(), quad.begin(), quad.end());
        indices.insert(indices.end(), {k, k + 1, k + 2, k, k + 2, k + 3});
    }
    require(sedimentMesh.UploadStreamed(&gpu, sedimentVertices, indices), "부유 입자 초기화 실패");
    const size_t capacity =
        sources.size() - OpenWaterSources + (OpenWaterSources + 4) / 5 + 3 * Grid::Side;
    indices.clear();
    mistVertices.clear();
    for (uint32 i = 0; i < capacity; ++i) {
        const auto k = i * 4;
        mistVertices.insert(mistVertices.end(), quad.begin(), quad.end());
        indices.insert(indices.end(), {k, k + 1, k + 2, k, k + 2, k + 3});
    }
    require(mistMesh.UploadStreamed(&gpu, mistVertices, indices), "물안개 초기화 실패");
}

void World::UpdateSwell() {
    if (!ocean || time == waveTime)
        return;
    std::array<double, Grid::Side> offshore{};
    for (size_t i = 0; i < axis.size(); ++i)
        offshore[i] = 1.47 - axis[i];
    waveGrid.resize(axis.size() * axis.size());
    jobs->Run(0, Grid::Side, [&](int begin, int end) {
        const auto rows = std::span(offshore).subspan(begin, end - begin);
        const auto out =
            std::span(waveGrid).subspan(begin * axis.size(), rows.size() * axis.size());
        require(swell.SampleGrid(axis, rows, time, out), "너울 격자 계산 실패");
    });
    waveTime = time;
}

void World::UpdateFilm() {
    if (contacts.empty() || fractureSite || time - filmTime < 1. / 30 - 1.e-8)
        return;
    UpdateSwell();
    const double dt = std::min(.25, time - filmTime);
    const auto history = film.Cells();
    jobs->Run(FilmStart(), FirstWetRow + WetRows, [&](int begin, int end) {
        for (int j = begin; j < end; ++j) {
            const double z = axis[j] - 1.47;
            const double dz = Spacing / (axis[j + 1] - axis[j]);
            for (int i = 0; i < Grid::Side; ++i) {
                const double x = axis[i];
                const auto k = (j - FirstWetRow) * Grid::Side + i;
                const auto& site = sites[j * Grid::Side + i];
                const double delta = deformed ? bed.Height(x, z) : 0.;
                const double depth =
                    Surface(site, x, z, ocean ? &waveGrid[j * Grid::Side + i] : nullptr) -
                    site.bedHeight - delta;
                const double turbulence = 1 - smooth((depth - .021) / .069);
                const double rise = (depth - history[k].previousDepth) / dt;
                const double drift = std::clamp(rise * 1.8, -.33, .46) * smooth(depth / .019) *
                                     (1 - smooth((depth - .035) / .18));
                const double waveFoam = ocean ? waveGrid[j * Grid::Side + i].foam : 0.;
                const double rebound = ocean ? site.reef * smooth(depth / .08) *
                                                   (.26 + .74 * smooth((rise + .32) / 1.08))
                                             : 0.;
                const double aeration = std::min(1., waveFoam + .57 * rebound);
                const double bore =
                    ocean ? .41 * aeration * waveGrid[j * Grid::Side + i].speed : 0.;
                contacts[k] = {depth,
                               std::max(0., -delta),
                               turbulence,
                               {.065 * aeration, (drift + bore) * dz},
                               aeration};
            }
        }
    });
    require(film.Advance(dt, contacts), "해안 수막 계산 실패");
    filmTime = time;
}

std::span<const Vertex3D> World::WaterVertices() const {
    return water.v;
}

void World::EvaluateTerrain() {
    if (evaluatedTime == time || (fractureSite && evaluatedTime >= 0))
        return;
    require(!sites.empty(), "해안 격자가 준비되지 않았습니다");
    UpdateSwell();
    const auto history = film.Cells();
    const double age = time - entry.time;
    const double impact = age >= 0 && age < 2.6 ? std::exp(-2 * age) : 0.;
    const ShoreFilm dry{};
    std::array<double, Grid::Side> peak{};
    const bool updateBed = deformed || evaluatedTime < 0;
    jobs->Run(0, Grid::Side, [&](int begin, int end) {
        for (int j = begin; j < end; j++) {
            const double z = axis[j] - 1.47;
            const bool inFilm = j >= FilmStart() && j < FirstWetRow + WetRows;
            for (int i = 0; i < Grid::Side; i++) {
                const double x = axis[i];
                const int k = j * Grid::Side + i;
                auto& floor = sand.v[k];
                auto& sea = water.v[k];
                const double delta = deformed ? bed.Height(x, z) : 0.;
                const double height = sites[k].bedHeight + delta;
                const auto& f = inFilm ? history[k - FirstWetRow * Grid::Side] : dry;
                const double surface =
                    inFilm && time == filmTime
                        ? height + f.previousDepth
                        : Surface(sites[k], x, z, ocean ? &waveGrid[k] : nullptr);
                double wet = std::max(f.wetness, 1 - smooth((height - .025) / .113));
                double shade = (1 - .405 * wet) * (1. + std::clamp(delta * 2.3, -.30, .14));
                if (updateBed) {
                    floor.position = {x, height, z};
                    floor.texCoords = {x * .77, z * .77};
                }
                if (ocean) {
                    const double saturation = smooth((wet - .32) / .63);
                    const double glaze = smooth((wet - .78 + .021 * sites[k].shade) / .22);
                    const double tone = (1.01 + .065 * sites[k].shade) * (1 - .55 * saturation);
                    floor.color = {float(1.065 * tone), float(.981 * tone), float(.866 * tone),
                                   float(1. - glaze)};
                } else {
                    floor.color = {float(1.08 * shade), float(.97 * shade), float(.864 * shade), 1};
                }
                double level = surface;
                if (f.retainedDepth > .002)
                    level = std::max(level, height + f.retainedDepth);
                const double depth = level - height;
                double foam = f.foam * (ocean ? .51 : 1.04);
                if (ocean) {
                    const auto& crest = waveGrid[k];
                    const double streak = .71 + .21 * std::sin(7.3 * x - z * 3.1 + time) +
                                          .13 * std::cos(13.1 * x + 11 * z + 2 * time);
                    const double cap = smooth((level - .08) / .32);
                    foam = std::max(foam, crest.foam * streak + .28 * crest.spray);
                    foam += (.17 + .27 * crest.foam + .16 * cap) * sites[k].reef *
                            (.78 + .22 * sites[k].shade);
                }
                if (depth >= -.035 && depth < .082) {
                    const double froth =
                        (1 - smooth((depth - .009) / .073)) *
                        ((ocean ? .40 : .56) + .23 * std::sin(x * 4.2 + z * 7.3 - time * 2) +
                         .12 * std::sin(x * 15 - z * 27 + time));
                    foam = std::max(foam, froth);
                }
                if (!ocean && depth > 0 && depth < .145) {
                    const double wake = (1 - smooth((depth - .036) / .109)) *
                                        (.66 + .14 * std::sin(6.2 * x + 9.4 * z - time * 1.6));
                    foam = std::max(foam, wake + .17 * f.foam);
                }
                if (impact > 0) {
                    const double dx = x - entry.position.x, dz = z - entry.position.z;
                    const double radius = std::sqrt(dx * dx + dz * dz);
                    foam += impact * (1. - smooth(std::abs(radius - age * 1.4) / .29));
                }
                const double bubbles =
                    std::min(.045, f.foamThickness + .003 * foam * smooth(depth / .022));
                const double lift = std::min(std::max(0., depth * .35), bubbles * .48);
                peak[j] = std::max(peak[j], bubbles);
                sea.position = {x, level + lift, z};
                sea.texCoords = {bubbles, f.foamAge};
                const auto alpha = float(1 - std::clamp(foam, 0., 1.));
                if (ocean) {
                    const double shallows = 1 - smooth((depth - .25) / 1.9);
                    const double cloud = smooth((level + .06) / .54);
                    sea.color = {1.f, float(.66 + .58 * shallows + .29 * cloud),
                                 float(.86 + .16 * shallows + .11 * cloud), alpha};
                } else
                    sea.color = {1, 1, 1, alpha};
            }
        }
    });
    peakFoamThickness = *std::max_element(peak.begin(), peak.end());
    if (updateBed)
        sand.Normals(*jobs);
    water.Normals(*jobs);
    if (ocean) {
        BuildBreaker();
        UpdateSpray();
    }
    evaluatedTime = time;
}

void World::Terrain(GpuDevice& gpu) {
    EvaluateTerrain();
    if (terrainTime == evaluatedTime && sand.mesh.IsValid() && water.mesh.IsValid())
        return;
    if (deformed || terrainTime < filmTime || !sand.mesh.IsValid())
        sand.Sync(gpu);
    water.Sync(gpu);
    if (ocean)
        breaker.Sync(gpu);
    terrainTime = evaluatedTime;
}

CoastalWaterFrame World::Prepare(GpuDevice& gpu, Render3DSettings& settings, Vec3 eye) {
    Terrain(gpu);
    PrepareGrains(gpu, eye);
    settings.weatherTime = time;
    const double level = Sea(eye.x, eye.z);
    const double air = smooth((eye.y - level - .035) / .21);
    const bool sunset = ocean && settings.sun.direction.y > -.3;
    lowSun = sunset;
    if (ocean)
        seaPaint.albedoColor = sunset ? Vec4{.026f, .101f, .154f, 1} : Vec4{.008f, .216f, .271f, 1};
    settings.fog.color = sunset  ? Vec3{1., .55, .33}
                         : ocean ? Vec3{.49, .68, .88}
                                 : Vec3{.38, .51, .64};
    settings.fog.density = float((sunset ? .0021 : ocean ? .00115 : .0018) * air);
    settings.fog.heightFalloff = 0;
    settings.fog.maxDistance = 240;
    CoastalWaterFrame frame{float(std::fmod(time, 256.)), 0, 1, std::nullopt, 0.};
    frame.optics.extinction = seaPaint.water->absorption;
    frame.optics.cameraWaveHeight = level;
    frame.optics.foamProfileUV = true;
    const double step = .0185;
    frame.optics.cameraSlope = {(Sea(eye.x + step, eye.z) - Sea(eye.x - step, eye.z)) / (2 * step),
                                (Sea(eye.x, eye.z + step) - Sea(eye.x, eye.z - step)) / (2 * step)};
    return frame;
}

void World::DrawSediment(Renderer3D::Context& renderer, const PerspectiveCamera& camera) {
    const auto eye = camera.GetPosition();
    const double immersed = smooth((Sea(eye.x, eye.z) - eye.y) / .12);
    if (immersed <= 0)
        return;
    const auto forward = (camera.GetTarget() - eye).Normalized();
    const auto right = forward.Cross(Up).Normalized();
    const auto up = right.Cross(forward);
    const auto age = time - cloud;

    struct Grain {
        Vec3 p;
        double depth, radius, opacity;
    };

    std::vector<Grain> visible;
    visible.reserve(Suspended + Disturbed);
    for (int i = 0; i < Suspended + Disturbed; ++i) {
        Vec3 p;
        double opacity;
        const auto phase = Tau * Hash(i + 1187);
        const auto seed = Hash(i + 71);
        if (i < Suspended) {
            p = {6 * Hash(i) - 3 + .078 * std::sin(phase + time * .69),
                 -1.27 * Hash(i + 254) + .024 * std::sin(phase + time),
                 -2.1 - 6.3 * Hash(i + 813) + .14 * std::cos(phase + time * .52)};
            opacity = .19 + .21 * seed;
        } else {
            if (age <= 0 || age >= 4.5)
                break;
            const auto radius = .064 + (.13 + .38 * seed) * std::sqrt(age);
            const auto rise = (.14 + .42 * Hash(i + 63)) * (1 - std::exp(-3.7 * age));
            p = sediment + Vec3{radius * std::cos(phase) + age * .053,
                                rise - age * (.056 + .064 * seed),
                                radius * std::sin(phase) - .031 * age};
            opacity = .54 * smooth(age * 7) * (1 - smooth(age / 4.5));
        }
        const auto depth = (p - eye).Dot(forward);
        if (depth < .06 || depth > 4.5 || p.y >= Sea(p.x, p.z) || p.y <= Bed(p.x, p.z))
            continue;
        const auto size = Hash(i + 9818);
        opacity *= immersed * smooth((depth - .06) / .29) * (1 - smooth(depth / 4.5));
        visible.push_back({p, depth, .00049 + .00132 * size * size, opacity});
    }
    std::sort(visible.begin(), visible.end(),
              [](const Grain& a, const Grain& b) { return a.depth > b.depth; });
    size_t k = 0;
    for (const auto& g : visible) {
        for (int j = 0; j < 4; ++j) {
            auto& v = sedimentVertices[k++];
            v.position = g.p + (right * ((j == 1 || j == 2) ? 1. : -1.) + up * (j < 2 ? -1. : 1.)) *
                                   g.radius;
            v.normal = forward * -1.;
            v.color = {1, .92f, .73f, float(g.opacity)};
        }
    }
    for (; k < sedimentVertices.size(); ++k)
        sedimentVertices[k].position = {};
    require(sedimentMesh.UpdateVertices(sedimentVertices), "부유 입자 갱신 실패");
    Material3D dust;
    dust.alphaMode = MaterialAlphaMode::Blend;
    dust.doubleSided = true;
    dust.emissive = {.64, .65, .53};
    renderer.DrawMesh(sedimentMesh, Mat4::Identity(), dust, &soft);
}

void World::DrawReef(Renderer3D::Context& renderer) {
    Material3D shell;
    shell.alphaMode = MaterialAlphaMode::Opaque;
    shell.roughness = .59f;
    shell.specularAntialiasing = true;
    renderer.DrawMesh(strand, Mat4::Identity(), shell);
    for (const auto& b : reef) {
        auto paint = stones[b.type].paint;
        const bool wet = b.scale < 1.9;
        paint.gpuInstancing = true;
        paint.albedoColor = wet ? Vec4{.45f, .515f, .54f, 1} : Vec4{.72f, .68f, .63f, 1};
        if (wet) {
            paint.roughness = .41f;
            paint.surface.emplace().clearCoat = .45f;
        }
        const double scale = b.scale;
        renderer.DrawMesh(stones[b.type].mesh,
                          Mat4::Translate(b.p) * Mat4::RotateY(b.yaw) *
                              Mat4::Scale({scale * 1.21, scale * .92, scale}),
                          paint);
    }
}

void World::Draw(Renderer3D::Context& renderer, const PerspectiveCamera& camera) {
    const Mat4 id = Mat4::Identity();
    renderer.DrawMeshWithTextures(sand.mesh, id, ocean ? wetSandPaint : sandPaint,
                                  {.baseColor = &sandColor,
                                   .roughness = ocean ? &wetRoughness : nullptr,
                                   .detailColor = &grains[0],
                                   .detailNormal = &grains[1],
                                   .detailRoughness = &grains[2],
                                   .granularSurface = true});
    layerStats = {};
    if (closeGrains)
        DrawField(renderer, camera);
    Material3D grainMaterial;
    grainMaterial.alphaMode = MaterialAlphaMode::Opaque;
    grainMaterial.roughness = .69f;
    grainMaterial.specularAntialiasing = true;
    grainMaterial.gpuInstancing = false;
    for (size_t page = 0; page < activePages; ++page)
        renderer.DrawMesh(grainPages[page], id, grainMaterial);
    if (fractureSite) {
        grainMaterial.normalTexture = sandPaint.normalTexture;
        grainMaterial.normalScale = .48f;
        grainMaterial.albedoColor = {3.08f, 2.84f, 2.63f, 1};
        grainMaterial.triplanarScale = 82.f;
        renderer.DrawMeshWithTextures(macroBed, id, grainMaterial, {.baseColor = &sandColor});
    }
    if (clodVisible) {
        grainMaterial.roughness = .54f;
        grainMaterial.triplanarScale = 0;
        grainMaterial.normalScale = .66f;
        grainMaterial.albedoColor = {2.38f, 2.23f, 2.19f, 1};
        auto& mineral = grainMaterial.surface.emplace();
        mineral.clearCoat = .16f;
        mineral.coatRoughness = .35f;
        renderer.DrawMeshWithTextures(clodMesh, id, grainMaterial, {.baseColor = &sandColor});
    }
    if (fractureSite)
        return;
    uint64 idx = 300;
    for (const auto& b : pebbles) {
        auto p = b.p;
        p.y = Bed(p.x, p.z) + b.scale * .10;
        auto paint = stones[b.type].paint;
        paint.motionInstance = ++idx;
        paint.gpuInstancing = true;
        const float wet = p.y < .105 ? .58f : 1.f;
        paint.albedoColor = {wet * 1.11f, wet * .94f, wet * .81f, 1};
        if (ocean && b.scale > .07 && p.y < .18) {
            paint.roughness = .41f;
            paint.surface.emplace().clearCoat = .4f;
        }
        const auto s = b.scale;
        renderer.DrawMesh(stones[b.type].mesh,
                          Mat4::Translate(p) * Mat4::RotateY(b.yaw) * Mat4::Scale({s, s, s}),
                          paint);
    }
    if (ocean)
        DrawReef(renderer);
    else
        renderer.DrawMesh(handStone,
                          Mat4::Translate(rock) * Mat4::RotateX(tilt) * Mat4::RotateZ(.3) *
                              Mat4::Scale({Radius, Radius, Radius}),
                          stonePaint);
    renderer.DrawMeshWithTextures(water.mesh, id, seaPaint, {.normal = &capillary});
    if (ocean) {
        renderer.DrawMeshWithTextures(breaker.mesh, id, seaPaint, {.normal = &capillary});
        DrawSurf(renderer, camera);
    }
    const double age = time - entry.time;
    if (age >= 0 && age < 1.6) {
        Material3D spray;
        spray.alphaMode = MaterialAlphaMode::Opaque;
        spray.albedoColor = {.86f, .91f, .94f, 1};
        spray.roughness = .19f;
        spray.emissive = {.49, .54, .59};
        spray.gpuInstancing = true;
        for (const auto& d : droplets) {
            auto p = d.start + d.velocity * age - Up * (4.905 * age * age);
            if (p.y < Sea(p.x, p.z) - .025)
                continue;
            const auto r = d.radius * (1 - .54 * age);
            renderer.DrawMesh(particle, Mat4::Translate(p) * Mat4::Scale({r, r * 1.45, r}), spray);
        }
        Material3D mist;
        mist.alphaMode = MaterialAlphaMode::Blend;
        mist.emissive = {.55, .61, .63};
        auto dir = camera.GetTarget() - camera.GetPosition();
        const auto facing = Mat4::RotateY(std::atan2(-dir.x, -dir.z));
        for (int i = 0; i < 35; i++) {
            const auto& d = droplets[i];
            auto p = d.start + d.velocity * (age * .54) - Up * (2.72 * age * age);
            if (p.y < entry.position.y - .09)
                continue;
            const double r = .076 + .119 * age;
            mist.albedoColor = {.82f, .93f, 1, float(.33 * std::exp(-3.8 * age))};
            renderer.DrawMesh(cloudQuad,
                              Mat4::Translate(p) * facing * Mat4::Scale({r, r * 1.73, r}), mist,
                              &soft);
        }
    }
    DrawSediment(renderer, camera);
    const double ageSand = time - cloud;
    if (ageSand >= 0 && ageSand < 4.5) {
        auto dir = camera.GetTarget() - camera.GetPosition();
        const auto facing = Mat4::RotateY(std::atan2(-dir.x, -dir.z));
        Material3D dust;
        dust.alphaMode = MaterialAlphaMode::Blend;
        for (int i = 0; i < 42; i++) {
            const double a = Tau * Hash(i + 154);
            auto p = sediment +
                     Vec3{std::cos(a), .29 + Hash(i + 19) * .69, std::sin(a)} *
                         (.08 + .33 * Hash(i + 4) * std::sqrt(ageSand)) +
                     Vec3{.052, .034, -.03} * ageSand;
            const double r = .14 + .15 * Hash(i + 2) + .15 * ageSand;
            dust.albedoColor = {.58f, .50f, .33f,
                                float(.29 * std::exp(-.76 * ageSand) * smooth(ageSand * 6))};
            renderer.DrawMesh(cloudQuad, Mat4::Translate(p) * facing * Mat4::Scale({r, r * .84, r}),
                              dust, &soft);
        }
    }
}
} // namespace Cove
