#include <LuxEditor/App/EditorWindow.hpp>
#include <LuxEditor/Viewport/EngineSceneRenderer.hpp>
#include <LuxEditor/Viewport/GameViewport.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Renderer/RHI/GpuDevice.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <LuxUI/Widgets.hpp>
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace LuxEditor;
using namespace LuxEngine;

void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

LuxUI::Image Render(EngineSceneRenderer& renderer, Scene& scene) {
    LuxUI::Image image;
    const bool rendered = renderer.RenderGame(scene, 640, 320, image);
    Check(rendered, renderer.LastError().toUtf8().constData());
    Check(!image.isNull() && image.width() == 640 && image.height() == 320,
          "Game View GPU readback returned invalid dimensions");
    return image;
}

bool Red(const LuxUI::Image& image, int x, int y) {
    const auto color = image.pixelColor(x, y);
    return color.red() > 20 && color.red() > color.green() * 3 && color.red() > color.blue() * 3;
}

bool Blue(const LuxUI::Image& image, int x, int y) {
    const auto color = image.pixelColor(x, y);
    return color.blue() > 20 && color.blue() > color.green() * 3 && color.blue() > color.red() * 3;
}

void SetUpOverlappingTilesAndSprite(Scene& scene) {
    scene.CreateEntity("Camera").AddComponent<CameraComponent>().orthoSize = 2;
    auto sprite = scene.CreateEntity("Red sprite");
    sprite.GetComponent<TransformComponent>().position.z = -1;
    sprite.AddComponent<SpriteRendererComponent>().color = {1, 0, 0, 1};
    auto tilemap = scene.CreateEntity("Tilemap");
    tilemap.GetComponent<TransformComponent>().position = {-.5, -.5, 1};
    auto& map = tilemap.AddComponent<TilemapComponent>();
    map.width = 1;
    map.height = 1;
    map.tileSize = 1;
    map.tiles = {1};
}

void CheckSpriteAboveTilemap(const LuxUI::Image& image) {
    Check(!image.isNull() && Red(image, image.width() / 2, image.height() / 2),
          "Game View must draw sprites in front of tilemaps even at a lower Z");
}

void SoftwareTilemapLayering() {
    qputenv("LUX_EDITOR_SOFTWARE_VIEWPORT", "1");
    Scene scene;
    SetUpOverlappingTilesAndSprite(scene);
    GameViewport view;
    view.resize(320, 160);
    view.SetScene(&scene);
    CheckSpriteAboveTilemap(view.grab().toImage());
}

void SoftwareSpriteTexture() {
    LuxUI::TemporaryDir assets;
    Check(assets.isValid(), "the software sprite asset directory exists");
    const auto path = assets.filePath(LUX_UI_TEXT("sprite-atlas.png"));
    LuxUI::Image atlas(4, 2, LuxUI::Image::Format_RGBA8888);
    atlas.fill(LuxUI::Color(255, 0, 0));
    for (int y = 0; y < atlas.height(); ++y)
        for (int x = 2; x < atlas.width(); ++x)
            atlas.setPixelColor(x, y, LuxUI::Color(0, 0, 255));
    Check(atlas.save(path, "PNG"), "the software sprite atlas saves");

    Scene scene;
    scene.CreateEntity("Camera").AddComponent<CameraComponent>().orthoSize = 2;
    auto sprite = scene.CreateEntity("Selected atlas frame");
    auto& properties = sprite.AddComponent<SpriteRendererComponent>();
    properties.texturePath = path.toUtf8().toStdString();
    properties.columns = 2;
    properties.frame = 1;
    auto settings = scene.GetSettings();
    settings.exposure = .5;
    Check(scene.SetSettings(settings), "software sprite exposure configures");
    GameViewport view;
    view.resize(320, 160);
    view.SetScene(&scene);
    const auto image = view.grab().toImage();
    const auto pixel = image.pixelColor(image.width() / 2, image.height() / 2);
    Check(!image.isNull() && pixel.red() < 3 && pixel.green() < 3 && pixel.blue() >= 125 &&
              pixel.blue() <= 130,
          "software Game View selects the atlas frame and applies exposure");
    properties.frame = 2;
    const auto invalid = view.grab().toImage();
    Check(!Blue(invalid, invalid.width() / 2, invalid.height() / 2),
          "software Game View skips an out-of-range atlas frame");
}

