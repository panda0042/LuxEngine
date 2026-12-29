#include <LuxEditor/App/EditorWindow.hpp>
#include <LuxEditor/Project/EditorProject.hpp>
#include <LuxEditor/Project/PathEncoding.hpp>
#include <LuxEditor/Viewport/EngineSceneRenderer.hpp>
#include <LuxEditor/Viewport/ModelViewportGeometry.hpp>
#include <LuxEngine/Assets/BasicModelLibrary.hpp>
#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <LuxEngine/Runtime/ScenePlayer.hpp>
#include <LuxUI/Widgets.hpp>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using namespace LuxEditor;
using namespace LuxEngine;

void Check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

LuxUI::Action* Action(EditorWindow& window, const char* name) {
    auto* action = window.findChild<LuxUI::Action*>(LuxUI::String::fromLatin1(name));
    Check(action, "Basic model command is missing from the editor");
    return action;
}

void Close(EditorWindow& window) {
    for (const auto& tab : window.GetDocument().ListTabs())
        window.GetDocument().SetDirty(tab.id, false);
    window.close();
    LuxUI::Application::processEvents();
}

void RequiresProject() {
    LuxUI::Settings().clear();
    EditorWindow window;
    window.show();
    bool notified = false;
    LuxUI::Timer::singleShot(0, [&] {
        for (auto* widget : LuxUI::Application::topLevelWidgets())
            if (auto* message = qobject_cast<LuxUI::MessageBox*>(widget)) {
                notified = message->text().contains(LUX_UI_TEXT("프로젝트"));
                message->accept();
            }
    });
    Action(window, "addBasicModel.shape-cube")->trigger();
    Check(notified && window.GetDocument().GetScene().GetEntityCount() == 0,
          "Basic model placement without a project must explain the missing destination");
    Close(window);
}

