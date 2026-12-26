#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>
#include <LuxEngine/Testing/SceneSaveFault.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

struct EphemeralCounter {
    int value;
};

template <> inline constexpr bool LuxEngine::RuntimeOnlyComponent<EphemeralCounter> = true;

namespace {
using namespace LuxEngine;
namespace fs = std::filesystem;

void Check(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

std::string Utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

struct Files {
    fs::path root = fs::temp_directory_path() /
                    ("lux-scene-manager-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    Files() {
        fs::create_directories(root / "Scenes");
    }

    ~Files() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

uint32 AddSprite(Scene& scene, const std::string& name, float x) {
    auto entity = scene.CreateEntity(name);
    entity.GetComponent<TransformComponent>().position.x = x;
    entity.AddComponent<SpriteRendererComponent>();
    return entity.GetId();
}

void Save(Scene& scene, const fs::path& file) {
    std::string error;
    Check(SceneManager::Save(scene, file, {}, error), "save source: " + error);
    scene.SetSourcePath(Utf8(file));
}

uint32 Mapped(Scene& scene, uint32 root, uint32 source) {
    for (const auto& [sourceId, local] :
         scene.GetComponent<SceneReferenceComponent>(root).entityMap)
        if (sourceId == source)
            return local;
    return 0;
}

std::string Snapshot(Scene& scene) {
    std::string text;
    Check(scene.SerializeToString(text), "snapshot serializes");
    return text;
}

void TestLoadingAndCache(const fs::path& directory) {
    Scene source;
    const auto id = AddSprite(source, "가나다", 2);
    const auto file = directory / "Scenes/base.lux";
    Save(source, file);
    SceneManager manager;
    std::string error;
    Check(manager.Preload(file, error), "preload succeeds: " + error);
    Check(manager.IsPreloaded(file), "preloaded scene is tracked");
    auto first = manager.Load(file), second = manager.Load(file);
    Check(first && second && first.scene != second.scene, "loads own separate mutable scenes");
    first.scene->GetComponent<TagComponent>(id).tag = "edited";
    Check(second.scene->GetComponent<TagComponent>(id).tag == "가나다",
          "editing one load cannot mutate preload cache or another instance");
    AddSprite(source, "new version", 3);
    Save(source, file);
    Check(!manager.IsPreloaded(file), "a changed dependency invalidates a preloaded snapshot");
    Check(manager.Load(file).scene->GetEntityCount() == 2,
          "a stale preload cannot hide newly authored entities");
    Check(manager.Unload(file) && !manager.IsPreloaded(file), "unload releases cached scene");
    auto future = manager.LoadAsync(file);
    Check(future.wait_for(std::chrono::seconds(10)) == std::future_status::ready,
          "async load completes");
    auto loaded = future.get();
    Check(loaded && loaded.scene->GetEntityCount() == 2, "async result contains a complete scene");
    std::future<SceneLoadResult> surviving;
    {
        SceneManager temporary;
        surviving = temporary.LoadAsync(file);
    }
    Check(surviving.get().scene != nullptr, "async job owns state after manager destruction");
    {
        struct RestoreDirectory {
            fs::path previous = fs::current_path();

            ~RestoreDirectory() {
                std::error_code error;
                fs::current_path(previous, error);
            }
        } restore;

        fs::current_path(directory);
        auto submitted = manager.LoadAsync("Scenes/base.lux");
        fs::current_path(directory / "Scenes");
        Check(submitted.get().scene != nullptr,
              "async relative paths remain anchored to the submission directory");
    }
    auto preload = manager.PreloadAsync(file);
    Check(static_cast<bool>(preload.get()) && manager.IsPreloaded(file),
          "asynchronous preload populates the same immutable cache");
    for (int iteration = 0; iteration < 12; ++iteration) {
        auto obsolete = manager.PreloadAsync(file);
        manager.ClearCache();
        Check(static_cast<bool>(obsolete.get()) && !manager.IsPreloaded(file),
              "a preload submitted before ClearCache cannot repopulate the cleared cache");
        obsolete = manager.PreloadAsync(file);
        manager.Unload(file);
        Check(static_cast<bool>(obsolete.get()) && !manager.IsPreloaded(file),
              "a preload submitted before Unload cannot resurrect that cached scene");
    }
    const auto origin = source.GetSourcePath(), state = Snapshot(source);
    fs::create_directories(directory / ".lux/autosave");
    Check(SceneManager::Save(source, directory / ".lux/autosave/base.lux", file, error) &&
              source.GetSourcePath() == origin && Snapshot(source) == state,
          "backup/autosave writes cannot change the live scene's path context or state");
    auto missing = manager.Load(directory / "missing.lux");
    Check(!missing && !missing.error.empty(), "missing file reports a useful failure");
    manager.ClearCache();
}

void TestInheritanceAndInstances(const fs::path& directory) {
    Scene source;
    const auto changed = AddSprite(source, "base", 1);
    const auto overridden = AddSprite(source, "custom", 2);
    const auto deleted = AddSprite(source, "deleted", 3);
    auto settings = source.GetSettings();
    settings.exposure = .7f;
    settings.render3D.mode = Render3DMode::Pbr;
    settings.render3D.sun.direction = {1, 1, 0};
    settings.render3D.environmentPath = "../Assets/old.hdr";
    Check(source.SetSettings(settings), "source settings are valid");
    const auto file = directory / "Scenes/inherited.lux";
    Save(source, file);
    SceneManager manager;
    Scene target;
    std::string error;
    const auto root = manager.AddSceneInstance(target, file, SceneReferenceMode::Inherited, error);
    Check(root != 0, "inherited scene instantiates: " + error);
    const auto changedLocal = Mapped(target, root, changed);
    const auto customLocal = Mapped(target, root, overridden);
    const auto deletedLocal = Mapped(target, root, deleted);
    Check(changedLocal && customLocal && deletedLocal, "all imported entities are mapped");
    target.GetComponent<TransformComponent>(customLocal).position.x = 42;
    auto localSettings = target.GetSettings();
    localSettings.render3D.sun.color.x = .4f;
    localSettings.render3D.sun.direction.x = 0;
    localSettings.render3D.shadows = false;
    localSettings.render3D.fog.densityVariation = .25f;
    Check(target.SetSettings(localSettings), "local rendering settings override configures");
    target.DestroyEntity(Entity(deletedLocal, &target));
    source.GetComponent<TransformComponent>(changed).position.x = 8;
    source.GetComponent<TransformComponent>(overridden).position.x = 9;
    const auto added = AddSprite(source, "new", 5);
    settings.exposure = 1.7f;
    settings.render3D.sun.color.x = .6f;
    settings.render3D.sun.color.y = .7f;
    settings.render3D.sun.direction.y = 0;
    settings.render3D.environmentIntensity = 2.5f;
    settings.render3D.environmentPath = "../Assets/new.hdr";
    settings.render3D.showSkybox = true;
    settings.render3D.screenSpaceAntialiasing = true;
    settings.render3D.temporalAntialiasing = true;
    settings.render3D.temporalSharpness = .75f;
    settings.render3D.temporalDebugView = TemporalDebugView::Velocity;
    settings.render3D.motionBlurShutter = .5f;
    settings.render3D.physicalCamera.motionBlur = true;
    settings.render3D.cascadedShadows = true;
    settings.render3D.rayTracing.waterReflections = true;
    settings.render3D.foliageInteractions[0] = {{2, 3}, 4, .5f};
    auto& fog = settings.render3D.fog;
    fog.densityVariation = .5f;
    fog.multipleScattering = .25f;
    fog.historyWeight = .75f;
    fog.volumes.push_back(
        {.center = {1, 2, 3}, .axisScale = {2, 1, 3}, .albedo = std::array{.25, .5, .75}});
    Check(source.SetSettings(settings), "updated settings are valid");
    Save(source, file);
    Check(manager.RefreshInstances(target, error), "inheritance refresh succeeds: " + error);
    Check(target.GetComponent<TransformComponent>(changedLocal).position.x == 8,
          "untouched base entities receive source edits");
    Check(target.GetComponent<TransformComponent>(customLocal).position.x == 42,
          "entity override survives a source change");
    Check(Mapped(target, root, deleted) == 0, "local deletions remain deleted");
    Check(Mapped(target, root, added) != 0, "new source entities appear");
    Check(target.GetSettings().exposure == 1.7f, "untouched inherited settings receive changes");
    const auto& render = target.GetSettings().render3D;
    Check(render.environmentIntensity == 2.5f && render.showSkybox &&
              fs::path(render.environmentPath).filename() == "new.hdr" &&
              render.sun.color.x == .4f && render.sun.color.y == .7f &&
              render.sun.direction.x == 0 && render.sun.direction.y == 1 && !render.shadows,
          "rendering settings inherit independently while local overrides survive");
    Check(render.screenSpaceAntialiasing && render.temporalAntialiasing &&
              render.rayTracing.waterReflections,
          "inherited antialiasing and water reflections follow source changes");
    Check(render.temporalSharpness == .75f &&
              render.temporalDebugView == TemporalDebugView::Velocity &&
              render.motionBlurShutter == .5f && render.physicalCamera.motionBlur &&
              render.cascadedShadows,
          "inherited temporal, motion blur, and shadow settings follow source changes");
    Check(render.foliageInteractions == settings.render3D.foliageInteractions &&
              render.fog.densityVariation == .25f && render.fog.multipleScattering == .25f &&
              render.fog.historyWeight == .75f && render.fog.volumes == fog.volumes,
          "inherited foliage and fog settings update while preserving a local fog override");
    auto overriddenSettings = target.GetSettings();
    overriddenSettings.exposure = .3f;
    overriddenSettings.render3D.screenSpaceAntialiasing = false;
    overriddenSettings.render3D.temporalAntialiasing = false;
    overriddenSettings.render3D.rayTracing.waterReflections = false;
    overriddenSettings.render3D.temporalSharpness = .875f;
    overriddenSettings.render3D.fog.volumes.front().axisScale.x = 4;
    Check(target.SetSettings(overriddenSettings), "local settings override configures");
    const auto savedTarget = directory / "Scenes/derived.lux";
    Save(target, savedTarget);
    Check(target.Deserialize(Utf8(savedTarget)), "saved inherited scene reloads");
    settings.exposure = 2.5f;
    settings.clearColor.x = .7f;
    settings.render3D.temporalSharpness = .5f;
    fog.volumes.front().axisScale.x = 3;
    fog.historyWeight = .5f;
    Check(source.SetSettings(settings), "source updates an independent settings field");
    Save(source, file);
    Check(manager.RefreshInstances(target, error) && target.GetSettings().exposure == .3f &&
              target.GetSettings().clearColor.x == .7f,
          "settings inherit field-by-field without overwriting local overrides");
    const auto& refreshedRender = target.GetSettings().render3D;
    Check(!refreshedRender.screenSpaceAntialiasing && !refreshedRender.temporalAntialiasing &&
              !refreshedRender.rayTracing.waterReflections,
          "local antialiasing and water reflection overrides survive save, reload, and refresh");
    Check(refreshedRender.temporalSharpness == .875f && refreshedRender.fog.historyWeight == .5f &&
              refreshedRender.fog.volumes.size() == 1 &&
              refreshedRender.fog.volumes.front().axisScale.x == 4,
          "local sharpness and fog volume overrides survive save, reload, and refresh");
    const auto group = target.CreateEntity("editor group").GetId();
    Check(target.SetParent(root, group, false), "an inherited root can be organized into a group");
    settings.clearColor.y = .6f;
    Check(source.SetSettings(settings), "grouped-base source setting updates");
    Save(source, file);
    Check(manager.RefreshInstances(target, error) && target.GetSettings().clearColor.y == .6f &&
              target.GetSettings().exposure == .3f,
          "organizing the inherited root into a group cannot disable settings inheritance");
    const auto nested = manager.AddSceneInstance(target, file, SceneReferenceMode::Nested, error);
    Check(nested && nested != root, "repeated instances have separate containers");
    Check(Mapped(target, nested, changed) != changedLocal, "instance entity IDs are independent");
    auto rootTransform = target.GetComponent<TransformComponent>(nested);
    rootTransform.position.x = 10;
    target.GetComponent<TransformComponent>(nested) = rootTransform;
    Check(target.GetWorldTransform(Mapped(target, nested, changed)).position.x == 18,
          "instance container transform affects its child scene");
    const auto before = Snapshot(target);
    fs::remove(file);
    Check(!manager.RefreshInstances(target, error) && Snapshot(target) == before,
          "missing dependency leaves the existing scene intact");
}

void TestInheritancePreservesDescendants(const fs::path& directory) {
    Scene source;
    const auto parent = AddSprite(source, "parent", 3);
    const auto middle = AddSprite(source, "middle", 5);
    const auto leaf = AddSprite(source, "leaf", 7);
    Check(source.SetParent(middle, parent, false) && source.SetParent(leaf, middle, false),
          "source hierarchy is valid");
    const auto path = directory / "Scenes/deleted-ancestors.lux";
    Save(source, path);
    SceneManager manager;
    Scene target;
    std::string error;
    const auto root = manager.AddSceneInstance(target, path, SceneReferenceMode::Inherited, error);
    Check(root != 0, error);
    const auto localParent = Mapped(target, root, parent);
    const auto localMiddle = Mapped(target, root, middle);
    const auto localLeaf = Mapped(target, root, leaf);
    Check(localParent && localMiddle && localLeaf, "source hierarchy is mapped");
    target.GetComponent<TransformComponent>(localLeaf).position.x = 42;
    const auto localOnly = AddSprite(target, "local child", 11);
    Check(target.SetParent(localOnly, localMiddle, false), "local child is attached");
    const auto leafX = target.GetWorldTransform(localLeaf).position.x;
    const auto localX = target.GetWorldTransform(localOnly).position.x;

    source.DestroyEntity(Entity(parent, &source));
    Save(source, path);
    Check(manager.RefreshInstance(target, root, error), error);
    Check(!target.IsAlive(localParent) && !target.IsAlive(localMiddle),
          "removed source ancestors disappear");
    Check(target.IsAlive(localLeaf) && target.GetParent(localLeaf) == root &&
              target.GetWorldTransform(localLeaf).position.x == leafX,
          "overridden descendants stay at their original world position");
    Check(target.IsAlive(localOnly) && target.GetParent(localOnly) == root &&
              target.GetWorldTransform(localOnly).position.x == localX,
          "locally added descendants survive with their original world position");
    Check(Mapped(target, root, leaf) == 0 &&
              !target.HasComponent<InstanceSourceComponent>(localLeaf),
          "preserved descendants of deleted source entities become local entities");
}

void TestInheritedSettingsConflict(const fs::path& directory) {
    Scene source;
    const auto actor = AddSprite(source, "source actor", 1);
    const auto file = directory / "Scenes/settings-conflict.lux";
    Save(source, file);
    SceneManager manager;
    Scene target;
    std::string error;
    const auto root = manager.AddSceneInstance(target, file, SceneReferenceMode::Inherited, error);
    Check(root != 0, "conflict fixture instantiates: " + error);
    const auto localId = Mapped(target, root, actor);
    Check(localId != 0, "conflict fixture maps the source entity");

    auto local = target.GetSettings();
    local.render3D.metering.minEV = 2;
    Check(target.SetSettings(local), "local exposure limits are valid");
    const auto before = Snapshot(target);
    const Entity handle(localId, &target);

    auto updated = source.GetSettings();
    updated.render3D.metering.maxEV = 1;
    updated.render3D.temporalSharpness = .75f;
    source.GetComponent<TransformComponent>(actor).position.x = 3;
    Check(source.SetSettings(updated), "updated source exposure limits are valid");
    Save(source, file);
    Check(!manager.RefreshInstances(target, error) &&
              error.find(Utf8(file.filename())) != std::string::npos &&
              Snapshot(target) == before && handle &&
              handle.GetComponent<TransformComponent>().position.x == 1,
          "incompatible exposure limits preserve the live scene and entity handles");

    updated.render3D.metering.maxEV = 3;
    Check(source.SetSettings(updated), "repaired source exposure limits are valid");
    Save(source, file);
    Check(manager.RefreshInstances(target, error) && error.empty(),
          "repaired source can be retried");
    const auto& render = target.GetSettings().render3D;
    Check(render.metering.minEV == 2 && render.metering.maxEV == 3 &&
              render.temporalSharpness == .75f &&
              target.GetComponent<TransformComponent>(localId).position.x == 3,
          "retry merges source changes and retains the local exposure override");
}

void TestRefreshAfterExternalReplacement(const fs::path& directory) {
    Scene source;
    const auto actor = AddSprite(source, "older", 1);
    const auto file = directory / "Scenes/replaced.lux";
    Save(source, file);
    const auto originalSize = fs::file_size(file);
    const auto originalTime = fs::last_write_time(file);
    SceneManager manager;
    Scene target;
    std::string error;
    const auto root = manager.AddSceneInstance(target, file, SceneReferenceMode::Inherited, error);
    Check(root != 0, "replacement fixture instantiates: " + error);
    const auto localId = Mapped(target, root, actor);
    Check(localId != 0, "replacement fixture maps the source entity");

    const auto replaceWithoutStampChange = [&](const char* tag) {
        source.GetComponent<TagComponent>(actor).tag = tag;
        Save(source, file);
        fs::last_write_time(file, originalTime);
        Check(fs::file_size(file) == originalSize && fs::last_write_time(file) == originalTime,
              "external replacement keeps both cached file stamps");
    };
    replaceWithoutStampChange("newer");
    Check(manager.RefreshInstances(target, error) &&
              target.GetComponent<TagComponent>(localId).tag == "newer",
          "explicit refresh-all reads files even if their stamps are unchanged");
    replaceWithoutStampChange("third");
    Check(manager.RefreshInstance(target, root, error) &&
              target.GetComponent<TagComponent>(localId).tag == "third",
          "explicit single refresh reads files even if their stamps are unchanged");
    replaceWithoutStampChange("final");
    target.GetComponent<TagComponent>(localId).tag = "local";
    Check(manager.RevertInstance(target, root, error) &&
              target.GetComponent<TagComponent>(localId).tag == "final",
          "reverting local edits reads the current source with unchanged stamps");
}

void TestNestedAndPortablePaths(const fs::path& directory) {
    SceneManager manager;
    std::string error;
    Scene leaf;
    const auto sprite = AddSprite(leaf, "leaf", 3);
    const auto leafPath = directory / "Scenes/leaf.lux";
    Save(leaf, leafPath);
    Scene middle;
    const auto inner =
        manager.AddSceneInstance(middle, leafPath, SceneReferenceMode::Nested, error);
    Check(inner != 0, "inner scene instantiates");
    const auto middlePath = directory / "Scenes/middle.lux";
    Save(middle, middlePath);
    Scene top;
    const auto outer = manager.AddSceneInstance(top, middlePath, SceneReferenceMode::Nested, error);
    Check(outer != 0 && top.GetEntityCount() == 3, "nested references compose recursively");
    const auto topPath = directory / "Scenes/top.lux";
    Save(top, topPath);
    leaf.GetComponent<TransformComponent>(sprite).position.x = 7;
    Save(leaf, leafPath);
    auto loaded = manager.Load(topPath);
    Check(loaded && loaded.scene->GetEntityCount() == 3, "nested file loads fully");
    bool receivedChange = false;
    for (auto entity : loaded.scene->GetEntities())
        if (const auto* tag = entity.TryGetComponent<TagComponent>(); tag && tag->tag == "leaf")
            receivedChange = entity.GetComponent<TransformComponent>().position.x == 7;
    Check(receivedChange, "nested dependency changes propagate through the outer scene");
    const auto relocated = directory / "relocated";
    fs::create_directories(relocated);
    fs::copy(directory / "Scenes", relocated / "Scenes", fs::copy_options::recursive);
    fs::remove_all(directory / "Scenes");
    loaded = manager.Load(relocated / "Scenes/top.lux");
    Check(loaded && loaded.scene->GetEntityCount() == 3,
          "a copied project resolves relative references in its new location");
    Scene savedAs;
    const auto reference = manager.AddSceneInstance(savedAs, relocated / "Scenes/leaf.lux",
                                                    SceneReferenceMode::Nested, error);
    Check(reference != 0, "Save As fixture instantiates");
    fs::create_directories(relocated / "Other");
    const auto other = relocated / "Other/copy.lux";
    Save(savedAs, other);
    Check(manager.Load(other).scene != nullptr, "Save As preserves source reference meaning");
    const auto original = Snapshot(savedAs);
    Check(!manager.AddSceneInstance(savedAs, other, SceneReferenceMode::Nested, error) &&
              Snapshot(savedAs) == original,
          "a direct or indirect reference cycle is rejected without mutation");
}

void TestStreamingAndUnload(const fs::path& directory) {
    Scene source;
    const auto sourceEntity = AddSprite(source, "streamed", 2);
    const auto file = directory / "Scenes/region.lux";
    Save(source, file);
    SceneManager manager;
    Scene scene;
    std::string error;
    const auto root = manager.AddSceneInstance(scene, file, SceneReferenceMode::Additive, error);
    Check(root != 0, "additive scene loads: " + error);
    const auto child = Mapped(scene, root, sourceEntity);
    scene.GetComponent<TransformComponent>(child).position.x = 17;
    Check(manager.ConfigureStreaming(scene, root, {0, 0}, 5, 8, error),
          "streaming region configures");
    bool changed = false;
    Check(manager.UpdateStreaming(scene, {20, 0}, error, &changed) && changed,
          "leaving unload radius releases scene entities");
    Check(scene.GetEntityCount() == 1 &&
              !scene.GetComponent<SceneReferenceComponent>(root).loaded &&
              !scene.GetComponent<SceneReferenceComponent>(root).suspended.empty(),
          "unload retains a small root and a recoverable authored state");
    const auto saved = directory / "Scenes/streamed.lux";
    Save(scene, saved);
    auto loaded = manager.Load(saved);
    Check(loaded && loaded.scene->GetEntityCount() == 1,
          "an unloaded region remains unloaded when its owning file opens");
    auto& restored = *loaded.scene;
    auto unchanged = Entity(root, &restored);
    Check(manager.UpdateStreaming(restored, {6, 0}, error, &changed) && !changed && unchanged,
          "unchanged streaming ticks keep the live scene and entity handles intact");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        Check(manager.UpdateStreaming(restored, {0, 0}, error, &changed),
              "entering region schedules/finishes its async load: " + error);
        if (restored.GetComponent<SceneReferenceComponent>(root).loaded)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    Check(restored.GetComponent<SceneReferenceComponent>(root).loaded,
          "streaming async load completes within a bounded deadline");
    Check(restored.GetEntityCount() == 2 &&
              restored.GetComponent<TransformComponent>(Mapped(restored, root, sourceEntity))
                      .position.x == 17,
          "reload restores the local instance override");
    unchanged = Entity(root, &restored);
    Check(manager.UpdateStreaming(restored, {6, 0}, error, &changed) && !changed && unchanged,
          "hysteresis retains a loaded region outside its load radius");
    const auto before = Snapshot(restored);
    Check(!manager.ConfigureStreaming(restored, root, {0, 0}, 9, 4, error) &&
              Snapshot(restored) == before,
          "invalid streaming configuration leaves the scene unchanged");
    Check(manager.UnloadInstance(restored, root, error) && restored.GetEntityCount() == 1,
          "additive instance can be unloaded explicitly");
    Check(manager.UpdateStreaming(restored, {0, 0}, error, &changed), "pending load can start");
    restored.DestroyEntity(Entity(root, &restored));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Check(manager.UpdateStreaming(restored, {0, 0}, error, &changed) && !changed &&
              restored.GetEntityCount() == 0,
          "a completed stale load cannot resurrect a deleted scene root");
}

void TestSpatialStreaming(const fs::path& directory) {
    Scene source;
    AddSprite(source, "spatial", 1);
    const auto path = directory / "Scenes/spatial-stream.lux";
    Save(source, path);
    Scene scene;
    SceneManager manager;
    std::string error;
    const auto root = manager.AddSceneInstance(scene, path, SceneReferenceMode::Nested, error);
    Check(root && manager.ConfigureStreaming3D(scene, root, {0, 0, 32}, 5, 8, error), error);
    Scene restored;
    Check(restored.DeserializeFromString(Snapshot(scene)) &&
              restored.GetComponent<SceneReferenceComponent>(root).streamCenterZ == 32,
          "3D streaming center survives scene save and load");
    const auto loaded = [&] { return restored.GetComponent<SceneReferenceComponent>(root).loaded; };
    bool changed = false;
    Check(manager.UpdateStreaming3D(restored, {0, 0, 60}, error, &changed) && changed && !loaded(),
          "Z-only travel unloads a 3D region");
    Check(manager.UpdateStreaming(restored, {0, 0}, error, &changed) && !changed && !loaded(),
          "A legacy XY observer does not activate a spatial region");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!loaded() && std::chrono::steady_clock::now() < deadline) {
        Check(manager.UpdateStreaming3D(restored, {0, 0, 39}, error, &changed, {0, 0, -4}), error);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(loaded(), "Movement prediction loads the approaching region inside its outer radius");
    Check(manager.UpdateStreaming3D(restored, {0, 0, 37}, error, &changed, {0, 0, 200}) &&
              !changed && loaded(),
          "Prediction cannot evict a region that is still in range");
}

void TestStreamingWorkBudget(const fs::path& directory) {
    Scene source;
    const auto sourceId = AddSprite(source, "streamed", 1);
    const auto path = directory / "Scenes/stream-budget.lux";
    Save(source, path);
    SceneManager manager;
    Scene target;
    std::string error;
    std::vector<uint32> roots;
    const auto persistent = target.CreateEntity("Persistent").GetId();
    for (int i = 0; i < 6; ++i) {
        const auto root = manager.AddSceneInstance(target, path, SceneReferenceMode::Nested, error);
        Check(root && manager.ConfigureStreaming(target, root, {0, 0}, 4, 8, error), error);
        roots.push_back(root);
    }
    auto loaded = [&] {
        return std::ranges::count_if(roots, [&](uint32 root) {
            return target.GetComponent<SceneReferenceComponent>(root).loaded;
        });
    };
    bool changed = false;
    Check(manager.UpdateStreaming(target, {20, 0}, error, &changed) && changed && loaded() == 2 &&
              manager.GetStreamingStats().unloadedRegions == 4,
          "a streaming update applies no more than four small regions");
    Check(manager.UpdateStreaming(target, {20, 0}, error, &changed) && changed && loaded() == 0 &&
              manager.GetStreamingStats().unloadedRegions == 2,
          "remaining unload regions apply on a later update");
    source.GetComponent<TagComponent>(sourceId).tag = "updated while regions were unloaded";
    Save(source, path);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (loaded() != 6 && std::chrono::steady_clock::now() < deadline) {
        Check(manager.UpdateStreaming(target, {0, 0}, error, &changed) &&
                  manager.GetStreamingStats().loadedRegions <= 4,
              error);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(loaded() == 6 && target.IsAlive(persistent),
          "deferred loads eventually restore every region");
    for (const auto root : roots)
        Check(target.GetComponent<TagComponent>(Mapped(target, root, sourceId)).tag ==
                  "updated while regions were unloaded",
              "streaming reloads changed source data instead of restoring a stale snapshot");
    Check(manager.UpdateStreaming(target, {0, 0}, error, &changed) && !changed &&
              manager.GetStreamingStats().applyTimeMs == 0,
          "no-op streaming updates reset the last apply statistics");
}

void TestNestedStreaming(const fs::path& directory) {
    SceneManager manager;
    std::string error;
    Scene leaf;
    const auto sourceEntity = AddSprite(leaf, "nested streamed", 4);
    const auto leafPath = directory / "Scenes/stream-leaf.lux";
    Save(leaf, leafPath);
    Scene middle;
    const auto inner =
        manager.AddSceneInstance(middle, leafPath, SceneReferenceMode::Nested, error);
    Check(inner != 0, "nested streaming source instantiates");
    Check(manager.ConfigureStreaming(middle, inner, {0, 0}, 5, 8, error),
          "nested streaming configures");
    const auto sibling = AddSprite(middle, "sibling", 9);
    const auto middlePath = directory / "Scenes/stream-middle.lux";
    Save(middle, middlePath);
    Scene target;
    const auto outer =
        manager.AddSceneInstance(target, middlePath, SceneReferenceMode::Nested, error);
    Check(outer != 0, "outer streamed scene instantiates");
    const auto localInner = Mapped(target, outer, inner);
    const auto localSibling = Mapped(target, outer, sibling);
    const auto siblingHandle = Entity(localSibling, &target);
    const auto localLeaf = Mapped(target, localInner, sourceEntity);
    Check(localInner && localLeaf, "inner and outer provenance mappings coexist");
    target.GetComponent<TransformComponent>(localLeaf).position.x = 21;
    target.AddComponent<ScriptComponent>(localSibling, "Fixture.Sibling", true).fields["Link"] =
        ScriptEntityReference{localLeaf};
    target.AddComponent<ScriptComponent>(localLeaf, "Fixture.Leaf", true).fields["Link"] =
        ScriptEntityReference{localSibling};
    bool changed = false;
    Check(manager.UpdateStreaming(target, {20, 0}, error, &changed) && changed,
          "nested region unloads");
    Check(target.GetEntityCount() == 3 && siblingHandle.IsValid() &&
              Mapped(target, outer, sibling) == localSibling,
          "nested unload preserves the outer reference's sibling mapping and handle");
    Check(manager.RefreshInstances(target, error),
          "outer refresh can run while an inner region is unloaded");
    Check(!target.GetComponent<SceneReferenceComponent>(localInner).loaded &&
              !target.GetComponent<SceneReferenceComponent>(localInner).suspended.empty(),
          "outer refresh retains the inner region's unloaded state and suspended overrides");
    const auto nestedFile = directory / "Scenes/nested-streamed.lux";
    Save(target, nestedFile);
    auto reopened = manager.Load(nestedFile);
    Check(reopened && !reopened.scene->GetComponent<SceneReferenceComponent>(localInner).loaded &&
              reopened.scene->GetEntityCount() == 3,
          "opening a nested scene cannot silently discard an unloaded region's state");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        Check(manager.UpdateStreaming(target, {0, 0}, error, &changed),
              "nested region resumes asynchronously: " + error);
        if (target.GetComponent<SceneReferenceComponent>(localInner).loaded)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    Check(target.GetComponent<SceneReferenceComponent>(localInner).loaded &&
              target.GetComponent<TransformComponent>(Mapped(target, localInner, sourceEntity))
                      .position.x == 21,
          "nested unload/reload preserves source mappings and overrides");
    const auto restoredLeaf = Mapped(target, localInner, sourceEntity);
    const auto resolve = [&](uint32 id) {
        const auto& link = target.GetComponent<ScriptComponent>(id).fields.at("Link");
        return target.ResolveScriptEntityReference(std::get<ScriptEntityReference>(link));
    };
    Check(resolve(localSibling) == restoredLeaf && resolve(restoredLeaf) == localSibling,
          "nested streaming reconnects the sibling and streamed references");
    Check(manager.RefreshInstances(target, error),
          "outer refresh remains valid after nested reload: " + error);
    Check(target.GetEntityCount() == 4, "outer refresh does not duplicate reloaded inner entities");
}

void TestStreamingScriptReferences(const fs::path& directory) {
    Scene region;
    const auto source = region.CreateEntity("Referenced actor").GetId();
    region.AddComponent<ScriptComponent>(source, "Fixture.Region", true);
    const auto regionPath = directory / "Scenes/script-links-region.lux";
    Save(region, regionPath);

    Scene world;
    const auto actor = world.CreateEntity("Persistent actor").GetId();
    SceneManager manager;
    std::string error;
    const auto first =
        manager.AddSceneInstance(world, regionPath, SceneReferenceMode::Additive, error);
    const auto second =
        manager.AddSceneInstance(world, regionPath, SceneReferenceMode::Additive, error);
    Check(first && second, error);
    const auto firstId = Mapped(world, first, source);
    const auto secondId = Mapped(world, second, source);
    auto& links = world.AddComponent<ScriptComponent>(actor, "Fixture.Actor", true).fields;
    links = {{"First", ScriptEntityReference{firstId}},
             {"Second", ScriptEntityReference{secondId}}};
    for (const auto id : {firstId, secondId})
        world.GetComponent<ScriptComponent>(id).fields["Outside"] = ScriptEntityReference{actor};
    world.GetComponent<ScriptComponent>(firstId).fields["Peer"] = ScriptEntityReference{secondId};
    world.GetComponent<ScriptComponent>(secondId).fields["Peer"] = ScriptEntityReference{firstId};
    for (const auto root : {first, second})
        Check(manager.ConfigureStreaming(world, root, {0, 0}, 4, 8, error), error);

    bool changed = false;
    Check(manager.UpdateStreaming(world, {20, 0}, error, &changed) && changed, error);
    const auto saved = directory / "Scenes/script-links-world.lux";
    Save(world, saved);
    auto reopened = manager.Load(saved);
    Check(bool(reopened), reopened.error);
    auto& scene = *reopened.scene;
    const auto resolve = [&](uint32 owner, const char* name) {
        const auto& value = scene.GetComponent<ScriptComponent>(owner).fields.at(name);
        return scene.ResolveScriptEntityReference(std::get<ScriptEntityReference>(value));
    };
    Check(!resolve(actor, "First") && !resolve(actor, "Second"),
          "references to unloaded entities stay unresolved");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        Check(manager.UpdateStreaming(scene, {0, 0}, error, &changed), error);
        if (scene.GetComponent<SceneReferenceComponent>(first).loaded &&
            scene.GetComponent<SceneReferenceComponent>(second).loaded)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);

    const auto loadedFirst = Mapped(scene, first, source);
    const auto loadedSecond = Mapped(scene, second, source);
    Check(loadedFirst && loadedSecond && loadedFirst != loadedSecond &&
              resolve(actor, "First") == loadedFirst && resolve(actor, "Second") == loadedSecond,
          "references distinguish duplicate instances after save and streaming");
    Check(resolve(loadedFirst, "Outside") == actor && resolve(loadedSecond, "Outside") == actor,
          "streamed references restore links to the persistent scene");
    Check(resolve(loadedFirst, "Peer") == loadedSecond &&
              resolve(loadedSecond, "Peer") == loadedFirst,
          "references between independently streamed regions follow the restored entities");
}

void TestStreamingFailurePreservesScene(const fs::path& directory) {
    Scene source;
    const auto sourceId = source.CreateEntity("Region child").GetId();
    const auto path = directory / "Scenes/stream-failure.lux";
    Save(source, path);
    Scene world;
    SceneManager manager;
    std::string error;
    const auto root = manager.AddSceneInstance(world, path, SceneReferenceMode::Nested, error);
    Check(root && manager.ConfigureStreaming(world, root, {0, 0}, 4, 8, error) &&
              manager.UnloadInstance(world, root, error),
          error);
    auto& reference = world.GetComponent<SceneReferenceComponent>(root);
    const auto validSnapshot = reference.suspended;
    reference.suspended = "{";
    auto observer = world.CreateEntity("Outside observer");
    auto& field = observer.AddComponent<ScriptComponent>("Fixture.Observer", true).fields["Link"];
    field = ScriptEntityReference{root};
    const auto before = Snapshot(world);

    bool changed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (manager.UpdateStreaming(world, {0, 0}, error, &changed) &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    Check(!error.empty() && !changed && Snapshot(world) == before,
          "a failed streaming restore preserves the serialized scene and reference identities");

    reference.suspended = validSnapshot;
    Check(manager.UpdateStreaming(world, {20, 0}, error, &changed) && !changed, error);
    const auto retryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        Check(manager.UpdateStreaming(world, {0, 0}, error, &changed), error);
        if (changed)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < retryDeadline);
    const auto link = std::get<ScriptEntityReference>(field);
    Check(changed && Mapped(world, root, sourceId) && link.identity &&
              world.ResolveScriptEntityReference(link) == root,
          "the successful retry publishes the outside reference to the preserved region root");
}

void TestUnsupportedStreamedComponents(const fs::path& directory) {
    struct ExtensionState {
        int value;
    };

    Scene source;
    const auto sourceId = source.CreateEntity("Region child").GetId();
    const auto path = directory / "Scenes/stream-extension.lux";
    Save(source, path);
    Scene world;
    SceneManager manager;
    std::string error;
    const auto blocked = manager.AddSceneInstance(world, path, SceneReferenceMode::Nested, error);
    Check(blocked != 0, error);
    const auto healthy = manager.AddSceneInstance(world, path, SceneReferenceMode::Nested, error);
    Check(healthy != 0, error);
    const auto blockedChild = Mapped(world, blocked, sourceId);
    const auto healthyChild = Mapped(world, healthy, sourceId);
    world.AddComponent<ExtensionState>(blockedChild, ExtensionState{73});
    auto& blockedLink =
        world.AddComponent<ScriptComponent>(blockedChild, "Fixture.Blocked", true).fields["Peer"];
    blockedLink = ScriptEntityReference{healthyChild};
    world.AddComponent<ScriptComponent>(healthyChild, "Fixture.Healthy", true).fields["Peer"] =
        ScriptEntityReference{blockedChild};
    const auto outside = world.CreateEntity("Outside custom state").GetId();
    world.AddComponent<ExtensionState>(outside, ExtensionState{19});
    for (const auto root : {blocked, healthy})
        Check(manager.ConfigureStreaming(world, root, {0, 0}, 4, 8, error), error);

    Check(!manager.UnloadInstance(world, blocked, error) && !error.empty() &&
              world.IsAlive(blockedChild) &&
              world.GetComponent<ExtensionState>(blockedChild).value == 73 &&
              std::get<ScriptEntityReference>(blockedLink) == ScriptEntityReference{healthyChild},
          "a manual unload rejects removal of an entity with unsupported components");
    bool changed = false;
    Check(!manager.UpdateStreaming(world, {20, 0}, error, &changed) && !error.empty() && changed &&
              world.GetComponent<SceneReferenceComponent>(blocked).loaded &&
              !world.GetComponent<SceneReferenceComponent>(healthy).loaded &&
              !world.IsAlive(healthyChild) &&
              world.GetComponent<ExtensionState>(blockedChild).value == 73 &&
              world.GetComponent<ExtensionState>(outside).value == 19,
          "an unsupported component blocks only its own region and leaves the other state intact");
    Check(std::get<ScriptEntityReference>(blockedLink).identity &&
              !world.ResolveScriptEntityReference(std::get<ScriptEntityReference>(blockedLink)),
          "only the successful unload stabilizes the link to its unloaded child");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        Check(manager.UpdateStreaming(world, {0, 0}, error, &changed), error);
        if (changed)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < deadline);
    const auto restored = Mapped(world, healthy, sourceId);
    Check(changed && restored &&
              world.ResolveScriptEntityReference(std::get<ScriptEntityReference>(blockedLink)) ==
                  restored &&
              world.ResolveScriptEntityReference(std::get<ScriptEntityReference>(
                  world.GetComponent<ScriptComponent>(restored).fields.at("Peer"))) == blockedChild,
          "cross-region links survive partial failure, unload and restore");
}

void TestCopyUnloadedNestedInstances(const fs::path& directory) {
    SceneManager manager;
    std::string error;
    Scene leaf;
    const auto actor = AddSprite(leaf, "streamed actor", 4);
    const auto leafPath = directory / "Scenes/copy-leaf.lux";
    Save(leaf, leafPath);

    Scene middle;
    const auto sibling = middle.CreateEntity("sibling").GetId();
    const auto inner =
        manager.AddSceneInstance(middle, leafPath, SceneReferenceMode::Nested, error);
    Check(inner && manager.ConfigureStreaming(middle, inner, {0, 0}, 4, 8, error), error);
    const auto original = Mapped(middle, inner, actor);
    middle.GetComponent<TransformComponent>(original).position.x = 21;
    middle.AddComponent<ScriptComponent>(original, "Fixture.Actor", true).fields["Link"] =
        ScriptEntityReference{sibling};
    middle.AddComponent<ScriptComponent>(sibling, "Fixture.Sibling", true).fields["Link"] =
        ScriptEntityReference{original};
    Check(manager.UnloadInstance(middle, inner, error), error);
    const auto middlePath = directory / "Scenes/copy-middle.lux";
    Save(middle, middlePath);
    auto reopenedMiddle = manager.Load(middlePath);
    Check(bool(reopenedMiddle), reopenedMiddle.error);
    const auto unrelated = reopenedMiddle.scene->CreateEntity("unrelated").GetId();
    Check(unrelated != original, "reopening leaves suspended entity IDs reserved");
    Save(*reopenedMiddle.scene, middlePath);

    Scene world;
    for (int i = 0; i < 20; ++i)
        world.CreateEntity("background");
    const auto first =
        manager.AddSceneInstance(world, middlePath, SceneReferenceMode::Nested, error);
    Check(first != 0, error);
    const auto second =
        manager.AddSceneInstance(world, middlePath, SceneReferenceMode::Nested, error);
    Check(second != 0, error);
    const auto firstInner = Mapped(world, first, inner);
    const auto secondInner = Mapped(world, second, inner);
    Check(firstInner != inner && secondInner != inner && firstInner != secondInner,
          "both saved roots are relocated");
    Check(manager.ConfigureStreaming(world, first, {0, 0}, 4, 8, error) &&
              manager.UnloadInstance(world, first, error),
          error);
    const auto worldPath = directory / "Scenes/copy-world.lux";
    Save(world, worldPath);
    auto reopened = manager.Load(worldPath);
    Check(bool(reopened), reopened.error);
    auto& scene = *reopened.scene;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        Check(manager.UpdateStreaming(scene, {0, 0}, error), error);
        const auto restoredInner = Mapped(scene, first, inner);
        if (restoredInner && Mapped(scene, restoredInner, actor) &&
            Mapped(scene, secondInner, actor))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);

    const auto resolve = [&](uint32 id) {
        const auto& field = scene.GetComponent<ScriptComponent>(id).fields.at("Link");
        return scene.ResolveScriptEntityReference(std::get<ScriptEntityReference>(field));
    };
    const auto verify = [&](uint32 outer, const char* operation) {
        const auto localInner = Mapped(scene, outer, inner);
        const auto localSibling = Mapped(scene, outer, sibling);
        Check(localInner && localSibling, "restored outer scene retains its live mappings");
        const auto localActor = Mapped(scene, localInner, actor);
        Check(localActor && Mapped(scene, outer, original) == localActor &&
                  scene.GetParent(localActor) == localInner,
              "restored actor belongs to the inner hierarchy and both instance maps");
        Check(scene.GetComponent<TransformComponent>(localActor).position.x == 21,
              "relocated actor restores its transform override");
        const auto actorLink = resolve(localActor);
        const auto siblingLink = resolve(localSibling);
        Check(actorLink == localSibling && siblingLink == localActor,
              std::string(operation) + " in instance " + std::to_string(outer) +
                  ": relocated actor " + std::to_string(localActor) + " links to " +
                  std::to_string(actorLink) + ", sibling " + std::to_string(localSibling) +
                  " links to " + std::to_string(siblingLink));
        return localActor;
    };
    Check(verify(first, "streaming") != verify(second, "streaming"),
          "duplicate copies restore distinct actors");
    Check(manager.RefreshInstances(scene, error), error);
    const auto firstActor = verify(first, "refresh");
    const auto secondActor = verify(second, "refresh");
    Check(firstActor != secondActor && scene.GetEntityCount() == 30,
          "refresh keeps both regions and does not duplicate restored actors");
}

void TestImportedSuspendedRegion(const fs::path& directory) {
    SceneManager manager;
    std::string error;
    Scene source;
    const auto actor = AddSprite(source, "imported actor", 4);
    const auto path = directory / "Scenes/imported-region.lux";
    Save(source, path);

    Scene origin;
    const auto sibling = origin.CreateEntity("sibling").GetId();
    const auto region = manager.AddSceneInstance(origin, path, SceneReferenceMode::Nested, error);
    Check(region != 0, error);
    const auto authoredActor = Mapped(origin, region, actor);
    origin.GetComponent<TransformComponent>(authoredActor).position.x = 21;
    origin.AddComponent<ScriptComponent>(sibling, "Fixture.Sibling", true).fields["Actor"] =
        ScriptEntityReference{authoredActor};
    origin.AddComponent<ScriptComponent>(authoredActor, "Fixture.Actor", true).fields["Sibling"] =
        ScriptEntityReference{sibling};
    Check(manager.ConfigureStreaming(origin, region, {0, 0}, 4, 8, error) &&
              manager.UnloadInstance(origin, region, error),
          error);

    Scene destination;
    auto scale = destination.CreateEntity("Scale");
    scale.GetComponent<TransformComponent>().scale = {2, 1, 1};
    auto rotate = destination.CreateEntity("Rotation");
    rotate.GetComponent<TransformComponent>().rotation.z = .65;
    Check(destination.SetParent(rotate.GetId(), scale.GetId(), false), "parent rotation");
    const auto first = destination.ImportEntities(origin, {}, rotate.GetId());
    const auto second = destination.ImportEntities(origin, {});
    Check(first.contains(region) && second.contains(region), "copy both dormant instances");
    const auto before = Snapshot(destination);
    auto& originReference = origin.GetComponent<SceneReferenceComponent>(region);
    const auto suspended = originReference.suspended;
    originReference.suspended = "{";
    Check(destination.ImportEntities(origin, {}).empty() && Snapshot(destination) == before,
          "a corrupt snapshot leaves the destination unchanged");
    originReference.suspended = suspended;
    const auto bad = manager.AddSceneInstance(destination, path, SceneReferenceMode::Nested, error);
    Check(bad && manager.ConfigureStreaming(destination, bad, {0, 0}, 4, 8, error) &&
              manager.UnloadInstance(destination, bad, error),
          error);
    auto& broken = destination.GetComponent<SceneReferenceComponent>(bad);
    broken.suspended = origin.GetComponent<SceneReferenceComponent>(region).suspended;

    bool sawFailure = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        sawFailure |= !manager.UpdateStreaming(destination, {0, 0}, error);
        if (sawFailure && Mapped(destination, first.at(region), actor) &&
            Mapped(destination, second.at(region), actor))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < deadline);
    Check(sawFailure && !destination.GetComponent<SceneReferenceComponent>(bad).loaded,
          "the broken region remains unloaded and reports failure");