size_t RedPixels(const LuxUI::Image& image) {
    size_t count = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            count += Red(image, x, y);
    return count;
}

void Primary2D(EngineSceneRenderer& renderer) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.clearColor = {.02f, .03f, .04f, 1};
    Check(scene.SetSettings(settings), "2D GPU fixture settings are invalid");
    auto inactive = scene.CreateEntity("Inactive camera");
    inactive.AddComponent<CameraComponent>().isPrimary = false;
    auto rig = scene.CreateEntity("Camera rig");
    rig.GetComponent<TransformComponent>().position = {2, -1, 0};
    auto camera = scene.CreateEntity("Primary camera");
    camera.GetComponent<TransformComponent>().position = {10, 3, 0};
    camera.AddComponent<CameraComponent>().orthoSize = 2;
    Check(scene.SetParent(camera.GetId(), rig.GetId(), false), "2D camera parenting failed");
    auto red = scene.CreateEntity("Red center");
    red.GetComponent<TransformComponent>().position = {12, 2, 0};
    red.AddComponent<SpriteRendererComponent>().color = {1, 0, 0, 1};
    auto blue = scene.CreateEntity("Blue right marker");
    blue.GetComponent<TransformComponent>().position = {13, 2, 0};
    blue.GetComponent<TransformComponent>().scale = {.25f, .25f, 1};
    blue.AddComponent<SpriteRendererComponent>().color = {0, 0, 1, 1};
    auto image = Render(renderer, scene);
    Check(Red(image, 320, 160) && Blue(image, 400, 160),
          "GPU Game View ignored the primary 2D camera, parent transform or orthographic size");
    camera.GetComponent<TransformComponent>().rotation.z = ToRadians(90.f);
    image = Render(renderer, scene);
    Check(Red(image, 320, 160) && Blue(image, 320, 240) && !Blue(image, 400, 160),
          "GPU Game View ignored 2D camera rotation");
    camera.GetComponent<TransformComponent>().rotation.z = 0;
    rig.GetComponent<TransformComponent>().position = {4, -2, 0};
    image = Render(renderer, scene);
    Check(Red(image, 160, 80) && Blue(image, 240, 80) && !Red(image, 320, 160),
          "GPU Game View retained a stale 2D camera after its parent moved");
}

void PointLightView(EngineSceneRenderer& renderer) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.render3D.sun.intensity = 0;
    settings.render3D.environmentIntensity = 0;
    settings.render3D.imageBasedLighting = false;
    settings.render3D.shadows = false;
    Check(scene.SetSettings(settings), "point light settings");
    auto camera = scene.CreateEntity("Camera");
    camera.GetComponent<TransformComponent>().position.z = 4;
    camera.AddComponent<CameraComponent>().isPerspective = true;
    scene.CreateEntity("Receiver").AddComponent<MeshRendererComponent>();
    auto lamp = scene.CreateEntity("Red light");
    lamp.GetComponent<TransformComponent>().position.z = 2;
    auto& source = lamp.AddComponent<PointLightComponent>();
    source.color = {1, 0, 0};
    source.intensity = 6;
    Check(Red(Render(renderer, scene), 320, 160), "game view renders an authored point light");
    LuxUI::Image image;
    const auto view = ResolveGameViewCamera(scene, 640, 320).camera3D;
    Check(renderer.Render3D(scene, 640, 320, {}, .65, -.48, 22, image, nullptr, &view) &&
              Red(image, 320, 160),
          "scene view renders the same light");
    source.enabled = false;
    Check(!Red(Render(renderer, scene), 320, 160), "disabled light clears the previous frame");
    source.enabled = true;
    source.color = {0, 0, 1};
    Check(Blue(Render(renderer, scene), 320, 160), "light color edits apply on the next frame");
}