void PlacementAndContentBrowser(const fs::path& root) {
    std::string error;
    auto project = EditorProject::Create(root / PathFromUtf8("모델 프로젝트"), "Models",
                                         ProjectTemplate::Empty, error);
    Check(project.has_value(), error.c_str());
    LuxUI::Settings().clear();
    LuxUI::Settings().setValue(LUX_UI_TEXT("lastProject"),
                               LuxUI::String::fromUtf8(PathUtf8(project->GetFile())));
    EditorWindow window;
    window.show();
    LuxUI::Application::processEvents();
    auto& document = window.GetDocument();
    auto* history = window.findChild<LuxUI::UndoStack*>();
    auto* inspector = window.findChild<LuxUI::LineEdit*>(LUX_UI_TEXT("meshAssetPath"));
    auto* filter = window.findChild<LuxUI::ComboBox*>(LUX_UI_TEXT("assetTypeFilter"));
    auto* browser = window.findChild<LuxUI::ListWidget*>(LUX_UI_TEXT("assetGrid"));
    Check(history && inspector && filter && browser, "Model editor controls are unavailable");
    Check(document.GetScene().GetEntityCount() == 0, "Empty project fixture contains objects");
    Action(window, "addBasicModel.shape-cube")->trigger();
    Check(document.GetScene().GetEntityCount() == 1 && history->count() == 1,
          "Basic model creation must produce one object and one undo command");
    const auto id = document.GetSelected().GetId();
    const auto& mesh = document.GetSelected().GetComponent<MeshRendererComponent>();
    const auto model = PathFromUtf8(mesh.meshPath);
    const auto texture = PathFromUtf8(mesh.material.baseColorTexture);
    const auto projectRoot = fs::canonical(project->GetFile().parent_path());
    Check(model.filename() == "shape-cube.fbx" && !model.lexically_relative(projectRoot).empty() &&
              *model.lexically_relative(projectRoot).begin() != ".." &&
              fs::is_regular_file(model) && fs::is_regular_file(texture) &&
              fs::is_regular_file(model.parent_path() / "License.txt") &&
              fs::is_regular_file(model.parent_path() / "Provenance.json") &&
              inspector->text() == LuxUI::String::fromUtf8(mesh.meshPath),
          "Basic model placement must use project-owned FBX, palette texture and license data");
    history->undo();
    Check(document.GetScene().GetEntityCount() == 0 && fs::is_regular_file(model),
          "Undo must remove the placed object while preserving reusable project assets");
    history->redo();
    Check(document.GetSelected().GetId() == id &&
              document.GetSelected().GetComponent<MeshRendererComponent>().meshPath ==
                  PathUtf8(model),
          "Redo must restore the same model reference and selection");
    Action(window, "addBasicModel.shape-cylinder")->trigger();
    Check(document.GetScene().GetEntityCount() == 2 &&
              PathFromUtf8(document.GetSelected().GetComponent<MeshRendererComponent>().meshPath)
                      .parent_path() == model.parent_path(),
          "Additional basic models must reuse the installed package");
    filter->setCurrentIndex(filter->findText(LUX_UI_TEXT("모델")));
    Check(browser->count() == 10, "Content Browser model filter must list the ten FBX models");
    const auto slopes =
        browser->findItems(LUX_UI_TEXT("shape-slope.fbx"), LuxUI::Flags::MatchContains);
    Check(slopes.size() == 1, "Packaged FBX was not discoverable in the Content Browser");
    browser->setCurrentItem(slopes.front());
    browser->itemDoubleClicked(slopes.front());
    Check(document.GetScene().GetEntityCount() == 3 &&
              PathFromUtf8(document.GetSelected().GetComponent<MeshRendererComponent>().meshPath)
                      .filename() == "shape-slope.fbx" &&
              !document.GetSelected()
                   .GetComponent<MeshRendererComponent>()
                   .material.baseColorTexture.empty(),
          "Double-clicking an installed FBX must place it with its verified palette texture");
    const auto obj = model.parent_path() / "custom.OBJ";
    std::ofstream(obj) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    filter->setCurrentIndex(0);
    filter->setCurrentIndex(filter->findText(LUX_UI_TEXT("모델")));
    const auto objects = browser->findItems(LUX_UI_TEXT("custom.OBJ"), LuxUI::Flags::MatchContains);
    Check(objects.size() == 1 && browser->count() == 11,
          "Model filtering must include case-insensitive existing OBJ assets");
    browser->setCurrentItem(objects.front());
    browser->itemDoubleClicked(objects.front());
    Check(document.GetScene().GetEntityCount() == 4 &&
              document.GetSelected().GetComponent<MeshRendererComponent>().meshPath ==
                  PathUtf8(obj) &&
              document.GetSelected()
                  .GetComponent<MeshRendererComponent>()
                  .material.baseColorTexture.empty(),
          "Generic OBJ placement must not inherit a catalog material by accident");
    const auto sceneFile = projectRoot / "Scenes" / "Placed.lux";
    fs::create_directories(sceneFile.parent_path());
    Check(document.SaveAs(PathUtf8(sceneFile)), "Placed model scene did not save");
    Scene reopened;
    Check(reopened.Deserialize(PathUtf8(sceneFile)) && reopened.GetEntityCount() == 4,
          "Saved model scene did not reopen");
    const auto& reopenedMesh = reopened.GetComponent<MeshRendererComponent>(id);
    Check(fs::equivalent(PathFromUtf8(reopened.ResolveAssetPath(reopenedMesh.meshPath)), model) &&
              fs::equivalent(
                  PathFromUtf8(reopened.ResolveAssetPath(reopenedMesh.material.baseColorTexture)),
                  texture),
          "Saving and reopening must preserve project-relative FBX and palette references");
    Close(window);
}

void AppendWord(std::string& bytes, uint32 word) {
    for (int shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<char>((word >> shift) & 255));
}