    const auto resolve = [&](uint32 owner, const char* field) {
        const auto& value = destination.GetComponent<ScriptComponent>(owner).fields.at(field);
        return destination.ResolveScriptEntityReference(std::get<ScriptEntityReference>(value));
    };
    for (const auto* copy : {&first, &second}) {
        const auto localActor = Mapped(destination, copy->at(region), actor);
        Check(localActor && destination.GetParent(localActor) == copy->at(region) &&
                  destination.GetComponent<TransformComponent>(localActor).position.x == 21 &&
                  resolve(localActor, "Sibling") == copy->at(sibling) &&
                  resolve(copy->at(sibling), "Actor") == localActor,
              "healthy regions preserve their local pose and independent script links");
    }

    const auto underShear = first.at(region);
    Check(manager.UnloadInstance(destination, underShear, error) &&
              manager.RefreshInstance(destination, underShear, error),
          "restoring under an unchanged sheared parent preserves local transforms: " + error);
    Check(destination.GetParent(underShear) == rotate.GetId(), "restore keeps the live parent");

    destination.GetComponent<SceneReferenceComponent>(bad).path.clear();
    Check(manager.UnloadInstance(destination, underShear, error), error);
    const auto invalidPathDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool progressedWithPathError = false;
    do {
        bool changed = false;
        Check(!manager.UpdateStreaming(destination, {0, 0}, error, &changed) && !error.empty(),
              "invalid reference paths are reported");
        progressedWithPathError |= changed && Mapped(destination, underShear, actor) != 0;
        if (progressedWithPathError)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < invalidPathDeadline);
    Check(progressedWithPathError, "invalid paths cannot block a healthy region in the same tick");
}

