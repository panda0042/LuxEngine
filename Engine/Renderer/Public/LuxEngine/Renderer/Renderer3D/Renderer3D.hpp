#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <LuxEngine/Core/Math.hpp>
#include <LuxEngine/Renderer/RHI/Buffer.hpp>
#include <LuxEngine/Renderer/RHI/GpuDevice.hpp>
#include <LuxEngine/Renderer/RHI/Material3D.hpp>
#include <LuxEngine/Renderer/Renderer3D/Render3DSettings.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace LuxEngine {
class ModelAsset;
struct PreparedRenderAssets;
struct ModelPose;
struct ModelSubmesh;

struct Vertex3D {
    Vec3 position;
    Vec3 normal;
    Vec2 texCoords;
    Vec4 color{1, 1, 1, 1};
    float windWeight = 0; // 0 at a rooted vertex, 1 at a flexible tip.
};

struct MaterialTextures3D {
    GpuTexture* baseColor = nullptr;
    GpuTexture* normal = nullptr;
    GpuTexture* roughness = nullptr;
    bool unlitSprite = false;
    GpuTexture* metallic = nullptr;
    GpuTexture* occlusion = nullptr;
    GpuTexture* emissive = nullptr;
    GpuTexture* height = nullptr;
    GpuTexture* detailColor = nullptr;
    GpuTexture* detailNormal = nullptr;
    GpuTexture* detailRoughness = nullptr;
    bool granularSurface = false;
};

class LUX_API PerspectiveCamera {
public:
    PerspectiveCamera();
    PerspectiveCamera(double fovRadians, double aspect, double nearClip, double farClip);

    void SetPerspective(double fovRadians, double aspect, double nearClip, double farClip);

    void SetPosition(const Vec3& position);

    void SetTarget(const Vec3& target);

    void SetUp(const Vec3& up);

    // Keep this ID stable during motion; change it for a cut within the same render context.
    void SetHistoryId(uint64 id);

    uint64 GetHistoryId() const;

    const Vec3& GetPosition() const;

    const Vec3& GetTarget() const;

    const Mat4& GetProjectionMatrix() const;

    const Mat4& GetViewMatrix() const;

    const Mat4& GetViewProjectionMatrix() const;

private:
    void SetView(const Vec3& position, const Vec3& target, const Vec3& up);

    Mat4 projectionMatrix_ = Mat4::Identity();
    Mat4 viewMatrix_ = Mat4::Identity();
    Mat4 viewProjectionMatrix_ = Mat4::Identity();
    Vec3 position_{0.0f, 0.0f, 5.0f};
    Vec3 target_{0.0f, 0.0f, 0.0f};
    Vec3 up_{0.0f, 1.0f, 0.0f};
    uint64 historyId_ = 0;
};

struct MeshLodSelection {
    uint32 level = 0;
    float blend = 0;
    double projectedPixels = 0;
};

// Descending pixel thresholds separate levels. A positive blend pairs level with level + 1.
LUX_API std::optional<MeshLodSelection> SelectMeshLod(const PerspectiveCamera& camera, Vec3 center,
                                                      double diameter, uint32 viewportHeight,
                                                      std::span<const double> thresholds,
                                                      double fadeFraction = .1);

class LUX_API Mesh3D {
public:
    Mesh3D() = default;
    Mesh3D(const Mesh3D&) = delete;
    Mesh3D& operator=(const Mesh3D&) = delete;
    Mesh3D(Mesh3D&&) noexcept = default;
    Mesh3D& operator=(Mesh3D&&) noexcept = default;

    bool Upload(GpuDevice* device, std::span<const Vec3> positions,
                std::span<const uint32> indices);
    bool Upload(GpuDevice* device, std::span<const Vertex3D> vertices,
                std::span<const uint32> indices);
    // Static Y-up terrain. Distance bands are horizontal world metres, offsets are local heights.
    bool UploadTerrain(GpuDevice* device, std::span<const Vertex3D> vertices,
                       std::span<const uint32> indices, std::span<const float> heightOffsets,
                       float start, float end);
    bool UploadStreamed(GpuDevice* device, std::span<const Vertex3D> vertices,
                        std::span<const uint32> indices);
    bool UpdateVertices(std::span<const Vertex3D> vertices);
    // Creates a periodic patch centered on the mesh origin. Use WaterSurface::MakeMaterial
    // to shade the surface with the foam computed by the GPU.
    bool UploadOcean(GpuDevice* device, const OceanSpectrum& spectrum);
    bool ShareOceanGrid(GpuDevice* device, const Mesh3D& source, uint32 step);
    // Records the GPU transform inside an open frame, before any draw that uses this mesh.
    bool UpdateOcean(float timeSeconds);
    bool UploadSkinned(GpuDevice* device, const ModelSubmesh& submesh);
    // Bone matrices map bind-local vertices to current node-local space.
    bool UpdateSkin(std::span<const Mat4> palette, Vec3 localMinimum, Vec3 localMaximum);
    void Release();
    bool IsValid() const;