void WriteBytes(const fs::path& path, const std::string& bytes) {
    std::ofstream output(path, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    Check(bool(output), "write glTF editor fixture");
}

void WriteGltf(const fs::path& path, const std::string& png, bool binary) {
    std::string vertices;
    for (float value :
         {-.6f, -.4f, 0.f, .6f, -.4f, 0.f, 0.f, .6f, 0.f, 0.f, 1.f, 1.f, 1.f, .5f, 0.f})
        AppendWord(vertices, std::bit_cast<uint32>(value));
    std::string document = R"({"asset":{"version":"2.0"},"scene":0,
        "scenes":[{"nodes":[0]}],"nodes":[{"translation":[0.6,0,0],"children":[1]},{"mesh":0}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                      "min":[-0.6,-0.4,0],"max":[0.6,0.6,0]},
                     {"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
        "materials":[{"doubleSided":true,"pbrMetallicRoughness":{"metallicFactor":0,
                       "baseColorTexture":{"index":0}}}],"textures":[{"source":0}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},
                       {"buffer":0,"byteOffset":36,"byteLength":24})";
    if (!binary) {
        WriteBytes(path.parent_path() / "Geometry/triangle.bin", vertices);
        WriteBytes(path,
                   document + R"(],"buffers":[{"byteLength":60,"uri":"Geometry/triangle.bin"}],
                    "images":[{"uri":"Images/fill.png"}]})");
        return;
    }
    document += R"(,{"buffer":0,"byteOffset":60,"byteLength":)" + std::to_string(png.size()) +
                R"(}],"buffers":[{"byteLength":)" + std::to_string(vertices.size() + png.size()) +
                R"(}],"images":[{"bufferView":2,"mimeType":"image/png"}]})";
    vertices += png;
    vertices.resize((vertices.size() + 3) & ~size_t{3});
    document.resize((document.size() + 3) & ~size_t{3}, ' ');
    std::string glb;
    AppendWord(glb, 0x46546c67);
    AppendWord(glb, 2);
    AppendWord(glb, static_cast<uint32>(28 + document.size() + vertices.size()));
    AppendWord(glb, static_cast<uint32>(document.size()));
    AppendWord(glb, 0x4e4f534a);
    glb += document;
    AppendWord(glb, static_cast<uint32>(vertices.size()));
    AppendWord(glb, 0x004e4942);
    WriteBytes(path, glb + vertices);
}

void CheckRedModels(const LuxUI::Image& image) {
    int left = 0, right = 0;
    for (int y = image.height() / 4; y < image.height() * 3 / 4; ++y)
        for (int x = image.width() / 12; x < image.width() * 11 / 12; ++x) {
            const auto pixel = image.pixelColor(x, y);
            if (pixel.red() > 60 && pixel.red() > 3 * pixel.green() &&
                pixel.red() > 3 * pixel.blue())
                (x < image.width() / 2 ? left : right)++;
        }
    Check(left > 25 && right > 25, "the imported GLB and glTF textures render on opposite sides");
    const auto bare = image.pixelColor(138, 40);
    const auto snow = image.pixelColor(182, 40);
    std::cout << "Foliage green bare/snow " << bare.green() << "/" << snow.green() << '\n';
    Check(snow.green() > bare.green() + 15, "snow brightens the matching foliage sample");
}

void TestSceneLayer(const fs::path& file, std::string_view suite) {
    const bool mere = suite == "astral-mere";
    const bool grains = suite == "tidal-grains";
    const bool ocean = suite == "tidal-ocean" || suite == "tidal-reef";
    const bool sunset = suite == "tidal-sunset";
    const bool field = suite == "tidal-field";
    const bool single = grains || ocean || field || sunset;
    const bool cove = suite == "tidal-cove" || single;
    Scene scene;
    Check(scene.Deserialize(PathUtf8(file)), "load the sample scene");
    const auto original = scene.GetSettings();
    Check(original.renderLayer == (grains   ? "lux.tidal-cove-grains"
                                   : sunset ? "lux.tidal-cove-sunset"
                                   : ocean  ? "lux.tidal-cove-ocean"
                                   : field  ? "lux.tidal-cove-field"
                                   : mere   ? "lux.astral-mere"
                                   : cove   ? "lux.tidal-cove"
                                            : "lux.haeundae") &&
              scene.GetComponentEntityIds<CameraComponent>().size() == (single         ? 1u
                                                                        : mere || cove ? 5u
                                                                                       : 9u),
          "sample scene includes all cameras");
    if (mere)
        Check(scene.GetComponentEntityIds<PointLightComponent>().size() == 16,
              "all temple lights are editable");
    const auto entities = scene.GetEntityCount();
    const auto view = ResolveGameViewCamera(scene, 960, 540);
    Check(view.perspective, "authored camera enables a 3D game view");
    EngineSceneRenderer::SetForceAllowed(true);
    EngineSceneRenderer viewport;
    LuxUI::Image frame, background;
    auto unsupported = original;
    unsupported.renderLayer = "test.missing";
    Check(scene.SetSettings(unsupported) && !viewport.RenderGame(scene, 960, 540, frame) &&
              !viewport.LastError().isEmpty() && scene.GetEntityCount() == entities,
          "unknown layer fails without losing entities");
    Check(scene.SetSettings(original), "restore the registered layer");
    for (int i = 0; i < 5; ++i) {
        const bool game = i % 2 == 0;
        const bool ok = game ? viewport.RenderGame(scene, 960, 540, frame)
                             : viewport.Render3D(scene, 960, 540, {}, 0, 0, 25, frame, &background,
                                                 &view.camera3D);
        Check(ok && !frame.isNull() && background.isNull(), "both views render the full layer");
        const auto& gpu = *viewport.GetGpuDevice();
        const auto stats = gpu.GetFrameStats();
        if (field)
            Check(stats.instancedObjects >= 500 && stats.instancedDrawCalls > 0 &&
                      gpu.GetCounters().validationErrors == 0,
                  "dense sand submission");
        else if (cove)
            Check(stats.drawCalls > 4 && stats.temporalResolvePasses &&
                      gpu.GetCounters().validationErrors == 0,
                  "render dynamic beach");
        else if (mere)
            Check(stats.drawCalls > 35 && stats.temporalResolvePasses &&
                      gpu.GetCounters().validationErrors == 0,
                  "temple geometry and temporal reconstruction are submitted");
        else
            Check(stats.drawCalls > 100 && stats.computeDispatches >= 3 &&
                      stats.instancedObjects > 100 && gpu.GetCounters().validationErrors == 0,
                  "ocean FFT and beach instances are submitted");
    }
    Check(scene.GetEntityCount() == entities, "rendering does not duplicate entities");
    viewport.Shutdown();
}