void TestCompositionKeepsRuntimeComponents(const fs::path& folder) {
    Scene local, remote;
    const auto id = local.CreateEntity("local").GetId();
    local.AddComponent<EphemeralCounter>(id, 42);
    const auto file = folder / "ephemeral.lux";
    remote.CreateEntity("remote");
    Save(remote, file);
    SceneManager manager;
    std::string error;
    const auto root = manager.AddSceneInstance(local, file, SceneReferenceMode::Nested, error);
    Check(root && local.HasComponent<EphemeralCounter>(id) &&
              local.GetComponent<EphemeralCounter>(id).value == 42,
          "adding an instance must retain runtime data on surviving entities");
    Check(manager.RefreshInstance(local, root, error) &&
              local.GetComponent<EphemeralCounter>(id).value == 42,
          "refresh must retain runtime data on surviving entities");

    struct MissingCodec {};

    local.AddComponent<MissingCodec>(id);
    Check(!SceneManager::Save(local, folder / "blocked.lux", {}, error) &&
              error.find("MissingCodec") != std::string::npos &&
              error.find("#" + std::to_string(id)) != std::string::npos,
          "save failure identifies the component and entity through SceneManager");
}

void TestLiveRuntimeState(const fs::path& directory) {
    Scene target;
    auto ground = target.CreateEntity("ground");
    ground.GetComponent<TransformComponent>().position = {0, -1, 0};
    ground.GetComponent<TransformComponent>().scale = {10, 1, 1};
    ground.AddComponent<Rigidbody2DComponent>().type = BodyType::Static;
    ground.AddComponent<BoxCollider2DComponent>();
    auto body = target.CreateEntity("body");
    body.AddComponent<Rigidbody2DComponent>();
    body.AddComponent<BoxCollider2DComponent>();
    const auto bodyId = body.GetId();
    auto actor = target.CreateEntity("animated");
    const auto actorId = actor.GetId();
    auto& animation = actor.AddComponent<AnimationComponent>();
    animation.clip.duration = 10;
    animation.clip.AddKeyframe({0, {20, 5, 0}, {}, {1, 1, 1}});
    animation.clip.AddKeyframe({10, {30, 5, 0}, {}, {1, 1, 1}});
    for (int frame = 0; frame < 180; ++frame)
        target.OnUpdate(1.0 / 60);
    Check(target.GetComponent<Rigidbody2DComponent>(bodyId).isGrounded,
          "runtime body rests on its original contact before composition");
    Check(target.GetCollisionEvents2D().empty(), "settled contacts do not emit fresh begin events");
    std::string error;
    const auto clipPath = Utf8(directory / "Scenes/Live.luxanim");
    const auto controllerPath = Utf8(directory / "Scenes/Live.luxanimator");
    Check(AnimationClip{}.Save(clipPath, error), "save live animation: " + error);
    AnimatorController controller;
    AnimatorLayer layer;
    layer.entry = "Idle";
    layer.states = {{"Idle", clipPath}, {"Running", clipPath}};
    controller.layers = {layer};
    controller.parameters = {{"Pace", AnimationParameterType::Float, 1}};
    Check(controller.Save(controllerPath, error), "save live controller: " + error);
    const auto animatorId = target.CreateEntity("animator").GetId();
    target.AddComponent<AnimatorComponent>(animatorId).controllerPath = controllerPath;
    target.UpdateAnimations(0);
    auto player = target.GetComponent<AnimatorComponent>(animatorId).player;
    Check(player && player->Play("Running") && player->SetParameter("Pace", 2) &&
              player->SetSpeed(.5),
          "animator accepts live state, parameter and speed changes");
    target.UpdateAnimations(.25);
    const auto animationCursor = target.GetComponent<AnimationComponent>(actorId).currentTime;
    const auto animatorCursor = player->GetTime();
    Scene chunk;
    AddSprite(chunk, "new chunk", 50);
    const auto file = directory / "Scenes/live-chunk.lux";
    Save(chunk, file);
    SceneManager manager;
    const auto root = manager.AddSceneInstance(target, file, SceneReferenceMode::Additive, error);
    Check(root != 0, "live additive scene loads: " + error);
    Check(target.GetComponent<AnimationComponent>(actorId).currentTime == animationCursor &&
              target.GetComponent<Rigidbody2DComponent>(bodyId).isGrounded,
          "composition keeps unrelated animation cursors and grounded state");
    auto currentPlayer = target.GetComponent<AnimatorComponent>(animatorId).player;
    Check(currentPlayer && currentPlayer->GetState() == "Running" &&
              currentPlayer->GetTime() == animatorCursor &&
              currentPlayer->GetParameter("Pace") == 2 && currentPlayer->GetSpeed() == .5,
          "composition keeps the active animator state, time, parameters and speed");
    target.OnUpdate(1.0 / 60);
    Check(target.GetCollisionEvents2D().empty(),
          "adding an unrelated scene preserves existing native physics contacts");
    Check(target.GetComponent<AnimationComponent>(actorId).currentTime > animationCursor,
          "existing animation resumes rather than restarting after composition");
    Check(currentPlayer->GetState() == "Running" && currentPlayer->GetTime() > animatorCursor,
          "existing animator resumes without entering the default state");
    Check(manager.UnloadInstance(target, root, error), "live scene unloads");
    target.OnUpdate(1.0 / 60);
    Check(target.GetCollisionEvents2D().empty(),
          "unloading an unrelated scene preserves existing native physics contacts");
}