void CameraCut(EngineSceneRenderer& renderer) {
    Scene scene;
    auto settings = scene.GetSettings();
    auto& render = settings.render3D;
    render.imageBasedLighting = render.shadows = render.toneMapping = false;
    render.sun.intensity = 0;
    render.motionBlurShutter = 1;
    Check(scene.SetSettings(settings), "Game View camera cut settings");
    auto a = scene.CreateEntity("A");
    auto b = scene.CreateEntity("B");
    a.AddComponent<CameraComponent>().isPerspective = true;
    b.AddComponent<CameraComponent>().isPerspective = true;
    a.GetComponent<TransformComponent>().position = {-.35, 0, 3};
    b.GetComponent<TransformComponent>().position = {0, 0, 3};
    b.GetComponent<CameraComponent>().isPrimary = false;
    auto face = scene.CreateEntity("Red");
    face.GetComponent<TransformComponent>().scale = {.5, .5, .5};
    auto& red = face.AddComponent<MeshRendererComponent>().material;
    red.albedoColor = {1, 0, 0, 1};
    red.emissive = {1, 0, 0};
    auto back = scene.CreateEntity("Blue");
    back.GetComponent<TransformComponent>().position.z = -1;
    back.GetComponent<TransformComponent>().scale = {10, 10, .1};
    auto& blue = back.AddComponent<MeshRendererComponent>().material;
    blue.albedoColor = {0, 0, 1, 1};
    blue.emissive = {0, 0, 1};
    Render(renderer, scene);
    a.GetComponent<CameraComponent>().isPrimary = false;
    b.GetComponent<CameraComponent>().isPrimary = true;
    const auto cut = Render(renderer, scene);
    const auto steady = Render(renderer, scene);
    Check(Red(steady, 320, 160), "camera cut red foreground");
    Check(Blue(steady, 220, 160), "camera cut blue background");
    for (int x = 0; x < steady.width(); ++x)
        Check(std::abs(cut.pixelColor(x, 160).red() - steady.pixelColor(x, 160).red()) <= 15,
              "Game View camera cut must not blur the previous camera into the new one");
}

void Primary3D(EngineSceneRenderer& renderer) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.clearColor = {.02f, .03f, .04f, 1};
    settings.render3D.imageBasedLighting = false;
    settings.render3D.shadows = false;
    Check(scene.SetSettings(settings), "3D GPU fixture settings are invalid");
    auto inactive = scene.CreateEntity("Inactive camera");
    auto& inactiveSettings = inactive.AddComponent<CameraComponent>();
    inactiveSettings.isPrimary = false;
    inactiveSettings.isPerspective = true;
    auto rig = scene.CreateEntity("Camera rig");
    rig.GetComponent<TransformComponent>().position = {3, 2, -1};
    auto camera = scene.CreateEntity("Primary camera");
    camera.GetComponent<TransformComponent>().position = {0, 0, 6};
    auto& cameraSettings = camera.AddComponent<CameraComponent>();
    cameraSettings.isPerspective = true;
    cameraSettings.fov = 70;
    Check(scene.SetParent(camera.GetId(), rig.GetId(), false), "3D camera parenting failed");
    auto red = scene.CreateEntity("Red center");
    red.GetComponent<TransformComponent>().position = {3, 2, 0};
    red.GetComponent<TransformComponent>().scale = {2, 2, 2};
    red.AddComponent<MeshRendererComponent>().material.albedoColor = {1, 0, 0, 1};
    auto green = scene.CreateEntity("Orientation guard");
    green.GetComponent<TransformComponent>().position = {3, 2, 10};
    green.AddComponent<MeshRendererComponent>().material.albedoColor = {0, 1, 0, 1};
    auto image = Render(renderer, scene);
    Check(Red(image, 320, 160),
          "GPU Game View ignored the primary perspective camera or its parent position");
    cameraSettings.farClip = 2;
    Check(!Red(Render(renderer, scene), 320, 160), "GPU Game View ignored the camera far plane");
    cameraSettings.farClip = 100;
    cameraSettings.nearClip = 8;
    Check(!Red(Render(renderer, scene), 320, 160), "GPU Game View ignored the camera near plane");
    cameraSettings.nearClip = .1f;
    cameraSettings.fov = 40;
    const auto narrow = RedPixels(Render(renderer, scene));
    cameraSettings.fov = 100;
    image = Render(renderer, scene);
    Check(narrow > RedPixels(image) * 2, "GPU Game View did not update the camera FOV");
    const auto sceneCamera = ResolveGameViewCamera(scene, 640, 320).camera3D;
    LuxUI::Image editorImage;
    Check(
        renderer.Render3D(scene, 640, 320, {}, .65, -.48, 22, editorImage, nullptr, &sceneCamera) &&
            Red(editorImage, 320, 160) &&
            std::abs(static_cast<double>(RedPixels(editorImage)) - RedPixels(image)) < 20,
        "GPU Scene View camera override disagreed with the primary camera projection");
    cameraSettings.fov = 70;
    rig.GetComponent<TransformComponent>().rotation.y = ToRadians(90.f);
    red.GetComponent<TransformComponent>().position = {3, 2, -1};
    green.GetComponent<TransformComponent>().position = {3, 2, 2};
    image = Render(renderer, scene);
    Check(Red(image, 320, 160),
          "GPU Game View ignored the camera rig rotation or retained the editor camera");
    red.GetComponent<TransformComponent>().position.y += 4;
    image = Render(renderer, scene);
    Check(!Red(image, 320, 160), "GPU Game View returned a stale frame after the scene changed");
}