void SandEditorAndPlayer(const fs::path& root) {
    SandSurface grains;
    Check(BuildSandSurface({256, 40, .00036, .37, 350159}, grains), "create sediment textures");
    const auto write = [&](const char* name, const auto& pixels) {
        const auto path = PathUtf8(root / name);
        LuxUI::Image map(pixels.data(), 256, 256, LuxUI::Image::Format_RGBA8888);
        Check(map.save(LuxUI::String::fromUtf8(path), "PNG"), "save sand maps");
        return path;
    };
    const auto color = write("quartz.png", grains.color);
    const auto normal = write("relief.png", grains.normal);
    const auto rough = write("roughness.png", grains.roughness);
    Scene scene;
    auto camera = scene.CreateEntity("Camera");
    camera.GetComponent<TransformComponent>().position.z = 3;
    camera.AddComponent<CameraComponent>().isPerspective = true;
    auto settings = scene.GetSettings();
    settings.render3D.environmentColor = {.33, .34, .38};
    settings.render3D.sun = {{-.355, -.35, -1}, {1, 1, 1}, 2.4f};
    settings.render3D.temporalAntialiasing = true;
    settings.render3D.rayTracing.shadows = true;
    settings.render3D.rayTracing.refractions = true;
    Check(scene.SetSettings(settings), "enable sand and water lighting");
    for (float side : {-1.f, 1.f}) {
        auto sand = scene.CreateEntity(side < 0 ? "Reference" : "Sand");
        auto& p = sand.GetComponent<TransformComponent>();
        p.position = {.66 * side, .17, 0};
        p.scale = {1.19, 1.18, .09};
        auto& m = sand.AddComponent<MeshRendererComponent>().material;
        m.alphaMode = MaterialAlphaMode::Opaque;
        m.albedoColor = {.64f, .43f, .25f, 1};
        m.specularAntialiasing = true;
        m.wettingResponse = 1.f;
        auto& surface = m.surface.emplace();
        surface.detailScale = 1.f;
        if (side > 0) {
            surface.detailColorTexture = color;
            surface.detailNormalTexture = normal;
            surface.detailRoughnessTexture = rough;
        }
    }
    auto water = scene.CreateEntity("Sea");
    water.GetComponent<TransformComponent>().position = {0, -.66, 0};
    water.GetComponent<TransformComponent>().scale = {6., .08, 4.};
    auto& waterMaterial = water.AddComponent<MeshRendererComponent>().material;
    waterMaterial.alphaMode = MaterialAlphaMode::Opaque;
    waterMaterial.water.emplace().rippleStrength = .46f;
    const auto path = PathUtf8(root / "Sand.lux");
    Scene opened;
    Check(scene.Serialize(path) && opened.Deserialize(path), "reload sand and water materials");
    const auto inspect = [](const LuxUI::Image& frame, const GpuDevice& device) {
        const auto contrast = [&](int center) {
            double sum = 0., square = 0.;
            for (int y = 81; y < 123; ++y)
                for (int x = center - 20; x < center + 20; ++x) {
                    const auto c = frame.pixelColor(x, y).green();
                    sum += c;
                    square += c * c;
                }
            constexpr double pixels = 40. * 42.;
            return std::sqrt(std::max(0., square / pixels - sum * sum / (pixels * pixels)));
        };
        const double plain = contrast(95), sand = contrast(225);
        const auto s = device.GetFrameStats();
        std::cout << "Reference/sand contrast " << plain << "/" << sand << " water motion "
                  << s.waterMotionDraws << " ray " << s.rayTracedPasses << '\n';
        Check(sand > plain + 1.5 && s.waterMotionDraws > 0 &&
                  (!device.GetInfo().rayTracing || s.rayTracedPasses > 0) &&
                  device.GetCounters().validationErrors == 0,
              "grain texture, water motion and illumination reach the rendered image");
        return sand;
    };
    EngineSceneRenderer::SetForceAllowed(true);
    EngineSceneRenderer viewport;
    PerspectiveCamera view(ToRadians(45), 4. / 3., .1, 100.);
    view.SetPosition({0, 0, 3});
    view.SetTarget({});
    LuxUI::Image image;
    for (int i = 0; i < 24; ++i) {
        Check(viewport.Render3D(opened, 320, 240, {}, 0, 0, 3, image, nullptr, &view),
              "render sand in editor");
        if (i >= 5 && !viewport.HasPendingMaterialTextures())
            break;
    }
    const auto reference = inspect(image, *viewport.GetGpuDevice());
    viewport.Shutdown();
    ScenePlayerOptions options;
    options.scenePath = path;
    options.width = 320;
    options.height = 240;
    ScenePlayer player(options);
    Check(player.Initialize() && player.LoadedScene(), "initialize sand scene in player");
    for (int i = 0; i < 12; ++i)
        Check(player.RunFrame() == Application::FrameResult::Continue, "render sand in player");
    Check(player.GetGpuDevice().RequestFrameCapture() &&
              player.RunFrame() == Application::FrameResult::Continue,
          "capture sand");
    GpuFrameCapture pixels;
    Check(player.GetGpuDevice().ReadFrameCapture(pixels), "read back sand");
    LuxUI::Image result(pixels.rgba.data(), int(pixels.width), int(pixels.height),
                        LuxUI::Image::Format_RGBA8888);
    const auto actual = inspect(result, player.GetGpuDevice());
    Check(std::abs(reference - actual) < std::max(3., reference * .5),
          "editor and player retain comparable grain contrast");
    player.Shutdown();
    LuxUI::Process process;
    process.setProgram(LuxUI::String::fromUtf8(LUX_GLTF_TEST_PLAYER));
    process.setWorkingDirectory(LuxUI::CoreApplication::applicationDirPath());
    process.setArguments({LuxUI::String::fromUtf8(path), LUX_UI_TEXT("--frames"), LUX_UI_TEXT("12"),
                          LUX_UI_TEXT("--size"), LUX_UI_TEXT("320"), LUX_UI_TEXT("240")});
    process.start();
    Check(process.waitForStarted(10000) && process.waitForFinished(90000) &&
              process.exitStatus() == LuxUI::Process::NormalExit && process.exitCode() == 0,
          "LuxPlayer executable runs the test beach");
}