std::string ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void TestCyclesAndFailurePreservation(const fs::path& directory) {
    Scene first, second;
    auto reference = first.CreateEntity("first reference");
    reference.AddComponent<SceneReferenceComponent>().path = "cycle-b.lux";
    reference = second.CreateEntity("second reference");
    reference.AddComponent<SceneReferenceComponent>().path = "cycle-a.lux";
    const auto a = directory / "Scenes/cycle-a.lux", b = directory / "Scenes/cycle-b.lux";
    Check(first.Serialize(Utf8(a)) && second.Serialize(Utf8(b)), "raw cyclic fixtures serialize");
    SceneManager manager;
    const auto failed = manager.Load(a);
    Check(!failed && !failed.error.empty(),
          "cross-file reference cycles fail without recursion overflow");
    const auto original = ReadFile(a);
    std::string error;
    Check(!SceneManager::Save(first, a, a, error) && ReadFile(a) == original,
          "a cyclic save cannot replace an existing scene file");
    Scene source;
    AddSprite(source, "valid", 1);
    const auto sourceFile = directory / "Scenes/valid.lux";
    Save(source, sourceFile);
    source.GetComponent<TagComponent>(1).tag = "unsaved changes";
    const auto fileBefore = ReadFile(sourceFile), originBefore = source.GetSourcePath();
    const auto stateBefore = Snapshot(source);
    LuxEngine::Testing::InjectSaveFault(LuxEngine::Testing::SaveFault::TempWriteFailure);
    const bool saved = SceneManager::Save(source, sourceFile, sourceFile, error);
    LuxEngine::Testing::ClearSaveFaults();
    Check(!saved && ReadFile(sourceFile) == fileBefore && source.GetSourcePath() == originBefore &&
              Snapshot(source) == stateBefore,
          "failed composed saves preserve live state, path context and original file bytes");
    Scene target;
    Scene healthy;
    const auto healthyActor = AddSprite(healthy, "healthy actor", 2);
    const auto healthyFile = directory / "Scenes/healthy.lux";
    Save(healthy, healthyFile);
    const auto healthyRoot =
        manager.AddSceneInstance(target, healthyFile, SceneReferenceMode::Nested, error);
    Check(healthyRoot != 0, "healthy dependency is composed first");
    const auto root =
        manager.AddSceneInstance(target, sourceFile, SceneReferenceMode::Nested, error);
    Check(root != 0, "failure-preservation target creates");
    const auto before = Snapshot(target);
    const auto healthyLocal = Mapped(target, healthyRoot, healthyActor);
    Check(healthyLocal != 0, "healthy fixture maps the source entity");
    const Entity healthyHandle(healthyLocal, &target);
    healthy.GetComponent<TransformComponent>(healthyActor).position.x = 5;
    Save(healthy, healthyFile);
    {
        std::ofstream broken(sourceFile, std::ios::binary | std::ios::trunc);
        broken << "not a scene";
    }
    Check(!manager.RefreshInstances(target, error) && Snapshot(target) == before && healthyHandle &&
              healthyHandle.GetComponent<TransformComponent>().position.x == 2,
          "a corrupt later dependency rolls back an earlier staged change");
    Check(
        !manager.AddSceneInstance(target, sourceFile, static_cast<SceneReferenceMode>(42), error) &&
            Snapshot(target) == before,
        "invalid reference modes fail without changing authored data");
    Save(source, sourceFile);
    Check(manager.RefreshInstances(target, error) &&
              target.GetComponent<TransformComponent>(healthyLocal).position.x == 5,
          "repairing a corrupt dependency allows the full staged refresh to be retried");
}