void MigratedScenePbr(EngineSceneRenderer& renderer) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.render3D.mode = Render3DMode::Legacy;
    settings.render3D.shadows = false;
    settings.render3D.imageBasedLighting = false;
    settings.render3D.sun.intensity = 0;
    settings.render3D.environmentColor = {.25, .25, .25};
    settings.render3D.toneMapping = false;
    settings.exposure = .5f;
    Check(scene.SetSettings(settings), "old scene render settings can be applied");
    auto cube = scene.CreateEntity("White test cube");
    cube.AddComponent<MeshRendererComponent>();
    auto eye = scene.CreateEntity("Camera");
    eye.GetComponent<TransformComponent>().position.z = 6;
    eye.AddComponent<CameraComponent>().isPerspective = true;

    const auto game = Render(renderer, scene);
    LuxUI::Image view;
    const auto camera = ResolveGameViewCamera(scene, 640, 320).camera3D;
    Check(renderer.Render3D(scene, 640, 320, {}, .65, -.48, 22, view, nullptr, &camera),
          "migrated scene renders in the 3D viewport");
    // .25 linear ambient * .5 exposure = .125 linear, encoded once to 99 in sRGB.
    for (const auto* image : std::array<const LuxUI::Image*, 2>{&game, &view}) {
        const auto pixel = image->pixelColor(320, 160);
        Check(std::abs(pixel.red() - 99) <= 2 && std::abs(pixel.green() - 99) <= 2 &&
                  std::abs(pixel.blue() - 99) <= 2,
              "the migrated scene applies the same HDR exposure in both editor views");
    }
}

void DepthFallback(EngineSceneRenderer& renderer) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.render3D.imageBasedLighting = false;
    settings.render3D.shadows = false;
    Check(scene.SetSettings(settings), "depth fixture render settings");
    auto cube = scene.CreateEntity("Red cube");
    cube.AddComponent<MeshRendererComponent>().material.albedoColor = {1, 0, 0, 1};
    const auto original = RedPixels(Render(renderer, scene));
    Check(original > 0, "fallback camera sees the cube at the origin");
    for (const double z : {-1000., 1000.}) {
        cube.GetComponent<TransformComponent>().position.z = z;
        Check(RedPixels(Render(renderer, scene)) == original,
              "fallback camera frames a mesh independently of its world depth");
    }
}