void GltfEditorAndPlayer(const fs::path& root, bool gpu) {
    const auto source = root / "Source";
    fs::create_directories(source / "Geometry");
    fs::create_directories(source / "Images");
    LuxUI::Image red(1, 1, LuxUI::Image::Format_RGBA8888);
    red.fill(LuxUI::Color(255, 0, 0));
    const auto pngFile = source / "Images/fill.png";
    Check(red.save(LuxUI::String::fromUtf8(PathUtf8(pngFile)), "PNG"), "write model texture");
    std::ifstream pixels(pngFile, std::ios::binary);
    const std::string png{std::istreambuf_iterator<char>(pixels), {}};
    const auto external = source / PathFromUtf8("외부 모델.gltf");
    const auto embedded = source / "Embedded.GLB";
    WriteGltf(external, png, false);
    WriteGltf(embedded, png, true);

    std::string error;
    const auto project =
        EditorProject::Create(root / "Project", "glTF", ProjectTemplate::Empty, error);
    Check(project.has_value(), error.c_str());
    LuxUI::Settings().clear();
    LuxUI::Settings().setValue(LUX_UI_TEXT("lastProject"),
                               LuxUI::String::fromUtf8(PathUtf8(project->GetFile())));
    EditorWindow window;
    window.show();
    LuxUI::Application::processEvents();
    if (!window.ImportAssetFiles({external, embedded}, error))
        throw std::runtime_error(error);
    const auto externalFolder = project->GetFile().parent_path() / "Assets" / external.stem();
    Check(fs::is_regular_file(externalFolder / "Geometry/triangle.bin") &&
              fs::is_regular_file(externalFolder / "Images/fill.png"),
          "external glTF dependencies retain their relative layout");
    Check(!window.ImportAssetFiles({external}, error), "duplicate imports cannot overwrite assets");
    auto* filter = window.findChild<LuxUI::ComboBox*>(LUX_UI_TEXT("assetTypeFilter"));
    auto* browser = window.findChild<LuxUI::ListWidget*>(LUX_UI_TEXT("assetGrid"));
    Check(filter && browser, "find the model browser controls");
    filter->setCurrentIndex(filter->findText(LUX_UI_TEXT("모델")));
    Check(browser->count() == 2, "the model filter lists glTF and GLB without their sidecars");
    const auto place = [&](const fs::path& file) {
        const auto entries = browser->findItems(LuxUI::String::fromUtf8(PathUtf8(file.filename())),
                                                LuxUI::Flags::MatchContains);
        Check(entries.size() == 1, "find the imported model in the content browser");
        browser->setCurrentItem(entries.front());
        browser->itemDoubleClicked(entries.front());
        auto entity = window.GetDocument().GetSelected();
        Check(entity && entity.HasComponent<MeshRendererComponent>() &&
                  entity.GetComponent<MeshRendererComponent>().modelSubmesh == -1 &&
                  !entity.HasComponent<ModelAnimationComponent>(),
              "place a whole static model without an animation binding");
        return entity;
    };
    auto first = place(external);
    Vec3 minimum, maximum;
    Check(ModelViewportBounds(first, minimum, maximum) && std::abs(minimum.x) < .001 &&
              std::abs(maximum.x - 1.2) < .001 &&
              IntersectModelViewport({{.6, 0, 2}, {0, 0, -1}}, first).has_value() &&
              !IntersectModelViewport({{1.1, .5, 2}, {0, 0, -1}}, first),
          "viewport framing and picking include the glTF node transform and triangle shape");
    auto second = place(embedded);
    second.GetComponent<TransformComponent>().position.x = -1.7;
    auto& document = window.GetDocument();
    auto camera = document.CreateEntity("Camera");
    camera.GetComponent<TransformComponent>().position.z = 3;
    camera.AddComponent<CameraComponent>().isPerspective = true;
    uint32 waterId = 0, snowyId = 0;
    if (gpu) {
        for (int i = 0; i < 3; ++i) {
            const bool snowy = i != 0;
            auto card = document.CreateEntity(snowy ? "Snowy foliage" : "Bare foliage");
            if (snowy)
                snowyId = card.GetId();
            auto& placement = card.GetComponent<TransformComponent>();
            placement.position = {i * .44 - .22, .8, 0};
            placement.rotation.x = -ToRadians(45);
            placement.scale = {.32, .32, .12};
            auto& sample = card.AddComponent<MeshRendererComponent>().material;
            sample.gpuInstancing = true;
            sample.albedoColor = {.095f, .025f, .012f, 1};
            sample.surface.emplace().model = SurfaceModel::Foliage;
            sample.surface->foliageSnow = snowy ? 1.f : 0.f;
        }
        auto lake = document.CreateEntity("Water");
        waterId = lake.GetId();
        auto& transform = lake.GetComponent<TransformComponent>();
        transform.position = {0, -.79, 0};
        transform.scale = {8, .08, 6};
        auto& material = lake.AddComponent<MeshRendererComponent>().material;
        material.alphaMode = MaterialAlphaMode::Opaque;
        material.roughness = .11f;
        material.specularAntialiasing = true;
        material.water.emplace().rippleStrength = .65f;
        auto settings = document.GetScene().GetSettings();
        settings.render3D.temporalAntialiasing = true;
        settings.render3D.windVelocity = {4, 1};
        settings.render3D.gpuFrustumCulling = true;
        settings.render3D.rayTracing.indirectDiffuse = true;
        settings.render3D.rayTracing.denoiser = true;
        settings.render3D.rayTracing.shadows = true;
        Check(document.GetScene().SetSettings(settings), "enable filtered GI in the editor scene");
    }
    const auto scenePath = project->GetSceneFile();
    Check(document.SaveAs(PathUtf8(scenePath)), "save the editor-authored glTF scene");
    Scene reopened;
    Check(reopened.Deserialize(PathUtf8(scenePath)) &&
              reopened.GetComponentEntityIds<MeshRendererComponent>().size() == (gpu ? 6u : 2u) &&
              PathFromUtf8(reopened.GetComponent<MeshRendererComponent>(first.GetId()).meshPath)
                  .is_relative(),
          "reopening preserves the two models and their project-relative paths");
    if (gpu) {
        const auto& material = reopened.GetComponent<MeshRendererComponent>(snowyId).material;
        const auto& snow = material.surface;
        Check(material.gpuInstancing && snow && snow->model == SurfaceModel::Foliage &&
                  snow->foliageSnow == 1.f,
              "editor reload preserves foliage snow");
        const auto& lake = reopened.GetComponent<MeshRendererComponent>(waterId).material;
        Check(lake.water && lake.water->rippleStrength == .65f && lake.specularAntialiasing,
              "editor reload preserves the animated water material");
        const auto& rays = reopened.GetSettings().render3D.rayTracing;
        Check(rays.indirectDiffuse && rays.denoiser && rays.shadows,
              "editor preserves GI, filtering and shadows across reload");
        const auto verifyLighting = [](const GpuDevice& gpu, bool firstFrame) {
            const auto stats = gpu.GetFrameStats();
            std::cout << "GPU instance batches " << stats.instancedDrawCalls << '\n';
            std::cout << "GPU indirect draws " << stats.indirectDrawCalls << '\n';
            if (gpu.GetInfo().deviceType == "The Forge / Direct3D 12")
                Check(stats.indirectDrawCalls > 0, "editor and player use GPU visibility");
            Check(stats.instancedDrawCalls > 0 && stats.instancedObjects >= 2,
                  "matching saved materials instance in editor and player");
            std::cout << gpu.GetInfo().deviceType << " ray passes " << stats.rayTracedPasses
                      << " filters " << stats.rayDenoiserPasses << '\n';
            if (gpu.GetInfo().rayTracing && gpu.GetInfo().deviceType == "The Forge / Direct3D 12") {
                Check(stats.rayTracedPasses > 0 && stats.rayDenoiserPasses > 0,
                      "editor and player both render filtered DXR GI");
                std::cout << "DXR diffuse history " << stats.rayDiffuseHistoryPasses
                          << " TAA history " << stats.temporalHistoryPasses << std::endl;
                Check(stats.rayDiffuseResolvePasses == 1 &&
                          stats.rayDiffuseHistoryPasses == stats.temporalHistoryPasses &&
                          (!firstFrame || !stats.rayDiffuseHistoryPasses),
                      "diffuse history starts clean and follows environment changes");
            }
            std::cout << "Water motion draws " << stats.waterMotionDraws << '\n';
            Check(stats.waterMotionDraws > 0,
                  "editor and player submit the animated water surface");
            Check(gpu.GetCounters().validationErrors == 0, "glTF lighting validates");
            return !gpu.GetInfo().rayTracing ||
                   gpu.GetInfo().deviceType != "The Forge / Direct3D 12" ||
                   stats.rayDiffuseHistoryPasses == 1;
        };
        EngineSceneRenderer::SetForceAllowed(true);
        EngineSceneRenderer renderer;
        PerspectiveCamera view;
        view.SetPerspective(ToRadians(45), 4.0 / 3, .1, 100);
        view.SetPosition({0, 0, 3});
        view.SetTarget({0, 0, 0});
        LuxUI::Image frame;
        Check(renderer.Render3D(reopened, 320, 240, {}, 0, 0, 3, frame, nullptr, &view),
              "render the imported meshes in the editing viewport");
        CheckRedModels(frame);
        verifyLighting(*renderer.GetGpuDevice(), true);
        bool accumulated = false;
        for (int i = 0; i < 2 && !accumulated; ++i) {
            Check(renderer.Render3D(reopened, 320, 240, {}, 0, 0, 3, frame, nullptr, &view),
                  "render the next editing viewport frame");
            accumulated = verifyLighting(*renderer.GetGpuDevice(), false);
        }
        Check(accumulated, "editor reuses diffuse lighting after environment upload");
        renderer.Shutdown();

        ScenePlayerOptions playerOptions;
        playerOptions.scenePath = PathUtf8(scenePath);
        playerOptions.width = 320;
        playerOptions.height = 240;
        ScenePlayer player(playerOptions);
        Check(player.Initialize() && player.LoadedScene() &&
                  player.GetGpuDevice().RequestFrameCapture() &&
                  player.RunFrame() == Application::FrameResult::Continue,
              "open and render the saved editor scene in the player runtime");
        GpuFrameCapture capture;
        Check(player.GetGpuDevice().ReadFrameCapture(capture), "capture the player frame");
        CheckRedModels(LuxUI::Image(capture.rgba.data(), static_cast<int>(capture.width),
                                    static_cast<int>(capture.height),
                                    LuxUI::Image::Format_RGBA8888));
        verifyLighting(player.GetGpuDevice(), true);
        accumulated = false;
        for (int i = 0; i < 2 && !accumulated; ++i) {
            Check(player.RunFrame() == Application::FrameResult::Continue,
                  "render the next player frame");
            accumulated = verifyLighting(player.GetGpuDevice(), false);
        }
        Check(accumulated, "player reuses diffuse lighting after environment upload");
        player.Shutdown();

        LuxUI::Process process;
        process.setProgram(LuxUI::String::fromUtf8(LUX_GLTF_TEST_PLAYER));
        process.setWorkingDirectory(LuxUI::CoreApplication::applicationDirPath());
        process.setArguments({LuxUI::String::fromUtf8(PathUtf8(scenePath)), LUX_UI_TEXT("--frames"),
                              LUX_UI_TEXT("2"), LUX_UI_TEXT("--size"), LUX_UI_TEXT("320"),
                              LUX_UI_TEXT("240")});
        const auto start = std::chrono::steady_clock::now();
        process.start();
        Check(process.waitForStarted(10000), "start LuxPlayer for the saved editor scene");
        const bool finished = process.waitForFinished(90000);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::cout << "LuxPlayer elapsed " << std::chrono::duration<double>(elapsed).count()
                  << " s, exit " << process.exitCode() << std::endl;
        Check(finished, "LuxPlayer did not finish the two-frame scene within 90 seconds");
        Check(process.exitStatus() == LuxUI::Process::NormalExit && process.exitCode() == 0,
              "LuxPlayer executable runs the scene saved by the editor");
    }
    Close(window);
}
} // namespace