void TestPausedStreamingOwner(const fs::path& directory) {
    const auto path = directory / "region.lux";
    Scene region, paused, active;
    const auto source = region.CreateEntity("Region").GetId();
    Save(region, path);
    SceneManager manager;
    std::string error;
    const auto add = [&](Scene& target) {
        const auto root =
            manager.AddSceneInstance(target, path, SceneReferenceMode::Additive, error);
        Check(root && manager.ConfigureStreaming(target, root, {}, 2, 4, error) &&
                  manager.UnloadInstance(target, root, error),
              error);
        return root;
    };
    const auto focus = add(active);
    const auto other = Snapshot(active);
    std::array<uint32, 8> roots;
    for (auto& id : roots)
        id = add(paused);
    const auto before = Snapshot(paused);
    bool changed = false;
    Check(manager.UpdateStreaming(paused, {}, error, &changed) && !changed, "queue eight regions");
    const auto resume = [&](Scene& target, uint32 expected) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (target.GetEntityCount() != expected && std::chrono::steady_clock::now() < deadline) {
            Check(manager.UpdateStreaming(target, {}, error, &changed) &&
                      manager.GetStreamingStats().loadedRegions <= 4,
                  "respect the per-update streaming budget");
            std::this_thread::yield();
        }
        Check(target.GetEntityCount() == expected, "a paused scene cannot starve another scene");
    };
    resume(active, 2);
    Check(Snapshot(paused) == before && Snapshot(active) != other && Mapped(active, focus, source),
          "reclaiming completed work does not edit its owner");
    const Entity live(Mapped(active, focus, source), &active);
    resume(paused, 16);
    for (auto id : roots)
        Check(Mapped(paused, id, source) != 0, "a resumed region reloads exactly once");
    Check(manager.UpdateStreaming(paused, {}, error, &changed) && !changed && live &&
              active.GetEntityCount() == 2,
          "resuming a second world does not replace the active one");
}