void DistinctScenePoses(EngineSceneRenderer& renderer) {
    std::string error;
    const auto model = ModelAsset::LoadFbx(LUX_FBX_ANIMATED_FIXTURE, error);
    Check(bool(model), error.c_str());
    Scene first, second;
    for (auto* scene : {&first, &second}) {
        auto settings = scene->GetSettings();
        settings.render3D.imageBasedLighting = false;
        settings.render3D.shadows = false;
        Check(scene->SetSettings(settings), "pose fixture render settings");
        auto entity = scene->CreateEntity("Animated triangle");
        auto& mesh = entity.AddComponent<MeshRendererComponent>();
        mesh.meshPath = LUX_FBX_ANIMATED_FIXTURE;
        mesh.modelSubmesh = 0;
        mesh.material.albedoColor = {1, 0, 0, 1};
        auto& pose = entity.AddComponent<ModelAnimationComponent>();
        pose.modelPath = mesh.meshPath;
        pose.mixedPose = CreateRef<ModelPose>();
        pose.poseRevision = 1;
        Check(model->Evaluate(scene == &first ? 0 : 1, 0, *pose.mixedPose, error), error.c_str());
        auto camera = scene->CreateEntity("Camera");
        camera.GetComponent<TransformComponent>().position.z = 6;
        camera.AddComponent<CameraComponent>().isPerspective = true;
    }
    const auto previous = Render(renderer, first);
    const auto current = Render(renderer, second);
    Check(RedPixels(previous) > 0 && RedPixels(current) > 0 && current != previous &&
              Render(renderer, first) == previous,
          "scene-local entity and revision collisions must not reuse another scene's FBX pose");
}

void LargeSceneView(EngineSceneRenderer& renderer) {
    for (const double origin : {0., 1e6, 1e9, 1e12}) {
        Scene scene;
        auto sprite = scene.CreateEntity("Large-world sprite");
        sprite.GetComponent<TransformComponent>().position = {origin, origin, 0};
        sprite.AddComponent<SpriteRendererComponent>().color = {1, 0, 0, 1};
        auto camera = scene.CreateEntity("Primary camera");
        camera.GetComponent<TransformComponent>().position = {origin, origin, 0};
        camera.AddComponent<CameraComponent>().orthoSize = 2;
        LuxUI::Image editorImage;
        const LuxUI::RectF bounds(LuxUI::PointF(origin - 2, origin + 2),
                                  LuxUI::PointF(origin + 2, origin - 2));
        Check(renderer.Render(scene, 128, 128, bounds, editorImage),
              "large-world Scene View GPU frame failed");
        LuxUI::Image gameImage;
        Check(renderer.RenderGame(scene, 128, 128, gameImage),
              "large-world Game View GPU frame failed");
        Check(Red(editorImage, 64, 64) && RedPixels(editorImage) == 1024 &&
                  RedPixels(gameImage) == 1024,
              "Scene View and Game View must preserve a unit sprite at large coordinates");
    }
}

void PausedMaterialRefresh() {
    LuxUI::TemporaryDir assets;
    Check(assets.isValid(), "the paused material asset directory exists");
    const auto path = assets.filePath(LUX_UI_TEXT("paused-material.png"));
    constexpr int dimension = 1024;
    constexpr uint64 materialBytes = uint64{dimension} * dimension * 4;
    LuxUI::Image texture(dimension, dimension, LuxUI::Image::Format_RGBA8888);
    texture.fill(LuxUI::Color(255, 0, 0));
    Check(texture.save(path, "PNG"), "the paused Game View texture saves");

    Scene scene;
    auto settings = scene.GetSettings();
    settings.render3D.imageBasedLighting = false;
    settings.render3D.shadows = false;
    Check(scene.SetSettings(settings), "paused Game View render settings are invalid");
    auto camera = scene.CreateEntity("Fixed Camera");
    camera.AddComponent<CameraComponent>().isPerspective = true;
    camera.GetComponent<TransformComponent>().position.z = 6;
    auto cube = scene.CreateEntity("Textured cube");
    auto& material = cube.AddComponent<MeshRendererComponent>().material;
    material.baseColorTexture = path.toUtf8().toStdString();
    material.textureSampling.mipmaps = true;

    GameViewport view;
    view.resize(320, 160);
    view.SetScene(&scene);
    view.SetPaused(true);
    const auto renderer = view.GetRenderer();
    LuxUI::EventLoop loop;
    unsigned paints = 0;
    bool uploadedOnFirstPaint = false, uploadedOnLaterPaint = false;
    renderer->SetPostSceneHookForTesting([&] {
        const bool uploaded =
            renderer->GetGpuDevice()->GetFrameStats().uploadBytes >= materialBytes;
        if (++paints == 1)
            uploadedOnFirstPaint = uploaded;
        else if (uploaded) {
            uploadedOnLaterPaint = true;
            loop.quit();
        }
    });
    view.show();
    if (!uploadedOnLaterPaint) {
        LuxUI::Timer::singleShot(5000, &loop, &LuxUI::EventLoop::quit);
        loop.exec();
    }
    renderer->SetPostSceneHookForTesting({});

    Check(paints > 1 && !uploadedOnFirstPaint && uploadedOnLaterPaint && view.IsPaused() &&
              renderer->IsReady() && renderer->LastError().isEmpty() &&
              !renderer->HasPendingMaterialTextures(),
          "paused Game View did not automatically repaint after texture preparation");
    const auto rendered = view.grab().toImage();
    Check(!rendered.isNull() && Red(rendered, rendered.width() / 2, rendered.height() / 2),
          "paused Game View did not sample the prepared texture");
    Check(renderer->GetGpuDevice()->GetCounters().validationErrors == 0,
          "paused Game View material upload reported GPU validation errors");
}