int main(int argc, char** argv) {
    LuxUI::Application app(argc, argv);
    LuxUI::CoreApplication::setOrganizationName(LUX_UI_TEXT("LuxModelTests"));
    LuxUI::CoreApplication::setApplicationName(LUX_UI_TEXT("BasicModelUi"));
    LuxUI::TemporaryDir settings;
    LuxUI::TemporaryDir files;
    LuxUI::Settings::setDefaultFormat(LuxUI::Settings::IniFormat);
    LuxUI::Settings::setPath(LuxUI::Settings::IniFormat, LuxUI::Settings::UserScope,
                             settings.path());
    try {
        Check(settings.isValid() && files.isValid(),
              "Temporary model test directories are invalid");
        const auto root = PathFromUtf8(files.path().toUtf8().toStdString());
        const auto arguments = LuxUI::CoreApplication::arguments();
        const auto suite = arguments.size() > 1 ? arguments.at(1).toUtf8().toStdString() : "basic";
        if ((suite == "scene-layer" || suite == "astral-mere" || suite == "tidal-cove" ||
             suite == "tidal-grains" || suite == "tidal-field" || suite == "tidal-ocean" ||
             suite == "tidal-reef" || suite == "tidal-sunset") &&
            arguments.size() == 3) {
            TestSceneLayer(PathFromUtf8(arguments.at(2).toUtf8().toStdString()), suite);
            return 0;
        }
        if (suite == "sand") {
            SandEditorAndPlayer(root);
            return 0;
        }
        if (suite == "gltf" || suite == "gltf-gpu") {
            GltfEditorAndPlayer(root, suite == "gltf-gpu");
            std::cout << "glTF/GLB editor import, placement and scene persistence passed\n";
            return 0;
        }
        RequiresProject();
        PlacementAndContentBrowser(root);
        std::cout
            << "Basic model menu, content placement, material, undo and scene persistence passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