void TestSharedQueuePressure(const fs::path& directory) {
    const auto path = directory / "batch.lux";
    Scene source;
    for (int i = 0; i < 256; ++i)
        source.CreateEntity("Batch");
    Save(source, path);
    std::array<SceneManager, 16> managers;
    std::vector<std::future<SceneLoadResult>> pending;
    for (auto& manager : managers)
        for (int i = 0; i < 8; ++i)
            pending.push_back(i % 2 ? manager.PreloadAsync(path) : manager.LoadAsync(path));

    size_t rejected = 0, invalid = 0;
    for (auto& job : pending) {
        const auto result = job.get();
        if (result) {
            if (result.scene->GetEntityCount() != 256 || result.retryable || !result.error.empty())
                ++invalid;
        } else {
            ++rejected;
            if (!result.retryable || result.error.empty())
                ++invalid;
        }
    }
    Check(rejected && rejected < pending.size() && !invalid,
          "temporary global queue pressure is retryable for loads and preloads");
    auto& last = managers.back();
    Check(last.LoadAsync(path).get() && last.PreloadAsync(path).get() && last.IsPreloaded(path),
          "admission resumes after queued reads complete");
    const auto missing = last.LoadAsync(directory / "missing.lux").get();
    Check(!missing && !missing.retryable && !missing.error.empty(),
          "a missing file is not a temporary queue rejection");
}