void StoppedAndPlaying(LuxUI::Application& app) {
    LuxUI::TemporaryDir settings;
    Check(settings.isValid(), "Game View GPU settings directory is unavailable");
    LuxUI::Settings::setDefaultFormat(LuxUI::Settings::IniFormat);
    LuxUI::Settings::setPath(LuxUI::Settings::IniFormat, LuxUI::Settings::UserScope,
                             settings.path());
    LuxUI::Settings().clear();
    EditorWindow window;
    auto* tabs = window.findChild<LuxUI::TabWidget*>(LUX_UI_TEXT("sceneGameViews"));
    auto* view =
        static_cast<GameViewport*>(window.findChild<LuxUI::Widget*>(LUX_UI_TEXT("gameViewport")));
    Check(tabs && view, "Game View editor surface is unavailable");
    const auto action = [&window](const char* name) {
        auto* value = window.findChild<LuxUI::Action*>(LuxUI::String::fromLatin1(name));
        Check(value, "Game View editor action is missing");
        value->trigger();
    };
    action("addCamera2D");
    uint32 spriteId = 0;
    window.ExecuteRecordedEdit(LUX_UI_TEXT("GPU preview fixture"), [&] {
        auto sprite = window.GetDocument().CreateEntity("Game preview sprite");
        spriteId = sprite.GetId();
        sprite.AddComponent<SpriteRendererComponent>().color = {1, 0, 0, 1};
        auto& animation = sprite.AddComponent<AnimationComponent>();
        animation.playing = true;
        animation.clip.duration = 1;
        animation.clip.AddKeyframe({0, {}, {}, {1, 1, 1}});
        animation.clip.AddKeyframe({1, {1, 0, 0}, {}, {1, 1, 1}});
    });
    tabs->setCurrentWidget(view);
    window.show();
    app.processEvents();
    const auto capture = [&] {
        auto image = view->grab().toImage();
        Check(view->GetRenderer()->IsReady() && view->GetRenderer()->LastError().isEmpty(),
              "Game View widget fell back to software during the GPU regression");
        return image.pixelColor(image.width() / 2, image.height() / 2);
    };
    auto color = capture();
    Check(color.red() > 240 && color.blue() < 10 && !view->IsInputEnabled() &&
              window.GetDocument()
                      .GetScene()
                      .GetComponent<AnimationComponent>(spriteId)
                      .currentTime == 0,
          "stopped Game View did not render the authored camera without advancing animation");
    action("previewStep");
    Check(window.GetRuntimeScene() && view->GetScene() == window.GetRuntimeScene(),
          "playing Game View did not select the runtime scene");
    window.GetRuntimeScene()->GetComponent<SpriteRendererComponent>(spriteId).color = {0, 0, 1, 1};
    color = capture();
    Check(color.blue() > 240 && color.red() < 10,
          "playing Game View did not render runtime changes");
    action("previewStop");
    color = capture();
    Check(color.red() > 240 && color.blue() < 10 && !view->IsInputEnabled() &&
              view->GetScene() == &window.GetDocument().GetScene(),
          "stopping Game View did not return to its authored camera image");
    const auto original = window.GetDocument().GetActiveTabId();
    window.NewSceneDocument();
    action("addCamera2D");
    window.ExecuteRecordedEdit(LUX_UI_TEXT("GPU replacement scene"), [&] {
        window.GetDocument()
            .CreateEntity("Green scene")
            .AddComponent<SpriteRendererComponent>()
            .color = {0, 1, 0, 1};
    });
    color = capture();
    Check(color.green() > 240 && color.red() < 10 && color.blue() < 10,
          "stopped Game View retained the previous scene's GPU frame");
    Check(window.SwitchSceneDocument(original, false), "GPU fixture scene switch failed");
    color = capture();
    Check(color.red() > 240 && color.green() < 10,
          "Game View did not restore the selected scene's camera preview");
    Check(view->GetRenderer()->GetGpuDevice()->GetCounters().validationErrors == 0,
          "edit/play Game View transitions reported GPU validation errors");
    action("previewStep");
    action("playWindow");
    Check(!window.GetRuntimeScene() && !view->IsInputEnabled() &&
              view->GetScene() == &window.GetDocument().GetScene(),
          "launching the standalone player stops embedded play and releases its input");
    for (const auto& tab : window.GetDocument().ListTabs())
        window.GetDocument().SetDirty(tab.id, false);
    window.close();
}
} // namespace