    uint32 GetIndexCount() const;

private:
    friend class Renderer3D;
    template <class VertexAt>
    bool UpdateVertexData(size_t count, VertexAt vertexAt, std::vector<RenderVertex>& data);
    bool Upload(GpuDevice* device, std::span<const Vertex3D> vertices,
                std::span<const uint32> indices, BufferType vertexType,
                std::span<const float> heightOffsets = {}, float start = 0, float end = 0);

    struct StreamCache {
        std::vector<RenderVertex> vertices;
        std::array<Ref<GpuBuffer>, 2> history;
        uint32 write = 0;
    };

    std::unique_ptr<StreamCache> stream_;
    Ref<GpuBuffer> vertices_;
    Ref<GpuBuffer> indices_;
    uint32 indexCount_ = 0;
    uint64 geometryRevision_ = 0;
    bool ocean_ = false;
    uint32 oceanResolution_ = 0;
    uint32 skinBones_ = 0;
    Vec3 origin_;
    Vec3 minimum_, maximum_;
};

struct CoastalOptics {
    Vec3 extinction{.58, .19, .126};
    Vec3 scatterColor{.002, .109, .154};
    double cameraWaveHeight = 0;
    Vec2 cameraSlope{};
    bool foamProfileUV = false;
};

struct CoastalWaterFrame {
    float timeSeconds = 0;
    float breakerHeight = 0;
    float shoreRunup = 0;
    std::optional<CoastalArc> arc;
    std::optional<double> shorelineLevel;
    CoastalOptics optics{};
};

// Everything BeginScene needs besides the camera. Scene::MakeRenderView fills it from a scene.
struct LUX_API SceneRenderView {
    // Explicit constructors keep BeginScene(camera, {}) on the directional-light overload and
    // stop a bare Render3DSettings from converting into a view without its exposure and lights.
    explicit SceneRenderView() = default;

    explicit SceneRenderView(Render3DSettings renderSettings, float viewExposure = 1.0f,
                             std::span<const PointLight> lights = {},
                             std::optional<CoastalWaterFrame> coast = std::nullopt)
        : settings(std::move(renderSettings)), exposure(viewExposure),
          pointLights(lights.begin(), lights.end()), coastalWater(std::move(coast)) {}

    Render3DSettings settings{};
    float exposure = 1.0f;
    std::vector<PointLight> pointLights;
    std::optional<CoastalWaterFrame> coastalWater;

    // Matches the former BeginScene(camera, light) overload: no shadows, IBL or tone mapping.
    static SceneRenderView Unlit(const DirectionalLight& sun,
                                 std::span<const PointLight> lights = {});
};

class LUX_API Renderer3D {
public:
    static constexpr size_t MaxPointLights = MaxSceneLocalLights;

    static std::vector<PointLight> SelectPointLights(std::span<const PointLight> candidates,
                                                     Vec3 observer);

    struct Statistics {
        uint32 drawCalls = 0;
        uint32 meshCount = 0;
        uint32 droppedDraws = 0;
        uint32 droppedShadowDraws = 0;
        size_t droppedPointLights = 0;
    };

    class LUX_API Context {
    public:
        Context();
        explicit Context(GpuDevice* device);
        ~Context();
        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;
        Context(Context&& other) noexcept;
        Context& operator=(Context&& other) noexcept;

        void Init(GpuDevice* device = nullptr);
        void Shutdown();
        void DetachDevice(const GpuDevice* device);
        bool IsDeviceValid() const;

        void BeginScene(const PerspectiveCamera& camera, const SceneRenderView& view);
        [[deprecated("Use BeginScene(camera, SceneRenderView::Unlit(light))")]]
        void BeginScene(const PerspectiveCamera& camera, const DirectionalLight& light);
        [[deprecated("Use BeginScene(camera, SceneRenderView::Unlit(light, pointLights))")]]
        void BeginScene(const PerspectiveCamera& camera, const DirectionalLight& light,
                        std::span<const PointLight> pointLights);
        [[deprecated("Use BeginScene(camera, SceneRenderView) or Scene::MakeRenderView")]]
        void BeginScene(const PerspectiveCamera& camera, const Render3DSettings& settings,
                        float exposure, std::span<const PointLight> pointLights = {});
        [[deprecated("Use BeginScene(camera, SceneRenderView) or Scene::MakeRenderView")]]
        void BeginScene(const PerspectiveCamera& camera, const Render3DSettings& settings,
                        float exposure, std::span<const PointLight> pointLights,
                        std::optional<CoastalWaterFrame> coastalWater);
        void EndScene();
        bool DrawFogVolume(const LocalFogVolume& volume);
        void AbortScene();