void TestStreamingReplacement(const fs::path& directory) {
    const auto path = directory / "region.lux";
    SceneManager manager;
    Scene source, target;
    source.CreateEntity("Before");
    Save(source, path);
    std::string error;
    const auto root = manager.AddSceneInstance(target, path, SceneReferenceMode::Nested, error);
    Check(root && manager.ConfigureStreaming(target, root, {0, 0}, 4, 8, error) &&
              manager.UnloadInstance(target, root, error),
          error);
    const auto original = Snapshot(target);
    const auto token = target.Lifetime().lock();
    bool changed = false;
    Check(manager.UpdateStreaming(target, {}, error, &changed) && !changed, "submit region load");
    for (int i = 0; i < 8; ++i)
        Check(bool(manager.LoadAsync(path).get()), "drain reads of the original region");
    source.GetComponent<TagComponent>(1).tag = "After replacement";
    Save(source, path);
    manager.ClearCache();
    Check(target.DeserializeFromString(original) && token && token != target.Lifetime().lock(),
          "replace the target while retaining its former observer");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!changed && std::chrono::steady_clock::now() < deadline) {
        Check(manager.UpdateStreaming(target, {}, error, &changed), error);
        if (!changed)
            std::this_thread::yield();
    }
    const auto id = Mapped(target, root, 1);
    Check(changed && id && target.GetComponent<TagComponent>(id).tag == "After replacement",
          "old asynchronous results must not attach to an observed replacement scene");
    Check(manager.UpdateStreaming(target, {}, error, &changed) && !changed &&
              target.GetEntityCount() == 2,
          "the replacement region is only applied once");
}

void TestDeletedSourceIds(const fs::path& directory) {
    const auto file = directory / "source.lux";
    for (const auto mode : {SceneReferenceMode::Nested, SceneReferenceMode::Inherited,
                            SceneReferenceMode::Additive}) {
        Scene source, world;
        const auto parent = source.CreateEntity("Parent").GetId();
        const auto removed = source.CreateEntity("Old child");
        Check(source.SetParent(removed.GetId(), parent, false), "parent the original child");
        Save(source, file);
        SceneManager manager;
        std::string error;
        const auto root = manager.AddSceneInstance(world, file, mode, error);
        const auto local = Mapped(world, root, removed.GetId());
        Check(local != 0, "map a child before recording a local deletion");
        world.DestroyEntity(Entity(local, &world));
        source.DestroyEntity(removed);
        Save(source, file);
        Check(source.Deserialize(Utf8(file)), "reopen the original after removing the last child");
        const auto fresh = source.CreateEntity("New child").GetId();
        Check(source.SetParent(fresh, parent, false), "parent the replacement");
        Save(source, file);
        Check(manager.RefreshInstance(world, root, error), error);
        const auto current = Mapped(world, root, fresh);
        Check(current != 0 && world.GetComponent<TagComponent>(current).tag == "New child" &&
                  !Mapped(world, root, removed.GetId()),
              "a deletion override must not hide an unrelated child added after reopening");
        const auto once = Snapshot(world);
        Check(manager.RefreshInstance(world, root, error) && Snapshot(world) == once,
              "another refresh keeps the new child exactly once");
    }
}