int main(int argc, char** argv) {
    LuxUI::Application app(argc, argv);
    LuxUI::CoreApplication::setOrganizationName(LUX_UI_TEXT("LuxGameViewGpuTests"));
    LuxUI::CoreApplication::setApplicationName(LUX_UI_TEXT("GameView"));
    try {
        if (app.arguments().contains(LUX_UI_TEXT("--software"))) {
            SoftwareTilemapLayering();
            SoftwareSpriteTexture();
            return 0;
        }
        qunsetenv("LUX_EDITOR_SOFTWARE_VIEWPORT");
        EngineSceneRenderer::SetForceAllowed(true);
        EngineSceneRenderer::SetDefaultValidation(static_cast<int>(GpuValidation::Synchronization));
        EngineSceneRenderer renderer;
        if (!renderer.EnsureReady()) {
            std::cerr << "GPU unavailable: " << renderer.LastError().toStdString() << '\n';
            return 77;
        }
        Scene layeredScene;
        SetUpOverlappingTilesAndSprite(layeredScene);
        renderer.QueueProfileWork(1.0, .25);
        renderer.QueueProfileWork(2.0, .5);
        CheckSpriteAboveTilemap(Render(renderer, layeredScene));
        Render(renderer, layeredScene);
        const auto profile = renderer.TakeFrameSamples();
        Check(profile.size() == 2 && profile[0].updateMs == 3.0 && profile[0].streamingMs == .75 &&
                  profile[1].updateMs == 0 && profile[1].frameIndex == profile[0].frameIndex + 1,
              "Each viewport frame records precisely the CPU work accumulated before it");
        if (renderer.GetGpuDevice()->GetInfo().gpuTimestamps)
            for (const auto& frame : profile)
                Check(frame.frameIndex == frame.gpuTimingFrame && frame.gpuMs >= 0,
                      "Viewport readback and GPU timings must refer to the same frame");
        Primary2D(renderer);
        Primary3D(renderer);
        CameraCut(renderer);
        PointLightView(renderer);
        MigratedScenePbr(renderer);
        DepthFallback(renderer);
        DistinctScenePoses(renderer);
        LargeSceneView(renderer);
        PausedMaterialRefresh();
        StoppedAndPlaying(app);
        const auto* gpu = renderer.GetGpuDevice();
        Check(gpu && gpu->IsReady() && gpu->GetCounters().framesSubmitted >= 6,
              "Game View did not submit its GPU frames");
        Check(gpu->GetCounters().validationErrors == 0,
              "Game View GPU rendering reported validation errors");
        std::cout << "GPU Game View primary 2D/3D cameras, transforms and readback passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