        void DrawMesh(const Mat4& transform, const Material3D& material);
        void DrawMesh(const Mesh3D& mesh, const Mat4& transform, const Material3D& material);
        void DrawMesh(const Mesh3D& mesh, const Mat4& transform, const Material3D& material,
                      GpuTexture* texture);
        void DrawMeshWithTextures(const Mesh3D& mesh, const Mat4& transform,
                                  const Material3D& material, const MaterialTextures3D& textures);
        bool DrawMeshAsset(const std::string& path, const Mat4& transform,
                           const Material3D& material, int32 modelSubmesh = -1, int32 clip = -1,
                           double time = 0.0, uint64 instance = 0, const ModelPose* pose = nullptr,
                           uint64 poseRevision = 0, const Ref<const ModelPose>& poseOwner = {});
        void DrawMesh(std::span<const Vec3> positions, std::span<const uint32> indices,
                      const Mat4& transform, const Material3D& material);
        void DrawCube(const Vec3& position, const Vec3& scale, const Material3D& material);

        void ResetStats();
        Statistics GetStats() const;
        const std::string& GetLastAssetError() const;
        bool HasPendingMaterialTextures() const;
        bool IsEnvironmentReady() const;
        bool IsWaterReflectionReady() const;
        double GetEnvironmentPreparationMs() const;
        bool GetMeshBounds(const std::string& path, Vec3& minimum, Vec3& maximum) const;

    private:
        friend class Renderer3D;
        bool DrawMeshAssetImpl(const std::string& path, const Mat4& transform,
                               const Material3D& material, int32 modelSubmesh, int32 clip,
                               double time, uint64 instance, const ModelPose* pose,
                               uint64 poseRevision, const Ref<const ModelPose>& poseOwner,
                               const Ref<ModelAsset>* gltfModel = nullptr,
                               const std::string& gltfError = {});
        enum class TextureChannel { Red, Green, Blue };
        Ref<GpuTexture> ResolveTexture(const std::string& path, TextureSampling sampling,
                                       TextureColorSpace colorSpace, float alphaMaskCutoff = 0,
                                       const Ref<ModelAsset>& model = {},
                                       int32 modelTextureIndex = -1,
                                       TextureChannel channel = TextureChannel::Red);
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    class LUX_API ScopedContext {
    public:
        explicit ScopedContext(Context& context);
        ~ScopedContext();
        ScopedContext(const ScopedContext&) = delete;
        ScopedContext& operator=(const ScopedContext&) = delete;

    private:
        Context* previous_ = nullptr;
        Context* current_ = nullptr;
    };

    static void Init(GpuDevice* device = nullptr);
    static void Shutdown();
    static void DetachDevice(const GpuDevice* device);

    static void BeginScene(const PerspectiveCamera& camera, const SceneRenderView& view);
    [[deprecated("Use BeginScene(camera, SceneRenderView::Unlit(light))")]]
    static void BeginScene(const PerspectiveCamera& camera, const DirectionalLight& light);
    [[deprecated("Use BeginScene(camera, SceneRenderView::Unlit(light, pointLights))")]]
    static void BeginScene(const PerspectiveCamera& camera, const DirectionalLight& light,
                           std::span<const PointLight> pointLights);
    [[deprecated("Use BeginScene(camera, SceneRenderView) or Scene::MakeRenderView")]]
    static void BeginScene(const PerspectiveCamera& camera, const Render3DSettings& settings,
                           float exposure, std::span<const PointLight> pointLights = {});
    [[deprecated("Use BeginScene(camera, SceneRenderView) or Scene::MakeRenderView")]]
    static void BeginScene(const PerspectiveCamera& camera, const Render3DSettings& settings,
                           float exposure, std::span<const PointLight> pointLights,
                           std::optional<CoastalWaterFrame> coastalWater);
    static void EndScene();

    static void DrawMesh(const Mat4& transform, const Material3D& material);
    static void DrawMesh(const Mesh3D& mesh, const Mat4& transform, const Material3D& material);
    static void DrawMesh(const Mesh3D& mesh, const Mat4& transform, const Material3D& material,
                         GpuTexture* texture);
    static bool DrawMeshAsset(const std::string& path, const Mat4& transform,
                              const Material3D& material, int32 modelSubmesh = -1, int32 clip = -1,
                              double time = 0.0, uint64 instance = 0,
                              const ModelPose* pose = nullptr, uint64 poseRevision = 0,
                              const Ref<const ModelPose>& poseOwner = {});
    static bool DrawGltfSubmesh(const std::string& path, const Mat4& transform,
                                const Material3D& material, int32 modelSubmesh,
                                const Ref<ModelAsset>& model, const std::string& loadError);
    static void DrawGltfAsset(const std::string& path, const Mat4& transform,
                              const Material3D& material, int32 modelSubmesh,
                              const Ref<ModelAsset>& model, const std::string& loadError);
    static void DrawMesh(std::span<const Vec3> positions, std::span<const uint32> indices,
                         const Mat4& transform, const Material3D& material);
    static void DrawCube(const Vec3& position, const Vec3& scale, const Material3D& material);

    static void ResetStats();
    static Statistics GetStats();
    static const std::string& GetLastAssetError();

private:
    friend class Scene;
    static void PrepareMeshAssets(Ref<PreparedRenderAssets>& assets, const std::string& path,
                                  int32 submesh, const Material3D& material);
    static void UsePreparedAssets(const Ref<PreparedRenderAssets>& assets);
};

} // namespace LuxEngine
