#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <LuxEngine/Core/Math.hpp>
#include <LuxEngine/ECS/ScriptFields.hpp>
#include <LuxEngine/Renderer/RHI/Material3D.hpp>
#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace LuxEngine {
struct ModelPose;

struct TagComponent {
    std::string tag = "Entity";
};

struct TransformComponent {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 rotation{0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f, 1.0f, 1.0f};

    LUX_API Mat4 GetTransform() const;
};

struct HierarchyComponent {
    uint32 parent = 0;
    bool group = false;
};

enum class SceneReferenceMode { Nested, Inherited, Additive };

// The reference root owns its imported descendants. The baseline records the source at the
// previous refresh so the scene manager can retain authored overrides when the source changes.
struct SceneReferenceComponent {
    std::string path;
    SceneReferenceMode mode = SceneReferenceMode::Nested;
    std::string baseline;
    std::string suspended;
    std::vector<std::pair<uint32, uint32>> entityMap;
    Vec2 streamCenter{};
    double streamLoadRadius = 0;
    double streamUnloadRadius = 0;
    bool loaded = true;
    std::optional<double> streamCenterZ;
};

struct InstanceSourceComponent {
    uint32 instanceRoot = 0;
    uint32 sourceEntity = 0;
};

struct SpriteRendererComponent {
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    std::string texturePath{};
    uint32 frame = 0, columns = 1, rows = 1;
};

struct TilemapComponent {
    uint32 width = 32;
    uint32 height = 16;
    double tileSize = 1.0f;
    std::vector<uint8_t> tiles = std::vector<uint8_t>(width * height, 0);

    LUX_API uint8_t Get(uint32 x, uint32 y) const;

    LUX_API bool Set(uint32 x, uint32 y, uint8_t tile);

    LUX_API bool Resize(uint32 newWidth, uint32 newHeight);
};

struct MeshRendererComponent {
    Material3D material;
    std::string meshPath;
    int32 modelSubmesh = -1;
};

struct ModelAnimationComponent {
    std::string modelPath;
    uint32 nodeIndex = 0;
    int32 clip = -1;
    double time = 0.0;
    double speed = 1.0;
    bool playing = false;
    bool loop = true;
    bool applyNodeTransform = true;
    Ref<ModelPose> mixedPose;
    uint64 poseRevision = 0;
    uint32 poseOwner = 0;
    bool playbackStarted = false;
};

struct ScriptComponent {
    std::string typeName;
    bool enabled = true;
    ScriptFieldMap fields;
};

struct PointLightComponent {
    Vec3 color{1, 1, 1};
    float intensity = 1;
    float radius = 10;
    bool castsShadow = false;
    bool enabled = true;

    LUX_API bool IsValid() const;
    bool operator==(const PointLightComponent&) const = default;
};

struct CameraComponent {
    bool isPrimary = true;
    bool isPerspective = false;
    double fov = 45.0f;
    double orthoSize = 10.0f;
    double nearClip = .1f;
    double farClip = 1000000.0;
};

} // namespace LuxEngine
