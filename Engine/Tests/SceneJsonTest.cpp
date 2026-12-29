#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

using namespace LuxEngine;
using Json = nlohmann::ordered_json;

struct SessionCache {
    int count;
};

template <> inline constexpr bool LuxEngine::RuntimeOnlyComponent<SessionCache> = true;

namespace {
void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void MaterialSamplingRoundTrip() {
    Scene scene;
    auto& material = scene.CreateEntity("Paint").AddComponent<MeshRendererComponent>().material;
    material.alphaMode = MaterialAlphaMode::Blend;
    material.baseColorTexture = "paint.png";
    auto& sampling = material.textureSampling;
    sampling = {true, TextureAddressMode::Repeat, true, false, TextureMipSemantic::OpaqueColor};
    std::string text;
    Check(scene.SerializeToString(text), "serialize explicit color filtering");
    Scene restored;
    Check(restored.DeserializeFromString(text), "read explicit color filtering");
    const auto read = [&] {
        return restored.GetComponent<MeshRendererComponent>(1).material.textureSampling;
    };
    Check(read().mipSemantic == TextureMipSemantic::OpaqueColor && !read().normalMap &&
              read().anisotropic && read().mipmaps &&
              read().addressMode == TextureAddressMode::Repeat,
          "sampling must preserve explicit alpha-independent mip filtering");
    const std::array<uint8, 8> texels{255, 0, 0, 255, 0, 255, 0, 0};
    std::vector<TextureMipLevel> mips;
    Check(BuildTextureMipChain(2, 1, texels, TextureColorSpace::Srgb, false, mips, 0,
                               read().mipSemantic) &&
              mips.back().pixels[1] == 188,
          "transparent green retains its contribution to an explicit opaque-color mip");
    auto json = Json::parse(text);
    auto& options = json["entities"][0]["components"]["mesh"]["sampling"];
    options.erase("mip_semantic");
    Check(restored.DeserializeFromString(json.dump()) &&
              read().mipSemantic == TextureMipSemantic::Default,
          "older scenes retain default sampling");
    for (int value : {-1, 5, 256}) {
        options["mip_semantic"] = value;
        Check(!restored.DeserializeFromString(json.dump()) &&
                  read().mipSemantic == TextureMipSemantic::Default,
              "invalid mip semantics cannot replace the live scene");
    }
    options["mip_semantic"] = 0;
    options["normal_map"] = 1;
    Check(!restored.DeserializeFromString(json.dump()), "normal map flag must be boolean");
    sampling.normalMap = true;
    sampling.mipSemantic = TextureMipSemantic::NormalMean;
    Check(scene.SerializeToString(text) && restored.DeserializeFromString(text) &&
              read().normalMap && read().mipSemantic == TextureMipSemantic::NormalMean,
          "packed normal filtering survives a corrected save");
    sampling.mipSemantic = static_cast<TextureMipSemantic>(99);
    Check(!scene.SerializeToString(text), "reject an unknown in-memory mip semantic");
}

void EntityIdWatermark() {
    Scene scene;
    const auto actor = scene.CreateEntity("Actor");
    const auto victim = scene.CreateEntity("Deleted");
    scene.AddComponent<ScriptComponent>(actor.GetId(), "Fixture.Actor", true).fields["Target"] =
        ScriptEntityReference{victim.GetId()};
    scene.DestroyEntity(victim);
    std::string text, second;
    Check(scene.SerializeToString(text), "serialize after deletion");
    auto data = Json::parse(text);
    Check(data.value("next_entity_id", 0u) == 3,
          "retain the next ID after removing the largest ID");
    Scene copy;
    Check(copy.DeserializeFromString(text) && copy.SerializeToString(second) && text == second,
          "preserve the next ID across repeated round trips");
    data.erase("next_entity_id");
    Check(copy.DeserializeFromString(data.dump()) && copy.CreateEntity("Fresh").GetId() == 3,
          "a dangling legacy script ID reserves the deleted target");
    const auto& value = copy.GetComponent<ScriptComponent>(1).fields.at("Target");
    Check(!copy.ResolveScriptEntityReference(std::get<ScriptEntityReference>(value)),
          "legacy numeric reference stays unresolved");

    scene.DestroyEntity(actor);
    Check(scene.SerializeToString(text) && copy.DeserializeFromString(text) &&
              copy.CreateEntity().GetId() == 3,
          "an empty scene remembers IDs even without remaining script fields");
    data["next_entity_id"] = std::numeric_limits<uint32>::max() - 1;
    Check(copy.DeserializeFromString(data.dump()) && copy.SerializeToString(text) &&
              scene.DeserializeFromString(text),
          "read a large saved next ID");
    auto last = scene.CreateEntity();
    Check(last.GetId() == std::numeric_limits<uint32>::max() - 1, "last allocatable ID");
    scene.DestroyEntity(last);
    Check(scene.SerializeToString(text) && copy.DeserializeFromString(text),
          "an exhausted scene still loads");
    bool exhausted = false;
    try {
        copy.CreateEntity();
    } catch (const std::overflow_error&) {
        exhausted = true;
    }
    Check(exhausted && copy.GetEntityCount() == 1, "exhaustion must not wrap or add an object");
    data["next_entity_id"] = 1;
    Check(!copy.DeserializeFromString(data.dump()) && copy.SerializeToString(second) &&
              second == text,
          "reject a backwards next ID without replacing live data");
}

void SceneInputIntegrity() {
    Scene scene;
    auto entity = scene.CreateEntity("Unsaved");
    auto& sprite = entity.AddComponent<SpriteRendererComponent>();
    auto& clip = entity.AddComponent<AnimationComponent>();
    auto& animator = entity.AddComponent<AnimatorComponent>();
    sprite.texturePath = "Assets/그림.png";
    clip.assetPath = "Assets/Walk.luxanim";
    animator.controllerPath = "Assets/Walk.luxanimator";
    std::string valid;
    Check(scene.SerializeToString(valid), "serialize valid asset references");
    const auto reject = [&](const std::string& data) {
        std::string after;
        Check(!scene.DeserializeFromString(data) && entity.IsValid() &&
                  scene.SerializeToString(after) && after == valid,
              "damaged input must not replace unsaved edits or invalidate live handles");
    };
    reject(valid + '\0' + "trailing bytes");
    reject(valid + "\n{}\t ");
    reject(valid + "\v ");
    reject(valid + "\f\r\n");
    Scene padded;
    std::string restored;
    Check(padded.DeserializeFromString(valid + "\r\n \t") && padded.SerializeToString(restored) &&
              restored == valid,
          "JSON whitespace may follow a complete document without changing its contents");
    const auto checkPath = [&](std::string& path, const char* component, const char* key) {
        const auto original = path;
        path += '\0';
        path += "discarded";
        std::string output = "unchanged";
        Check(!scene.SerializeToString(output) && output == "unchanged" &&
                  path == original + '\0' + "discarded",
              "unresolvable paths must fail without modifying output or the edited field");
        auto data = Json::parse(valid);
        data["entities"][0]["components"][component][key] = path;
        path = original;
        reject(data.dump());
    };
    checkPath(sprite.texturePath, "sprite", "texture");
    checkPath(clip.assetPath, "animation", "asset");
    checkPath(animator.controllerPath, "animator", "controller");
    std::string after;
    Check(scene.DeserializeFromString(valid) && scene.GetEntityCount() == 1 &&
              scene.SerializeToString(after) && after == valid,
          "corrected references reload exactly once");
}

void PointLightRoundTrip() {
    Scene scene;
    scene.CreateEntity("Street lamp");
    std::string saved;
    Check(scene.SerializeToString(saved), "serialize an ordinary transform");
    auto source = Json::parse(saved);
    auto& light = source["entities"][0]["components"]["point_light"];
    light = {{"color", {.25, .5, 1.}},
             {"intensity", 17.},
             {"radius", 7.},
             {"casts_shadow", true},
             {"enabled", true}};
    Check(scene.DeserializeFromString(source.dump()), "load a point light from the scene");
    Check(scene.SerializeToString(saved) &&
              Json::parse(saved)["entities"][0]["components"].at("point_light") == light,
          "keep all point light properties when saving");
    const auto valid = light;
    const Json malformed{{"color", {-1, 0, 1}},
                         {"intensity", -1},
                         {"radius", 0},
                         {"casts_shadow", 1},
                         {"enabled", "yes"}};
    for (const auto& [field, value] : malformed.items()) {
        light[field] = value;
        std::string after;
        Check(!scene.DeserializeFromString(source.dump()) && scene.SerializeToString(after) &&
                  after == saved,
              "reject a malformed light without losing live edits");
        light = valid;
        Check(scene.DeserializeFromString(source.dump()) && scene.GetEntityCount() == 1,
              "corrected point lights reload without duplicates");
    }
    light.erase("enabled");
    light.erase("casts_shadow");
    Scene defaults;
    Check(defaults.DeserializeFromString(source.dump()), "optional lighting flags can be omitted");
    const auto resolved = defaults.ResolvePointLights({});
    Check(resolved.size() == 1 && !resolved.front().castsShadow,
          "omitted lighting flags enable light without ray shadows");
    source["entities"][0]["components"].erase("transform");
    Check(!scene.DeserializeFromString(source.dump()), "a point light requires a transform");
}

void LocalLightRoundTrip() {
    Scene scene;
    const PointLight legacy{{1, 2, 3}, {1, 1, 1}, 2, 10, false};
    Check(legacy.units == LocalLightUnits::Relative && legacy.outerConeDegrees == 0,
          "existing point lights retain omnidirectional relative intensity");
    auto settings = scene.GetSettings();
    settings.render3D.localLights = {{{1234567.25, 7, -20},
                                      {1, .8, .6},
                                      800,
                                      20,
                                      true,
                                      LocalLightUnits::Candela,
                                      {0, -1, 0},
                                      15,
                                      35},
                                     legacy};
    std::string saved;
    Scene loaded;
    Check(scene.SetSettings(settings) && scene.SerializeToString(saved) &&
              loaded.DeserializeFromString(saved) &&
              loaded.GetSettings().render3D.localLights == settings.render3D.localLights &&
              loaded.GetSettings().render3D.localLights.front().castsShadow,
          "scene preserves spotlight photometry, shadow flag and world coordinates");
    auto changed = settings;
    changed.render3D.localLights.front().castsShadow = false;
    Check(changed.render3D.localLights != settings.render3D.localLights,
          "shadow flag alone changes the authored light");
    auto invalid = settings;
    invalid.render3D.localLights.front().innerConeDegrees = 45;
    Check(!scene.SetSettings(invalid) &&
              scene.GetSettings().render3D.localLights == settings.render3D.localLights,
          "invalid inner cone leaves authored lights unchanged");
    invalid = settings;
    invalid.render3D.localLights.resize(Renderer3D::MaxPointLights + 1);
    Check(!scene.SetSettings(invalid) && scene.SetSettings(changed) &&
              !scene.GetSettings().render3D.localLights.front().castsShadow,
          "reject excess scene lights and allow a corrected update");

    auto doc = Json::parse(saved);
    auto& render = doc["settings"]["render3d"];
    auto& lamp = render.at("local_lights").at(0);
    const auto valid = lamp;
    const Json malformed{{"inner_cone_degrees", 36},
                         {"outer_cone_degrees", 91},
                         {"direction", {0, 0, 0}},
                         {"candela", 1},
                         {"casts_shadow", 1}};
    for (const auto& [field, value] : malformed.items()) {
        const auto unsaved = loaded.CreateEntity("Unsaved");
        std::string before, after;
        lamp[field] = value;
        Check(loaded.SerializeToString(before) && !loaded.DeserializeFromString(doc.dump()) &&
                  unsaved.IsValid() && loaded.SerializeToString(after) && after == before,
              "invalid local light preserves unsaved edits and live entities");
        lamp = valid;
        Check(loaded.DeserializeFromString(doc.dump()) &&
                  loaded.GetSettings().render3D.localLights == settings.render3D.localLights,
              "corrected local lights reload once without duplication");
    }
    render.erase("local_lights");
    Check(loaded.DeserializeFromString(doc.dump()) &&
              loaded.GetSettings().render3D.localLights.empty(),
          "older scene files default to no authored lights");
}

void PointLightHierarchy() {
    Scene scene;
    auto car = scene.CreateEntity("Taxi");
    auto& pose = car.GetComponent<TransformComponent>();
    pose.position = {1e9, 1, 0};
    pose.rotation.y = ToRadians(90);
    pose.scale = {2, 2, 2};
    auto lamp = scene.CreateEntity("Headlight");
    lamp.GetComponent<TransformComponent>().position = {0, .25, 1.5};
    auto& light = lamp.AddComponent<PointLightComponent>();
    light.radius = 7;
    light.castsShadow = true;
    Check(scene.SetParent(lamp.GetId(), car.GetId(), false), "attach headlight to vehicle");
    auto lights = scene.ResolvePointLights(pose.position);
    Check(lights.size() == 1 && lights.front().position.x == 1e9 + 3 &&
              lights.front().position.y == 1.5 && lights.front().radius == 7 &&
              lights.front().castsShadow,
          "transform the local offset and keep world radius");
    pose.position.x += 10;
    lights = scene.ResolvePointLights(pose.position);
    Check(lights.size() == 1 && lights.front().position.x == 1e9 + 13,
          "lights follow a moving parent");
    Scene copied;
    auto ids = copied.ImportEntities(scene, {car.GetId()});
    Check(ids.size() == 2 &&
              copied.GetComponent<PointLightComponent>(ids.at(lamp.GetId())) == light &&
              copied.ResolvePointLights(pose.position).size() == 1,
          "subtree copy retains lights");
    light.enabled = false;
    Check(scene.ResolvePointLights({}).empty(), "disabled light does not occupy a GPU slot");
    light.enabled = true;
    light.radius = std::numeric_limits<float>::infinity();
    std::string output = "unchanged";
    Check(!scene.SerializeToString(output) && output == "unchanged" &&
              scene.ResolvePointLights({}).empty(),
          "invalid light cannot replace saved data");
    light.radius = 7;
    Check(scene.SerializeToString(output), "save repaired headlight");
    for (int i = 0; i < 17; ++i) {
        auto entity = scene.CreateEntity();
        entity.GetComponent<TransformComponent>().position.x = i;
        entity.AddComponent<PointLightComponent>();
    }
    lights = scene.ResolvePointLights({16, 0, 0});
    Check(lights.size() == 16 && lights.front().position.x == 16 && lights.back().position.x == 1,
          "prioritize nearby lights when there are more than 16");
}

void SceneRenderViewMatchesScene() {
    namespace fs = std::filesystem;
    const auto root = fs::absolute(fs::temp_directory_path() / "lux-render-view");
    Scene scene;
    scene.SetSourcePath((root / "Level.lux").string());
    auto settings = scene.GetSettings();
    settings.exposure = 1.5f;
    settings.render3D.environmentPath = "Sky/day.hdr";
    Check(scene.SetSettings(settings), "apply render settings");
    auto lamp = scene.CreateEntity("Lamp");
    lamp.GetComponent<TransformComponent>().position = {2, 1, 0};
    lamp.AddComponent<PointLightComponent>().radius = 4;
    scene.CreateEntity("Off").AddComponent<PointLightComponent>().enabled = false;
    scene.CreateEntity("Dark").AddComponent<PointLightComponent>().intensity = 0;

    PerspectiveCamera camera;
    camera.SetPosition({0, 1, 5});
    auto view = scene.MakeRenderView(camera);
    Check(view.exposure == 1.5f, "the view carries the scene exposure");
    Check(fs::path(view.settings.environmentPath) == (root / "Sky/day.hdr").lexically_normal(),
          "relative environment paths resolve against the scene file");
    Check(view.settings.colorGradingLut.empty() &&
              view.settings.waterReflection.environmentPath.empty(),
          "unset asset paths stay empty");
    Check(view.pointLights.size() == 1 && view.pointLights.front().position.x == 2 &&
              view.pointLights.front().radius == 4,
          "the view includes enabled scene point lights only");
    Check(!view.coastalWater, "scene views add no coastal water");
    Check(scene.GetSettings().render3D.environmentPath == "Sky/day.hdr",
          "building a view leaves the stored scene settings unchanged");

    for (int i = 0; i < 17; ++i) {
        auto entity = scene.CreateEntity();
        entity.GetComponent<TransformComponent>().position.x = 20 + i;
        entity.AddComponent<PointLightComponent>();
    }
    camera.SetPosition({36, 0, 0});
    view = scene.MakeRenderView(camera);
    Check(view.pointLights.size() == Renderer3D::MaxPointLights &&
              view.pointLights.front().position.x == 36,
          "point lights are chosen around the camera when the scene has too many");
}

void CharacterCollisionValidation() {
    Scene scene;
    auto actor = scene.CreateEntity("Character");
    actor.AddComponent<CharacterController3DComponent>();
    std::string data;
    Check(scene.SerializeToString(data), "default character save");
    auto legacy = Json::parse(data);
    auto& json = legacy["entities"][0]["components"]["character_controller3d"];
    Check(!json.contains("collide_with_characters"), "the default retains the old scene format");
    Scene loaded;
    Check(loaded.DeserializeFromString(data) &&
              !loaded.GetComponent<CharacterController3DComponent>(actor.GetId())
                   .collideWithCharacters,
          "old scenes preserve character movement");
    json["collide_with_characters"] = "invalid";
    std::string after;
    Check(!scene.DeserializeFromString(legacy.dump()) && actor.IsValid() &&
              scene.SerializeToString(after) && after == data,
          "malformed character collision settings leave the live scene intact");
    json["collide_with_characters"] = true;
    const auto id = actor.GetId();
    Check(scene.DeserializeFromString(legacy.dump()) &&
              scene.GetComponent<CharacterController3DComponent>(id).collideWithCharacters,
          "the corrected character setting loads on retry");
}

void CapsuleValidation() {
    Scene scene;
    auto entity = scene.CreateEntity("Capsule");
    auto& capsule = entity.AddComponent<CapsuleCollider3DComponent>();
    capsule.offset = {.25, -.5, .75};
    capsule.isTrigger = true;
    std::string baseline;
    Check(scene.SerializeToString(baseline), "capsule scene is serializable");
    const auto data = Json::parse(baseline);
    for (int scenario = 0; scenario < 3; ++scenario) {
        auto invalid = data;
        auto& components = invalid["entities"][0]["components"];
        if (scenario == 0)
            components["capsule_collider3d"]["half_height"] = -1;
        else if (scenario == 1)
            components["capsule_collider3d"].erase("radius");
        else
            components["box_collider3d"] = {
                {"size", {1, 1, 1}}, {"offset", {0, 0, 0}}, {"trigger", false}};
        std::string current;
        Check(!scene.DeserializeFromString(invalid.dump()) && entity.IsValid() &&
                  scene.SerializeToString(current) && current == baseline,
              "invalid capsule JSON is rejected without replacing the scene");
    }
    Scene loaded;
    Check(loaded.DeserializeFromString(baseline), "capsule JSON is readable");
    const auto& roundTrip = loaded.GetComponent<CapsuleCollider3DComponent>(entity.GetId());
    Check(roundTrip.offset.x == .25 && roundTrip.offset.y == -.5 && roundTrip.offset.z == .75 &&
              roundTrip.isTrigger,
          "capsule offset and trigger survive a round trip");
}

void TerrainValidation() {
    Scene scene;
    const auto tile = scene.CreateEntity("Terrain");
    auto mesh = std::make_shared<TriangleMeshCollider3DData>();
    mesh->vertices = {{0, 0, 0}, {0, 0, 2}, {2, 1, 0}};
    mesh->indices = {0, 1, 2};
    scene.AddComponent<TriangleMeshCollider3DComponent>(tile.GetId(), std::move(mesh));
    std::string baseline;
    Check(scene.SerializeToString(baseline), "terrain scene is serializable");
    auto invalid = Json::parse(baseline);
    invalid["entities"][0]["components"]["triangle_mesh_collider3d"]["indices"][1] = 7;
    std::string current;
    Check(!scene.DeserializeFromString(invalid.dump()) && tile.IsValid() &&
              scene.SerializeToString(current) && current == baseline,
          "invalid terrain indices leave the existing scene unchanged");
}

void PhysicsSaveValidation() {
    Scene scene;
    auto box = scene.CreateEntity("Box");
    auto& body = box.AddComponent<Rigidbody3DComponent>();
    auto& collider = box.AddComponent<BoxCollider3DComponent>();
    auto& transform = box.GetComponent<TransformComponent>();

    struct File {
        std::filesystem::path path =
            "lux-physics-save-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".lux";

        ~File() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } file;

    const auto bytes = [&] {
        std::ifstream stream(file.path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    std::string original;
    Check(scene.Serialize(file.path.string(), &original) && original == bytes(),
          "Valid body must be saved");
    const auto check = [&](auto& field, auto invalidValue) {
        const auto valid = field;
        field = invalidValue;
        auto output = original;
        Check(!scene.Serialize(file.path.string(), &output) && output == original &&
                  bytes() == original,
              "An unsimulatable body must fail to save without replacing the existing file");
        Check(scene.GetLastSerializationError().find("Entity #") != std::string::npos,
              "An unsimulatable body must identify the entity");
        field = valid;
        Check(scene.Serialize(file.path.string(), &output) && output == original &&
                  bytes() == original,
              "Correcting the invalid input must allow the same scene to be saved again");
    };
    check(body.mass, .0001f);
    check(body.mass, 1000001.f);
    check(body.gravityScale, 10001.f);
    check(body.velocity.x, 200001.);
    check(collider.size.x, 1e-8);
    check(collider.size.x, 10001.);
    check(transform.scale.x, 0.);

    auto& lamp = box.AddComponent<PointLightComponent>();
    Check(scene.Serialize(file.path.string(), &original), "save a valid lamp to disk");
    lamp.radius = -1;
    lamp.intensity = 27;
    Check(!scene.Serialize(file.path.string()) && bytes() == original && lamp.intensity == 27 &&
              lamp.radius == -1,
          "a failed light save retains the file and unsaved edits");
    lamp.radius = 3;
    Scene reloaded;
    Check(scene.Serialize(file.path.string(), &original) &&
              reloaded.Deserialize(file.path.string()) &&
              reloaded.GetComponent<PointLightComponent>(box.GetId()) == lamp,
          "a corrected light saves and reloads with the original edits");

    auto legacy = Json::parse(original);
    legacy["entities"][0]["components"]["rigidbody3d"]["mass"] = .0001f;
    Scene recovered;
    Check(recovered.DeserializeFromString(legacy.dump()),
          "Previously saved scenes must remain openable");
    auto& loadedBody = recovered.GetComponent<Rigidbody3DComponent>(box.GetId());
    Check(loadedBody.mass == .0001f, "Loading a legacy scene must preserve the authored value");
    loadedBody.mass = 1;
    Check(recovered.Serialize(file.path.string()), "An opened legacy scene must be repairable");

    auto rig = scene.CreateEntity("Rig");
    auto actor = scene.CreateEntity("Controller");
    auto& controller = actor.AddComponent<CharacterController3DComponent>();
    Check(scene.SetParent(actor.GetId(), rig.GetId(), false), "parent controller");
    auto& parentScale = rig.GetComponent<TransformComponent>().scale;
    parentScale = {2, 2, 2};
    Check(scene.Serialize(file.path.string(), &original), "valid scaled controller");
    check(parentScale.y, 1.0);
    check(controller.radius, 1e-8);
    check(controller.halfHeight, 3000.);
    check(controller.stepHeight, 6000.);
    parentScale.y = 1;
    std::string draft;
    Check(scene.SerializeToString(draft) && recovered.DeserializeFromString(draft),
          "an old file with invalid world scale can be opened to repair it");
    Check(!recovered.Serialize(file.path.string()) && bytes() == original &&
              recovered.GetComponent<TransformComponent>(rig.GetId()).scale.y == 1,
          "failed save retains both the invalid draft and the last saved scene");
    recovered.GetComponent<TransformComponent>(rig.GetId()).scale.y = 2;
    Check(recovered.Serialize(file.path.string()) && bytes() == original,
          "repaired controller retries without losing any data");
}

void RenderOptionsRoundTrip() {
    {
        Scene scene;
        auto options = scene.GetSettings();
        options.render3D.gpuFrustumCulling = true;
        Check(scene.SetSettings(options), "enable GPU visibility");
        auto tree = scene.CreateEntity("Spruce");
        auto& leaf = tree.AddComponent<MeshRendererComponent>().material.surface.emplace();
        tree.GetComponent<MeshRendererComponent>().material.gpuInstancing = true;
        leaf.model = SurfaceModel::Foliage;
        leaf.foliageSnow = .75f;
        std::string data;
        Scene loaded;
        Check(scene.SerializeToString(data) && loaded.DeserializeFromString(data),
              "snowy foliage scene loads");
        const auto coverage = [&] {
            return loaded.GetComponent<MeshRendererComponent>(tree.GetId())
                .material.surface->foliageSnow;
        };
        Check(coverage() == .75f, "foliage snow survives serialization");
        Check(loaded.GetComponent<MeshRendererComponent>(tree.GetId()).material.gpuInstancing,
              "GPU instancing survives a scene round trip");
        auto bad = Json::parse(data);
        auto& render = bad["settings"]["render3d"];
        render["gpu_frustum_culling"] = 1;
        std::string preserved;
        Check(!loaded.DeserializeFromString(bad.dump()) && loaded.SerializeToString(preserved) &&
                  preserved == data && loaded.GetSettings().render3D.gpuFrustumCulling,
              "invalid visibility option preserves the entire loaded scene");
        render.erase("gpu_frustum_culling");
        Check(loaded.DeserializeFromString(bad.dump()) &&
                  !loaded.GetSettings().render3D.gpuFrustumCulling &&
                  loaded.DeserializeFromString(data) &&
                  loaded.GetSettings().render3D.gpuFrustumCulling,
              "legacy scene uses CPU visibility and valid retry restores the option");
        auto& mesh = bad["entities"][0]["components"]["mesh"];
        mesh["gpu_instancing"] = 1;
        Check(!loaded.DeserializeFromString(bad.dump()) && coverage() == .75f,
              "invalid instancing preserves the loaded scene");
        mesh.erase("gpu_instancing");
        auto& layer = bad["entities"][0]["components"]["mesh"]["principled_surface"];
        for (float invalid : {-.01f, 1.01f}) {
            layer["foliage_snow"] = invalid;
            Check(!loaded.DeserializeFromString(bad.dump()) && coverage() == .75f,
                  "out-of-range snow preserves the loaded scene");
        }
        layer["model"] = static_cast<uint32>(SurfaceModel::Standard);
        layer["foliage_snow"] = .5;
        Check(!loaded.DeserializeFromString(bad.dump()) && coverage() == .75f,
              "other surface models reject foliage snow without replacing the scene");
        layer["model"] = static_cast<uint32>(SurfaceModel::Foliage);
        layer.erase("foliage_snow");
        Check(
            loaded.DeserializeFromString(bad.dump()) && coverage() == 0 &&
                !loaded.GetComponent<MeshRendererComponent>(tree.GetId()).material.gpuInstancing &&
                loaded.DeserializeFromString(data) && coverage() == .75f,
            "legacy foliage is bare and valid snow can be reloaded");
        leaf.foliageSnow = std::numeric_limits<float>::quiet_NaN();
        auto output = data;
        Check(!scene.SerializeToString(output) && output == data, "invalid snow preserves output");
        leaf.foliageSnow = .75f;
        Check(scene.SerializeToString(output) && output == data, "corrected snow saves losslessly");
    }
    Scene scene;
    {
        Scene layers;
        std::string original, saved;
        Check(layers.SerializeToString(original) &&
                  original.find("render_layer") == std::string::npos,
              "ordinary scenes do not depend on a registered layer");
        auto config = layers.GetSettings();
        config.renderLayer = "test.ocean";
        Check(layers.SetSettings(config) && layers.SerializeToString(saved) &&
                  layers.DeserializeFromString(saved) &&
                  layers.GetSettings().renderLayer == "test.ocean",
              "render layer survives a round trip");
        config.renderLayer = "../invalid";
        Check(!layers.SetSettings(config) && layers.GetSettings().renderLayer == "test.ocean",
              "reject path-like layer names without replacing live state");
        auto invalid = nlohmann::json::parse(saved);
        invalid["settings"]["render_layer"] = 42;
        Check(!layers.DeserializeFromString(invalid.dump()) &&
                  layers.GetSettings().renderLayer == "test.ocean" &&
                  layers.DeserializeFromString(original) &&
                  layers.GetSettings().renderLayer.empty(),
              "invalid layer leaves document intact, retry clears the previous layer");
    }
    auto surface = scene.CreateEntity("Projected");
    surface.AddComponent<MeshRendererComponent>().material.triplanarScale = 2.5f;
    auto settings = scene.GetSettings();
    settings.render3D.dlss = true;
    settings.render3D.dlssQuality = true;
    Check(scene.SetSettings(settings), "DLSS scene settings are valid");

    std::string encoded;
    Scene loaded;
    Check(scene.SerializeToString(encoded) && loaded.DeserializeFromString(encoded),
          "Render options scene round trip failed");
    const auto& restored = loaded.GetSettings().render3D;
    Check(restored.dlss && restored.dlssQuality, "DLSS options must survive a scene round trip");
    Check(loaded.GetComponent<MeshRendererComponent>(surface.GetId()).material.triplanarScale ==
              2.5f,
          "Triplanar scale must survive a scene round trip");

    Check(restored.dlssPreset == DlssPreset::Quality, "legacy DLSS Quality keeps the same scale");
    for (auto mode : {DlssPreset::Performance, DlssPreset::UltraPerformance}) {
        settings.render3D.dlssPreset = mode;
        Check(scene.SetSettings(settings) && scene.SerializeToString(encoded) &&
                  loaded.DeserializeFromString(encoded) &&
                  loaded.GetSettings().render3D.dlssPreset == mode,
              "DLSS speed preset round trip");
        auto bad = Json::parse(encoded);
        bad["settings"]["render3d"]["dlss_preset"] = 99;
        Check(!loaded.DeserializeFromString(bad.dump()) &&
                  loaded.GetSettings().render3D.dlssPreset == mode &&
                  loaded.DeserializeFromString(encoded),
              "invalid DLSS mode preserves scene and recovers");
    }
    Render3DSettings changed;
    Check(IsDefaultRender3DSettings(changed), "Default render settings must compare equal");
    changed.dlss = true;
    Check(!IsDefaultRender3DSettings(changed), "DLSS must participate in default comparison");
    changed = {};
    changed.dlssQuality = true;
    Check(!IsDefaultRender3DSettings(changed),
          "DLSS Quality must participate in default comparison");
    changed = {};
    changed.waterReflection.temporalAntialiasing = true;
    Check(!IsDefaultRender3DSettings(changed),
          "Water history must participate in default comparison");
    changed = {};
    changed.rayTracing.inheritWaterReflections = false;
    Check(!IsDefaultRender3DSettings(changed),
          "Water reflection inheritance must compare correctly");
}

void Test() {
    {
        Scene authored, restored;
        auto entity = authored.CreateEntity();
        entity.AddComponent<SessionCache>(42);
        std::string data;
        Check(authored.SerializeToString(data) && restored.DeserializeFromString(data) &&
                  restored.IsAlive(entity.GetId()) &&
                  !restored.HasComponent<SessionCache>(entity.GetId()),
              "explicit runtime-only data stays out of saved scenes");
        Check(!restored.DeserializeFromString("{}") &&
                  !restored.GetLastSerializationError().empty(),
              "JSON loading preserves a diagnostic");
        const auto jsonError = restored.GetLastSerializationError();
        Check(!restored.Deserialize("") && !restored.GetLastSerializationError().empty() &&
                  restored.GetLastSerializationError() != jsonError,
              "file failures cannot report a previous JSON diagnostic");
        Check(!restored.DeserializeFromString("") && !restored.GetLastSerializationError().empty(),
              "empty input reports its cause");
        Check(restored.DeserializeFromString(data) && restored.GetLastSerializationError().empty(),
              "successful load clears previous diagnostics");
        auto& position = authored.GetComponent<TransformComponent>(entity.GetId()).position;
        position.x = std::numeric_limits<double>::quiet_NaN();
        const auto saved = data;
        Check(!authored.SerializeToString(data) && data == saved &&
                  authored.GetLastSerializationError().find("TransformComponent") !=
                      std::string::npos &&
                  authored.GetLastSerializationError().find("#1") != std::string::npos,
              "invalid transform identifies entity and component and preserves the output");
        position.x = 0;
        Check(authored.SerializeToString(data) && data == saved &&
                  authored.GetLastSerializationError().empty(),
              "retry after repairing transform");
        auto unknown = Json::parse(data);
        unknown["entities"][0]["components"]["lostComponent"] = Json::object();
        Check(!restored.DeserializeFromString(unknown.dump()) &&
                  restored.GetLastSerializationError().find("lostComponent") != std::string::npos &&
                  restored.IsAlive(entity.GetId()),
              "unknown component is diagnosed without replacing the scene");
    }
    Scene scene;
    auto root = scene.CreateEntity("한국어 \"이름\"\n둘째 줄");
    auto child = scene.CreateEntity("자식");
    Check(scene.SetParent(child.GetId(), root.GetId()), "hierarchy setup");
    auto& transform = root.GetComponent<TransformComponent>();
    transform.position = {1.25f, -2.5f, 3};
    transform.rotation = {.1f, .2f, .3f};
    auto& sprite = root.AddComponent<SpriteRendererComponent>();
    sprite.color = {.1f, .2f, .3f, .4f};
    sprite.texturePath = "Assets/atlas.png";
    sprite.columns = sprite.rows = 2;
    sprite.frame = 3;
    auto& mesh = root.AddComponent<MeshRendererComponent>();
    mesh.meshPath = "Assets/메시.obj";
    mesh.material.baseColorTexture = "Assets/색상.png";
    mesh.material.normalTexture = "Assets/normal.png";
    mesh.material.metallicTexture = "Assets/metal.png";
    mesh.material.roughnessTexture = "Assets/rough.png";
    mesh.material.occlusionTexture = "Assets/ao.png";
    mesh.material.emissive = {3, .25, 0};
    mesh.material.heightTexture = "Assets/gravel-height.png";
    mesh.material.parallaxDepth = .04f;
    mesh.material.terrainLayer =
        TerrainLayer3D{"Assets/grass.png", "", "", "Assets/grass-height.png", .8f};
    mesh.material.emissiveTexture = "Assets/lamp.png";
    mesh.material.wettingResponse = .75f;
    mesh.material.water.emplace().rippleStrength = .375f;
    mesh.material.normalScale = 2;
    mesh.material.occlusionStrength = .75f;
    mesh.material.alphaMode = MaterialAlphaMode::Blend;
    mesh.material.alphaCutoff = .4f;
    mesh.material.doubleSided = false;
    mesh.material.textureSampling = {true, TextureAddressMode::Repeat, true, false};
    auto& camera = root.AddComponent<CameraComponent>();
    camera.isPerspective = true;
    camera.nearClip = .25f;
    camera.farClip = 2500.f;
    root.AddComponent<Rigidbody2DComponent>().velocity = {2, -3};
    root.AddComponent<BoxCollider2DComponent>().isTrigger = true;
    root.AddComponent<Rigidbody3DComponent>().velocity = {4, 5, 6};
    root.AddComponent<BoxCollider3DComponent>();
    auto& map = root.AddComponent<TilemapComponent>();
    Check(map.Resize(2, 2) && map.Set(1, 1, 5), "tilemap setup");
    auto& animation = root.AddComponent<AnimationComponent>();
    animation.clip.name = "걷기";
    animation.clip.AddKeyframe({.time = .25f, .position = {1, 2, 3}});
    auto& animator = root.AddComponent<AnimatorComponent>();
    animator.controllerPath = "Assets/Walk.luxanimator";
    animator.parameters = {{"Speed", AnimationParameterType::Float, 1.5}};
    auto& reference = root.AddComponent<SceneReferenceComponent>();
    reference.path = "Scenes/원본.lux";
    reference.baseline = "LuxEngineScene 2 0\n";
    reference.entityMap = {{9, child.GetId()}};
    child.AddComponent<InstanceSourceComponent>() = {root.GetId(), 9};
    auto settings = scene.GetSettings();
    settings.render3D.environmentPath = "Assets/환경.hdr";
    settings.render3D.screenSpaceAntialiasing = true;
    settings.render3D.temporalAntialiasing = true;
    settings.render3D.motionBlurShutter = .65f;
    settings.render3D.temporalSharpness = .55f;
    settings.render3D.rayTracing.shadows = true;
    settings.render3D.rayTracing.waterReflections = true;
    settings.render3D.rayTracing.inheritWaterReflections = false;
    settings.render3D.rayTracing.restirIndirect = true;
    settings.render3D.rayTracing.maxBounces = 3;
    settings.render3D.rayTracing.temporalRestir = false;
    settings.render3D.rayTracing.denoiser = true;
    settings.render3D.gtaoRadius = 1.25f;
    settings.render3D.contactShadowDistance = .5f;
    settings.render3D.hierarchicalReflections = true;
    settings.render3D.bloomIntensity = .25f;
    settings.render3D.vignette = .15f;
    settings.render3D.filmGrain = .125f;
    settings.render3D.chromaticAberration = 2;
    settings.render3D.lensDistortion = -.1f;
    settings.render3D.lensFlareStrength = .2f;
    settings.render3D.physicallyBasedBloom = true;
    settings.render3D.apertureBlades = 7;
    settings.render3D.physicalCamera = {true, true, 400, .02f, 2.8f, 18, 320};
    settings.render3D.metering = {.2f, .8f, -2, 7, 1, 4, .25f};
    settings.render3D.physicalCamera.autofocusSpeed = 3;
    settings.render3D.colorGrade.temperatureK = 5800;
    settings.render3D.colorGrade.shadows = {.01f, 0, -.02f};
    settings.render3D.secondaryColorGradingLut = "Assets/dusk.cube";
    settings.render3D.colorGradingMix = .75f;
    settings.render3D.bloomRadius = 1.5f;
    PostProcessVolume global;
    global.global = true;
    global.compensationEV = 1.f;
    PostProcessVolume indoor;
    indoor.compensationEV = 3.f;
    indoor.halfExtent = {2, 2, 2};
    indoor.blendDistance = 2.f;
    indoor.priority = 1;
    settings.render3D.postVolumes = {indoor, global};
    settings.render3D.localExposure = .4f;
    settings.render3D.autoExposure = true;
    settings.render3D.colorGradingLut = "Assets/noon.cube";
    settings.render3D.depthOfFieldRadius = 3;
    settings.render3D.dynamicAtmosphere = true;
    settings.render3D.windVelocity = {7, -2};
    settings.render3D.cloudCoverage = .55f;
    settings.render3D.surfaceWetness = .35f;
    settings.render3D.fog.density = .0625f;
    settings.render3D.fog.baseHeight = 1000000000.25;
    settings.render3D.fog.rayTracedShadows = true;
    settings.render3D.fog.historyWeight = .75f;
    settings.render3D.fog.multipleScattering = .25f;
    settings.render3D.fog.densityVariation = .5f;
    settings.render3D.fog.volumes.push_back({{1000000000.125, 5, -7}, 9.f, .0625f});
    settings.render3D.virtualShadows = true;
    settings.render3D.waterReflection = {"Assets/lakeside.hdr", -112, 4, 256, true};
    settings.render3D.radianceCascades = {.5f, 4};
    Check(scene.SetSettings(settings), "render settings setup");
    std::string text;
    Check(scene.SerializeToString(text), "JSON serialization succeeds");
    const auto json = Json::parse(text);
    Check(json.at("format") == "LuxEngine.Scene" && json.at("version") == 1,
          "explicit scene schema");
    Check(json["entities"][0]["components"]["transform"]["position"][0] == 1.25,
          "named typed transform field");
    Check(json["entities"][0]["components"]["camera"]["near_clip"] == .25 &&
              json["entities"][0]["components"]["camera"]["far_clip"] == 2500,
          "camera clipping settings are saved as named numeric fields");
    Check(json["settings"]["render3d"]["mode"] == 1, "new scenes save the PBR renderer");
    auto legacyJson = json;
    legacyJson["settings"]["render3d"]["mode"] = 0;
    legacyJson["settings"]["render3d"]["tone_mapping"] = false;
    legacyJson["settings"]["render3d"]["shadow_resolution"] = 4096;
    legacyJson["settings"]["render3d"].erase("screen_space_antialiasing");
    legacyJson["settings"]["render3d"].erase("temporal_antialiasing");
    legacyJson["settings"]["render3d"].erase("ray_tracing");
    legacyJson["settings"]["render3d"].erase("volumetric_fog");
    legacyJson["settings"]["render3d"].erase("virtual_shadows");
    legacyJson["settings"]["render3d"].erase("water_reflection");
    legacyJson["settings"]["render3d"].erase("radiance_cascades");
    Scene migrated;
    Check(migrated.DeserializeFromString(legacyJson.dump()), "older render mode loads");
    const auto& migratedRender = migrated.GetSettings().render3D;
    Check(migratedRender.mode == Render3DMode::Pbr && !migratedRender.toneMapping &&
              migratedRender.shadowResolution == 4096 &&
              migratedRender.environmentPath == settings.render3D.environmentPath &&
              !migratedRender.rayTracing.Enabled() && migratedRender.fog.density == 0 &&
              !migratedRender.screenSpaceAntialiasing && !migratedRender.temporalAntialiasing,
          "old scenes render as PBR and preserve their authored controls");
    std::string migratedText;
    Check(migrated.SerializeToString(migratedText) &&
              Json::parse(migratedText)["settings"]["render3d"]["mode"] == 1,
          "saving an old scene writes the canonical PBR mode");

    auto previousRayJson = json;
    previousRayJson["settings"]["render3d"]["ray_tracing"].erase("water_reflections");
    previousRayJson["settings"]["render3d"]["ray_tracing"].erase("inherit_water_reflections");
    previousRayJson["settings"]["render3d"]["water_reflection"].erase("temporal_antialiasing");
    Scene previousRayScene;
    Check(previousRayScene.DeserializeFromString(previousRayJson.dump()) &&
              previousRayScene.GetSettings().render3D.rayTracing.shadows &&
              !previousRayScene.GetSettings().render3D.rayTracing.waterReflections &&
              previousRayScene.GetSettings().render3D.rayTracing.inheritWaterReflections &&
              !previousRayScene.GetSettings().render3D.waterReflection.temporalAntialiasing,
          "legacy ray tracing blocks retain the prior water reflection defaults");

    Scene restored;
    const auto emptySceneInstance = restored.GetRenderInstanceId(root.GetId());
    Check(restored.DeserializeFromString(text), "all component types load");
    Check(restored.GetRenderInstanceId(root.GetId()) != scene.GetRenderInstanceId(root.GetId()) &&
              restored.GetRenderInstanceId(root.GetId()) != emptySceneInstance,
          "a loaded scene cannot reuse another scene or session's motion history");
    const auto& render = restored.GetSettings().render3D;
    Check(render.colorGrade == settings.render3D.colorGrade &&
              render.metering == settings.render3D.metering &&
              render.secondaryColorGradingLut == "Assets/dusk.cube" &&
              render.colorGradingMix == .75f &&
              render.postVolumes == settings.render3D.postVolumes && render.bloomRadius == 1.5f,
          "two grading LUTs, histogram, color controls and local volumes survive a round trip");
    auto nearVolume = render, edgeVolume = render, distantVolume = render;
    ApplyPostProcessVolumes(nearVolume, {0, 0, 0});
    ApplyPostProcessVolumes(edgeVolume, {3, 0, 0});
    ApplyPostProcessVolumes(distantVolume, {8, 0, 0});
    Check(nearVolume.metering.compensationEV == 3.f && edgeVolume.metering.compensationEV == 2.f &&
              distantVolume.metering.compensationEV == 1.f,
          "indoor photographic overrides blend into global camera settings in priority order");
    Check(render.vignette == .15f && render.filmGrain == .125f && render.chromaticAberration == 2 &&
              render.lensDistortion == -.1f && render.lensFlareStrength == .2f,
          "optical settings survive scene serialization");
    Check(render.gtaoRadius == 1.25f && render.contactShadowDistance == .5f &&
              render.hierarchicalReflections && render.bloomIntensity == .25f &&
              render.physicalCamera == settings.render3D.physicalCamera &&
              render.physicallyBasedBloom && render.apertureBlades == 7 &&
              render.localExposure == .4f && render.autoExposure &&
              render.colorGradingLut == "Assets/noon.cube" && render.depthOfFieldRadius == 3 &&
              render.dynamicAtmosphere && render.windVelocity.y == -2 &&
              render.cloudCoverage == .55f && !render.rayTracing.temporalRestir &&
              render.rayTracing.denoiser,
          "authored visual settings survive scene serialization");
    Check(render.screenSpaceAntialiasing && render.temporalAntialiasing &&
              render.motionBlurShutter == .65f && render.temporalSharpness == .55f &&
              render.rayTracing.waterReflections && !render.rayTracing.inheritWaterReflections &&
              render.waterReflection.temporalAntialiasing,
          "antialiasing and water reflection options survive a save and reload");
    Check(render.rayTracing.shadows && render.rayTracing.maxBounces == 3 &&
              render.fog.density == .0625f && render.fog.baseHeight == 1000000000.25 &&
              render.fog.rayTracedShadows && render.fog.historyWeight == .75f &&
              render.fog.multipleScattering == .25f && render.fog.densityVariation == .5f &&
              render.fog.volumes == settings.render3D.fog.volumes && render.virtualShadows &&
              render.rayTracing.restirIndirect && render.waterReflection.rotation == -112 &&
              render.waterReflection.environmentPath == "Assets/lakeside.hdr" &&
              render.waterReflection.faceSize == 256 && render.radianceCascades.strength == .5f,
          "ray tracing and volume settings survive a save and reload");
    std::string second;
    Check(restored.SerializeToString(second) && second == text, "deterministic lossless roundtrip");
    const auto& lamp = restored.GetComponent<MeshRendererComponent>(root.GetId()).material;
    Check(lamp.wettingResponse == .75f && lamp.water && lamp.water->rippleStrength == .375f &&
              render.surfaceWetness == .35f,
          "water ripples and surface wetness survive a scene round trip");
    Check(lamp.emissive.x == 3 && lamp.emissive.y == .25 && lamp.overrideEmissive &&
              lamp.emissiveTexture == "Assets/lamp.png" && lamp.parallaxDepth == .04f &&
              lamp.heightTexture == "Assets/gravel-height.png" && lamp.terrainLayer &&
              lamp.terrainLayer->heightTexture == "Assets/grass-height.png" &&
              lamp.terrainLayer->heightBlend == .8f,
          "HDR emissive color and texture survive scene serialization");
    auto zeroEmissionJson = json;
    zeroEmissionJson["entities"][0]["components"]["mesh"]["emissive"] = {0, 0, 0};
    Scene zeroEmissionScene;
    Check(zeroEmissionScene.DeserializeFromString(zeroEmissionJson.dump()) &&
              zeroEmissionScene.GetComponent<MeshRendererComponent>(root.GetId())
                  .material.overrideEmissive &&
              zeroEmissionScene.SerializeToString(second) &&
              Json::parse(second)["entities"][0]["components"]["mesh"]["emissive"] ==
                  Json::array({0, 0, 0}),
          "an explicit black emissive override survives serialization");
    const auto& loadedCamera = restored.GetComponent<CameraComponent>(root.GetId());
    Check(loadedCamera.nearClip == .25f && loadedCamera.farClip == 2500.f,
          "camera clipping settings survive scene roundtrip");
    auto previousCameraJson = json;
    previousCameraJson["entities"][0]["components"]["camera"].erase("near_clip");
    previousCameraJson["entities"][0]["components"]["camera"].erase("far_clip");
    Scene previousCameraScene;
    Check(previousCameraScene.DeserializeFromString(previousCameraJson.dump()) &&
              previousCameraScene.GetComponent<CameraComponent>(root.GetId()).nearClip == .1f &&
              previousCameraScene.GetComponent<CameraComponent>(root.GetId()).farClip == 1000.f,
          "scenes saved before camera clip settings retain the original projection defaults");
    Check(restored.GetComponent<InstanceSourceComponent>(child.GetId()).sourceEntity == 9,
          "scene instance identity survives");
    Entity retained(root.GetId(), &restored);
    const auto reject = [&](const std::string& invalid) {
        Check(!restored.DeserializeFromString(invalid), "invalid JSON is rejected");
        std::string after;
        Check(retained.IsValid() && restored.SerializeToString(after) && after == text,
              "failed load preserves scene, IDs, and live handles");
    };
    const auto mutate = [&](auto fn) {
        auto bad = json;
        fn(bad);
        reject(bad.dump());
    };

    auto legacySpriteJson = json;
    legacySpriteJson["entities"][0]["components"]["sprite"] = {{"color", {.1, .2, .3, .4}}};
    Scene legacySpriteScene;
    Check(legacySpriteScene.DeserializeFromString(legacySpriteJson.dump()), "legacy sprite loads");
    const auto& legacySprite =
        legacySpriteScene.GetComponent<SpriteRendererComponent>(root.GetId());
    Check(legacySprite.texturePath.empty() && legacySprite.frame == 0 &&
              legacySprite.columns == 1 && legacySprite.rows == 1,
          "legacy sprite retains its untextured defaults");
    for (const auto* key : {"columns", "rows"})
        for (const auto& invalid : {Json(0), Json(-1), Json(4097), Json(4294967297ull), Json(2.5)})
            mutate([&](auto& j) { j["entities"][0]["components"]["sprite"][key] = invalid; });
    for (const auto& invalid : {Json(4), Json(-1), Json(4294967297ull), Json(1.5)})
        mutate([&](auto& j) { j["entities"][0]["components"]["sprite"]["frame"] = invalid; });
    sprite.frame = 4;
    Check(!scene.SerializeToString(second), "out-of-range textured sprite frame cannot be saved");
    sprite.frame = 3;

    animation.speed = std::numeric_limits<double>::infinity();
    Check(!scene.SerializeToString(second), "non-finite clip playback speed cannot be saved");
    animation.speed = 1;
    animator.parameters.resize(257, animator.parameters.front());
    Check(!scene.SerializeToString(second), "too many animator parameters cannot be saved");
    animator.parameters.resize(1);
    animator.parameters.front().type = static_cast<AnimationParameterType>(4);
    Check(!scene.SerializeToString(second), "unknown animator parameter type cannot be saved");
    animator.parameters.front().type = AnimationParameterType::Float;
    mutate([](auto& j) { j["entities"][0]["components"]["animation"]["speed"] = nullptr; });
    const auto badClip = [&](const char* key, const Json& value) {
        mutate([&](auto& j) {
            j["entities"][0]["components"]["animation"]["clip_data"][key] = value;
        });
    };
    badClip("wrap", 1.5);
    badClip("columns", 4294967297ull);
    badClip("tracks", nullptr);
    badClip("events", Json::object());
    badClip("model", std::string("hero") + '\0' + ".fbx");
    mutate(
        [](auto& j) { j["entities"][0]["components"]["animator"]["parameters"] = Json::object(); });
    for (const auto& invalid : {Json(4), Json(-1), Json(4294967297ull), Json(1.5)})
        mutate([&](auto& j) {
            j["entities"][0]["components"]["animator"]["parameters"][0]["type"] = invalid;
        });
    mutate([](auto& j) {
        j["entities"][0]["components"]["animator"]["parameters"][0]["value"] = nullptr;
    });

    for (const auto* key : {"alpha_mode", "alpha_cutoff", "normal_scale", "occlusion_strength"})
        mutate([key](auto& j) { j["entities"][0]["components"]["mesh"][key] = -1; });
    mutate([](auto& j) { j["entities"][0]["components"]["mesh"]["alpha_mode"] = 3; });
    for (const auto near : {0.0, -1.0, 2500.0, 3000.0})
        mutate([near](auto& j) { j["entities"][0]["components"]["camera"]["near_clip"] = near; });
    mutate([](auto& j) { j["entities"][0]["components"]["camera"]["far_clip"] = .1; });
    mutate([](auto& j) { j["entities"][0]["components"]["camera"]["far_clip"] = "1000"; });
    mutate([](auto& j) { j["entities"][0]["components"]["camera"]["near_clip"] = nullptr; });
    const auto validFar = camera.farClip;
    camera.farClip = std::numeric_limits<float>::infinity();
    Check(!scene.SerializeToString(second), "non-finite camera clipping values cannot be saved");
    camera.farClip = validFar;
    const auto validNear = camera.nearClip;
    camera.nearClip = 1e20f;
    camera.farClip = 1e21f;
    Check(scene.SerializeToString(second), "large representable camera clip ranges can be saved");
    camera.farClip = std::numeric_limits<float>::max();
    camera.nearClip = std::nextafter(camera.farClip, 0.0f);
    Check(!scene.SerializeToString(second),
          "unrepresentable perspective clip matrices cannot be saved");
    camera.nearClip = validNear;
    camera.farClip = validFar;
    mutate([](auto& j) {
        const float far = std::numeric_limits<float>::max();
        j["entities"][0]["components"]["camera"]["near_clip"] = std::nextafter(far, 0.0f);
        j["entities"][0]["components"]["camera"]["far_clip"] = far;
    });
    mutate([](auto& j) { j["entities"][0]["components"]["mesh"]["sampling"]["address"] = 2; });
    mutate([](auto& j) { j["entities"][0]["components"]["mesh"]["sampling"]["mipmaps"] = 1; });
    mutate([](auto& j) { j["entities"][0]["components"]["mesh"]["double_sided"] = 1; });
    mutate([](auto& j) {
        j["entities"][0]["components"]["mesh"]["normal_texture"] = std::string(4097, 'x');
    });
    mutate([](auto& j) { j["version"] = 2; });
    mutate([](auto& j) { j["version"] = true; });
    mutate([](auto& j) { j["entities"][0]["id"] = 1.5; });
    mutate([](auto& j) { j["entities"][0]["id"] = -1; });
    mutate([](auto& j) { j["entities"][0]["id"] = 4294967297ull; });
    mutate([](auto& j) { j["entities"][1]["id"] = j["entities"][0]["id"]; });
    mutate([](auto& j) { j["entities"][0]["components"]["future_component"] = Json::object(); });
    mutate([](auto& j) {
        j["entities"][0]["components"]["transform"]["scale"] = Json::array({1, 2});
    });
    mutate([](auto& j) { j["settings"]["override_gravity"] = 1; });
    mutate([](auto& j) { j["entities"][0]["components"]["tilemap"]["tiles"][0] = 256; });
    mutate(
        [](auto& j) { j["entities"][0]["components"]["animation"]["keyframes"][0]["time"] = -1; });
    mutate([](auto& j) {
        j["entities"][0]["components"]["hierarchy"]["parent"] = j["entities"][1]["id"];
    });
    reject("{\"format\":\"LuxEngine.Scene\",\"format\":\"LuxEngine.Scene\"}");
    const auto withDepth = [&](size_t depth) {
        return text.substr(0, text.find_last_of('}')) + ",\"extra\":" + std::string(depth, '[') +
               "0" + std::string(depth, ']') + "}";
    };
    Scene depthBoundary;
    Check(depthBoundary.DeserializeFromString(withDepth(63)), "values at JSON depth 64 are valid");
    reject(withDepth(64));
    const auto escapedDuplicate = "{\"f\\u006frmat\":\"LuxEngine.Scene\"," + text.substr(1);
    reject(escapedDuplicate);
    reject(text + " trailing");
    reject(std::string("{\"deep\":") + std::string(100, '[') + "0" + std::string(100, ']') + "}");
    for (int version : {1, 2}) {
        Scene legacyCamera;
        const auto source = "LuxEngineScene " + std::to_string(version) + " 1\n" +
                            (version == 2 ? "1\n" : "") + "0\n0\n0\n0\n1 1 1 60 10\n0\n0\n0\n0\n" +
                            (version == 2 ? "0\n0\n" : "");
        Check(legacyCamera.DeserializeFromString(source) &&
                  legacyCamera.GetComponent<CameraComponent>(1).farClip == 1000.0,
              "legacy text cameras retain their original clipping defaults");
    }
    const std::string legacySpriteV3 =
        "LuxEngineScene 3 1\n7\n1 \"Legacy\"\n1 0 0 0 0 0 0 1 1 1\n"
        "1 0.2 0.4 0.6 0.8 \"Assets/한글.png\"\n0\n0\n0\n0\n0\n0\n0\n0\n";
    Scene texturedLegacy;
    Check(texturedLegacy.DeserializeFromString(legacySpriteV3), "textured legacy v3 reads");
    const auto& oldSprite = texturedLegacy.GetComponent<SpriteRendererComponent>(7);
    Check(oldSprite.texturePath == "Assets/한글.png" && oldSprite.columns == 1 &&
              oldSprite.rows == 1 && oldSprite.frame == 0,
          "textured legacy v3 keeps its texture and upgrades atlas defaults");
    auto escapingSprite = legacySpriteV3;
    escapingSprite.replace(escapingSprite.find("Assets/"), 7, "../");
    const auto oldSpriteEntity = texturedLegacy.GetEntities().front();
    Check(!texturedLegacy.DeserializeFromString(escapingSprite) && oldSpriteEntity.IsValid() &&
              oldSprite.texturePath == "Assets/한글.png",
          "legacy v3 rejects a texture outside its root without changing the live scene");
    Check(texturedLegacy.SerializeToString(second) &&
              Json::parse(second)["entities"][0]["components"]["sprite"]["texture"] ==
                  "Assets/한글.png",
          "textured legacy v3 migrates to JSON without losing its texture");

    Scene old;
    Check(old.DeserializeFromString("LuxEngineScene 1 0\n"), "legacy v1 reads");
    Check(old.DeserializeFromString("LuxEngineScene 2 0\n"), "legacy v2 reads");
    Check(old.SerializeToString(second) && Json::parse(second).at("format") == "LuxEngine.Scene",
          "legacy scene next save upgrades to JSON");
}
} // namespace

int main() {
    try {
        MaterialSamplingRoundTrip();
        SceneInputIntegrity();
        EntityIdWatermark();
        PhysicsSaveValidation();
        RenderOptionsRoundTrip();
        PointLightRoundTrip();
        LocalLightRoundTrip();
        PointLightHierarchy();
        SceneRenderViewMatchesScene();
        Test();
        CharacterCollisionValidation();
        CapsuleValidation();
        TerrainValidation();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
