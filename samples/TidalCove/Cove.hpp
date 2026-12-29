#pragma once
#include "RowJobs.hpp"
#include <LuxEngine/Audio/AudioEngine.hpp>
#include <LuxEngine/Physics/GranularSand.hpp>
#include <LuxEngine/Renderer/Water/SandGrainLayer.hpp>
#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <span>

namespace Cove {
using namespace LuxEngine;
constexpr Vec3 Up{0, 1, 0};
constexpr double Radius = .182;
constexpr double Duration = 38.8;

struct View {
    Vec3 eye, aim;
    double fov = 57;
};

View Tour(double t);
View OceanView(double seconds);
View ReefView(double seconds);
View FieldView(double seconds);
Render3DSettings Lighting();
Render3DSettings OceanLighting(bool sunset = false, bool enhanced = true);
std::filesystem::path AssetRoot();
std::string Path(const std::filesystem::path& path);

struct Drop {
    Vec3 start, velocity;
    double radius;
};

struct Contact {
    Vec3 position;
    double time = -20, speed = 0;
};

class World {
public:
    void Init(GpuDevice& gpu);
    void InitSimulation();
    void EvaluateTerrain();
    std::span<const Vertex3D> WaterVertices() const;
    std::span<const Vertex3D> BreakerVertices() const;
    size_t ImpactDrops() const;
    void Reset();
    void BeginFracture();
    void SetOcean(bool active);
    bool IsOcean() const;
    View FractureView(double seconds) const;
    std::optional<Vec3> fractureSite;
    void Step(double dt);
    void Direct(double t, double dt = 1. / 60.);
    void Hold(Vec3 target, double dt, bool pressing);
    void Throw(Vec3 velocity);
    void Draw(Renderer3D::Context& renderer, const PerspectiveCamera& camera);
    CoastalWaterFrame Prepare(GpuDevice& gpu, Render3DSettings& settings, Vec3 eye);
    double Bed(double x, double z) const;
    double Sea(double x, double z) const;
    double time = 0;
    Vec3 rock, velocity;
    bool held = true;
    unsigned impacts = 0;
    Vec3 sediment{};
    double cloud = -10;
    Contact entry{};
    double dug = 0;
    GranularSand particles;
    double suspendedVolume = 0;
    bool field = false;
    bool allGrains = false;
    uint32 viewportHeight = 1080;
    SandLayerStats layerStats{};
    double peakFoamThickness = 0;

private:
    void ContactSand(Vec3 p, double amount);
    void Splash(Vec3 position, double speed);
    void Terrain(GpuDevice& gpu);
    void UpdateFilm();
    void UpdateSwell();
    void BuildBreaker();
    void BuildStrand(GpuDevice& gpu);
    void MoveRock(double dt);
    void StepGrains(double dt);
    SandSupport Support(double x, double z) const;
    void PrepareGrains(GpuDevice& gpu, Vec3 eye);
    void PrepareClod(GpuDevice& gpu);
    void BuildMacroBed(GpuDevice& gpu);
    void DrawField(Renderer3D::Context& renderer, const PerspectiveCamera& camera);
    void DrawSurf(Renderer3D::Context& renderer, const PerspectiveCamera& camera);
    void DrawReef(Renderer3D::Context& renderer);
    void InitReef();
    void InitParticles(GpuDevice& gpu);
    void InitSpray();
    void UpdateSpray();
    void DrawSediment(Renderer3D::Context& renderer, const PerspectiveCamera& camera);
    static double Base(double x, double z);

    struct Grid {
        static constexpr int Side = 241;
        std::vector<Vertex3D> v;
        Mesh3D mesh;
        void Normals(RowJobs& jobs);
        void Sync(GpuDevice& gpu);
    } sand, water, breaker;

    std::unique_ptr<RowJobs> jobs;

    struct Stone {
        Mesh3D mesh;
        Material3D paint;
    };

    std::array<Stone, 2> stones;

    struct Pebble {
        Vec3 p;
        double scale, yaw;
        int type;
    };

    std::vector<Pebble> pebbles;
    std::vector<Pebble> reef;
    Material3D sandPaint, wetSandPaint, seaPaint, stonePaint;
    Mesh3D handStone, particle, cloudQuad, strand;
    GpuTexture capillary, soft, sandColor, wetRoughness, aerosol;
    std::array<GpuTexture, 3> grains;
    static constexpr int Suspended = 4096, Disturbed = 1536;
    Mesh3D sedimentMesh;
    std::vector<Vertex3D> sedimentVertices;
    Mesh3D mistMesh;
    std::vector<Vertex3D> mistVertices;
    SandBed bed;
    std::vector<Mesh3D> grainPages;
    std::vector<Vertex3D> grainVertices;
    Mesh3D clodMesh;
    Mesh3D macroBed;
    SandGrainLayer fieldLayer;
    SandGrainLayer wideLayer;
    std::vector<SandPatch> patches;
    std::vector<SandPatch> widePatches;
    std::vector<Vertex3D> clodVertices;
    bool clodVisible = false;
    size_t activePages = 0;
    double grainTime = -1;
    bool closeGrains = false;
    Vec3 grainEye{};
    std::vector<Drop> droplets;
    double tilt = 0;
    bool submerged = false;
    bool onFloor = false;

    struct Site {
        std::array<double, 26> waves;
        double bedHeight;
        double reef = 0;
        double shade = 0;
    };

    static Site SampleSite(double x, double z);
    using WavePhase = std::array<double, 26>;
    static WavePhase PhaseAt(double seconds);
    static double WaveLevel(const Site& site, const WavePhase& phase, const BeachWave* wave,
                            double z);
    void SetWaveTime();
    double Surface(const Site& site, double x, double z, const BeachWave* cached = nullptr) const;
    WavePhase oscillation{};
    std::vector<Site> sites;
    BeachSwell swell;
    std::vector<BeachWave> waveGrid;

    struct SpraySource {
        double x, z, offset;
        double obstacle = 0;
        double birth = -10;
        BeachWave launch{};
        double impulse = 0;
    };

    static constexpr uint32 OpenWaterSources = 4600;

    struct Airborne {
        Vec3 point;
        double radius, opacity;
    };

    std::vector<SpraySource> sources;
    std::vector<Airborne> splashDrops, seaMist;
    size_t impactDrops = 0;
    bool lowSun = false;
    double waveTime = -1;
    bool ocean = false;
    static constexpr int FirstWetRow = 21, WetRows = 204;

    int FilmStart() const {
        return ocean ? FirstWetRow : 96;
    }

    static constexpr double Spacing = .037;
    int Cell(double coordinate) const;
    double WaterHeight(double x, double z) const;
    std::array<double, Grid::Side> axis{};
    ShoreFilmGrid film;
    std::vector<ShoreContact> contacts;
    double filmTime = -1, terrainTime = -1;
    double evaluatedTime = -1;
    bool deformed = false;
    double lastWash = 0;
    Vec3 lastDrag{};
    Vec3 pickup{};
    bool dragging = false;
};
} // namespace Cove