void TestComposedSaveBudget(const fs::path& directory) {
    const auto a = directory / "left.lux", b = directory / "right.lux";
    const auto file = directory / "composed.lux";
    Scene source, parent, sentinel;
    source.CreateEntity("Child");
    sentinel.CreateEntity("Original");
    Save(source, a);
    Save(source, b);
    SceneManager manager;
    std::string error;
    for (const auto& path : {a, b})
        Check(manager.AddSceneInstance(parent, path, SceneReferenceMode::Nested, error) != 0,
              "prepare two separate children");
    Save(parent, file);
    const auto memory = Snapshot(parent);
    const auto valid = ReadFile(file);
    const auto fill = [](const fs::path& target, std::uintmax_t size) {
        const auto initial = fs::file_size(target);
        Check(initial < size && size <= 64 * 1024 * 1024, "each referenced file fits");
        std::ofstream stream(target, std::ios::binary | std::ios::app);
        const std::string spaces(64 * 1024, ' ');
        for (auto left = size - initial; left;) {
            const auto count = std::min<std::uintmax_t>(left, spaces.size());
            stream.write(spaces.data(), static_cast<std::streamsize>(count));
            left -= count;
        }
        stream.close();
        Check(stream.good() && fs::file_size(target) == size, "pad a scene with JSON whitespace");
    };
    fill(a, 64 * 1024 * 1024);
    fill(b, 64 * 1024 * 1024 - valid.size());
    Check(SceneManager::Save(parent, file, file, error) && ReadFile(file) == valid &&
              SceneManager().Load(file),
          "the root and both dependencies may use exactly 128 MiB");
    std::ofstream(b, std::ios::binary | std::ios::app).put(' ');
    Save(sentinel, file);
    const auto before = ReadFile(file);
    Check(!SceneManager::Save(parent, file, file, error) && !error.empty() &&
              ReadFile(file) == before && Snapshot(parent) == memory,
          "one excess byte including the root must reject save and preserve the file and scene");
    Save(source, b);
    Check(SceneManager::Save(parent, file, file, error) && error.empty(), "retry after trimming");
    const auto reopened = SceneManager().Load(file);
    Check(reopened && reopened.scene->GetEntityCount() == parent.GetEntityCount() &&
              Snapshot(parent) == memory,
          "retry composes each instance once");
}

void TestRepeatedSaveVisits(const fs::path& directory) {
    const auto leaf = directory / "leaf.lux", branch = directory / "branch.lux";
    const auto edge = directory / "edge.lux", file = directory / "repeated.lux";
    Scene child, parent;
    child.CreateEntity("Leaf");
    Save(child, leaf);
    SceneManager manager;
    std::string error;
    const auto add = [&](Scene& scene, const fs::path& target) {
        Check(manager.AddSceneInstance(scene, target, SceneReferenceMode::Nested, error) != 0,
              "compose repeated reference");
    };
    const auto writeBranch = [&](const fs::path& path, int count) {
        Scene scene;
        scene.CreateEntity("Branch");
        for (int i = 0; i < count; ++i)
            add(scene, leaf);
        Save(scene, path);
    };
    writeBranch(branch, 0);
    writeBranch(edge, 0);
    for (int i = 0; i < 15; ++i)
        add(parent, branch);
    add(parent, edge);
    writeBranch(branch, 7);
    writeBranch(edge, 7);
    Save(parent, file);
    const auto loaded = SceneManager().Load(file);
    Check(loaded && loaded.scene->GetEntityCount() == 256, "128 reference visits can be saved");
    const auto memory = Snapshot(parent);
    parent.GetComponent<TagComponent>(1).tag = "Unsaved";
    const auto changed = Snapshot(parent);
    const auto before = ReadFile(file);
    writeBranch(edge, 8);
    Check(!SceneManager::Save(parent, file, file, error) && !error.empty() && memory != changed &&
              Snapshot(parent) == changed && ReadFile(file) == before,
          "129 visits through shared dependencies must not publish");
    writeBranch(edge, 7);
    Check(SceneManager::Save(parent, file, file, error) && error.empty() &&
              SceneManager().Load(file) && ReadFile(file) != before,
          "the same edit can be saved once the shared dependency is repaired");
}

void TestSaveDepthOrder(const fs::path& directory) {
    const auto shared = directory / "shared.lux", file = directory / "world.lux";
    const auto level = [&](int i) { return directory / ("level-" + std::to_string(i) + ".lux"); };
    Scene leaf;
    leaf.CreateEntity("Leaf");
    Save(leaf, shared);
    for (int i = 0; i < 15; ++i) {
        Scene line;
        auto node = line.CreateEntity("Reference");
        node.AddComponent<SceneReferenceComponent>().path = Utf8(i == 14 ? shared : level(i + 1));
        Check(line.Serialize(Utf8(level(i))), "serialize a single link without resolving it");
    }
    Save(leaf, file);
    const auto original = ReadFile(file);
    for (bool shallowFirst : {true, false}) {
        Scene parent;
        for (bool shallow : {shallowFirst, !shallowFirst})
            parent.CreateEntity("Root").AddComponent<SceneReferenceComponent>().path =
                Utf8(shallow ? shared : level(0));
        const auto before = Snapshot(parent);
        std::string error;
        Check(!SceneManager::Save(parent, file, {}, error) && !error.empty() &&
                  ReadFile(file) == original && Snapshot(parent) == before,
              "a shallow first visit cannot mask excessive depth on a second path");
    }
}

void TestReferenceLimits(const fs::path& directory) {
    Scene excessive;
    for (int index = 0; index < 129; ++index) {
        auto item = excessive.CreateEntity("unloaded reference");
        auto& reference = item.AddComponent<SceneReferenceComponent>();
        reference.path = "valid.lux";
        reference.loaded = false;
    }
    const auto oversized = directory / "Scenes/excessive.lux";
    Check(excessive.Serialize(Utf8(oversized)), "raw over-limit reference fixture serializes");
    SceneManager manager;
    Check(!manager.Load(oversized), "reference count limits also cover inactive/unloaded regions");
    std::string error;
    const auto rejected = directory / "Scenes/not-written.lux";
    Check(!SceneManager::Save(excessive, rejected, oversized, error) && !fs::exists(rejected),
          "the manager cannot save a scene that its reference limits would reject on open");
}

void TestSourceRemovalKeepsLocalChildren(const fs::path& directory) {
    Scene source;
    auto parent = source.CreateEntity("source parent");
    auto child = source.CreateEntity("source child");
    Check(source.SetParent(child.GetId(), parent.GetId(), false), "source hierarchy configures");
    const auto file = directory / "Scenes/removal.lux";
    Save(source, file);
    SceneManager manager;
    Scene target;
    std::string error;
    const auto root = manager.AddSceneInstance(target, file, SceneReferenceMode::Inherited, error);
    Check(root != 0, "removal fixture instantiates");
    const auto sourceParent = parent.GetId(), sourceChild = child.GetId();
    const auto parentLocal = Mapped(target, root, sourceParent),
               childLocal = Mapped(target, root, sourceChild);
    target.GetComponent<TagComponent>(childLocal).tag = "local override";
    auto local = target.CreateEntity("local child");
    const auto localId = local.GetId();
    local.GetComponent<TransformComponent>().position.x = 9;
    Check(target.SetParent(localId, parentLocal, false),
          "local child attaches to inherited parent");
    source.DestroyEntity(parent);
    Save(source, file);
    Check(manager.RefreshInstances(target, error), "source parent removal refreshes: " + error);
    Check(!target.IsAlive(parentLocal) && target.IsAlive(childLocal) && target.IsAlive(localId),
          "removed base parents do not destroy locally overridden or newly authored children");
    Check(target.GetParent(childLocal) == root && target.GetParent(localId) == root &&
              target.GetWorldTransform(localId).position.x == 9,
          "retained children reparent to the surviving container without moving");
}
} // namespace

int RunSceneManagerTests(int, char**) {
    try {
        {
            Files files;
            TestLoadingAndCache(files.root);
        }
        {
            Files files;
            TestInheritanceAndInstances(files.root);
            TestInheritancePreservesDescendants(files.root);
            TestInheritedSettingsConflict(files.root);
            TestRefreshAfterExternalReplacement(files.root);
        }
        {
            Files files;
            TestNestedAndPortablePaths(files.root);
        }
        {
            Files files;
            TestStreamingAndUnload(files.root);
            TestStreamingWorkBudget(files.root);
            TestSpatialStreaming(files.root);
        }
        {
            Files files;
            TestNestedStreaming(files.root);
            TestStreamingScriptReferences(files.root);
            TestStreamingFailurePreservesScene(files.root);
            TestUnsupportedStreamedComponents(files.root);
            TestCopyUnloadedNestedInstances(files.root);
            TestImportedSuspendedRegion(files.root);
        }
        {
            Files files;
            TestCompositionKeepsRuntimeComponents(files.root);
            TestLiveRuntimeState(files.root);
        }
        {
            Files files;
            TestCyclesAndFailurePreservation(files.root);
        }
        {
            Files files;
            TestSourceRemovalKeepsLocalChildren(files.root);
        }
        {
            Files files;
            TestReferenceLimits(files.root);
            TestDeletedSourceIds(files.root);
            TestStreamingReplacement(files.root);
            TestSharedQueuePressure(files.root);
            TestPausedStreamingOwner(files.root);
            TestRepeatedSaveVisits(files.root);
            TestSaveDepthOrder(files.root);
            TestComposedSaveBudget(files.root);
        }
        std::cout << "Scene loading, cache, inheritance and nested-reference checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Scene manager check failed: " << error.what() << '\n';
        return 1;
    }
}

LUX_ENGINE_MAIN(RunSceneManagerTests)
