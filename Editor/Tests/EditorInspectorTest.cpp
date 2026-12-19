#include <LuxEditor/App/EditorWindow.hpp>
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

LuxUI::GroupBox* Group(EditorWindow& window, const char* title) {
    const auto expected = LuxUI::String::fromLatin1(title) == LuxUI::Latin1String("2D PHYSICS")
                              ? LUX_UI_TEXT("Physics 2D")
                              : LuxUI::String::fromLatin1(title);
    for (auto* group : window.findChildren<LuxUI::GroupBox*>())
        if (group->title().compare(expected, LuxUI::Flags::CaseInsensitive) == 0 ||
            group->property("componentTitle")
                    .toString()
                    .compare(expected, LuxUI::Flags::CaseInsensitive) == 0)
            return group;
    throw std::runtime_error("Inspector group not found");
}

void CheckTransform(const TransformComponent& actual, const TransformComponent& expected) {
    const std::array<double, 9> a{actual.position.x, actual.position.y, actual.position.z,
                                  actual.rotation.x, actual.rotation.y, actual.rotation.z,
                                  actual.scale.x,    actual.scale.y,    actual.scale.z};
    const std::array<double, 9> b{expected.position.x, expected.position.y, expected.position.z,
                                  expected.rotation.x, expected.rotation.y, expected.rotation.z,
                                  expected.scale.x,    expected.scale.y,    expected.scale.z};
    Check(a == b, "editing one Transform axis preserves every untouched coordinate exactly");
}

void TestFields(LuxUI::Application& app, const LuxUI::String& directory) {
    Scene scene;
    auto entity = scene.CreateEntity("Inspector fixture");
    auto& transform = entity.GetComponent<TransformComponent>();
    transform.position = {0, 200000, .1234567f};
    transform.rotation = {.1234567f, .456789f, .8765432f};
    transform.scale = {.0001234f, .734567f, 7.654321f};
    const auto originalTransform = transform;
    auto& sprite = entity.AddComponent<SpriteRendererComponent>();
    sprite.color = {1.234567f, -.25f, .1234567f, .9876543f};
    auto& mesh = entity.AddComponent<MeshRendererComponent>();
    mesh.material.metallic = .1234567f;
    mesh.material.roughness = 2;
    auto& map = entity.AddComponent<TilemapComponent>();
    map.Resize(8, 8);
    map.tileSize = .01234567f;
    map.Set(0, 0, 3);
    auto& body = entity.AddComponent<Rigidbody2DComponent>();
    body.gravityScale = -1;
    body.velocity = {1.234567f, 2.345678f};
    body.mass = 4.567891f;
    auto& collider = entity.AddComponent<BoxCollider2DComponent>();
    collider.size = {.01234567f, 12345.67f};
    collider.offset = {20000, -.1234567f};
    const auto originalCollider = collider;
    auto& animation = entity.AddComponent<AnimationComponent>();
    animation.clip.duration = 3601.1234f;
    animation.clip.loop = true;
    animation.clip.AddKeyframe({0, {}, {}, {1, 1, 1}});
    const float originalDuration = animation.clip.duration;
    const LuxUI::String path = directory + LUX_UI_TEXT("/inspector.lux");
    const auto destination = path.toUtf8().toStdString();
    Check(scene.Serialize(destination), "inspector fixture saves");
    entity.GetComponent<TransformComponent>().scale.y = 1.234567f;
    Check(!scene.Serialize(destination), "oversized scaled collider is rejected");
    Scene preserved;
    Check(preserved.Deserialize(destination), "failed save preserves inspector fixture");
    CheckTransform(preserved.GetComponent<TransformComponent>(entity.GetId()), originalTransform);
    entity.GetComponent<TransformComponent>() = originalTransform;
    Check(scene.Serialize(destination), "inspector fixture can be saved again");
    LuxUI::Settings().clear();
    LuxUI::Settings().setValue(LUX_UI_TEXT("lastScene"), path);
    EditorWindow window;
    window.show();
    app.processEvents();
    auto* outliner = window.findChild<LuxUI::TreeWidget*>(LUX_UI_TEXT("sceneOutliner"));
    Check(outliner && outliner->topLevelItemCount() == 1, "inspector fixture opens");
    outliner->setCurrentItem(outliner->topLevelItem(0));
    auto selected = [&] { return window.GetDocument().GetSelected(); };
    auto* undo = window.findChild<LuxUI::UndoStack*>();
    Check(undo != nullptr, "undo stack exists");
    auto* attach = window.findChild<LuxUI::Action*>(LUX_UI_TEXT("attachPointLight"));
    auto* remove = window.findChild<LuxUI::PushButton*>(LUX_UI_TEXT("removePointLight"));
    auto* radius = window.findChild<LuxUI::DoubleSpinBox*>(LUX_UI_TEXT("pointLightRadius"));
    auto* intensity = window.findChild<LuxUI::DoubleSpinBox*>(LUX_UI_TEXT("pointLightIntensity"));
    auto* shadow = window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("pointLightShadow"));
    auto* enabled = window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("pointLightEnabled"));
    Check(attach && remove && radius && intensity && shadow && enabled,
          "point light inspector controls exist");
    attach->trigger();
    radius->setValue(6.25);
    intensity->setValue(14);
    shadow->setChecked(true);
    enabled->setChecked(false);
    const auto light = selected().GetComponent<PointLightComponent>();
    Check(!light.enabled && light.castsShadow && light.radius == 6.25 && light.intensity == 14,
          "disabling a point light preserves the authored values");
    remove->click();
    Check(!selected().HasComponent<PointLightComponent>(), "remove point light");
    undo->undo();
    Check(selected().GetComponent<PointLightComponent>() == light && !enabled->isChecked(),
          "undo restores disabled light and its inspector");
    undo->redo();
    Check(!selected().HasComponent<PointLightComponent>(), "redo removes only the light");
    undo->undo();

    const auto transforms = Group(window, "TRANSFORM")->findChildren<LuxUI::DoubleSpinBox*>();
    Check(transforms.size() == 9, "all Transform fields exist");
    transforms[0]->setValue(2);
    auto expectedTransform = originalTransform;
    expectedTransform.position.x = 2;
    CheckTransform(selected().GetComponent<TransformComponent>(), expectedTransform);
    undo->undo();
    CheckTransform(selected().GetComponent<TransformComponent>(), originalTransform);
    undo->redo();
    CheckTransform(selected().GetComponent<TransformComponent>(), expectedTransform);
    transforms[4]->setValue(30);
    expectedTransform.rotation.y = ToRadians(30);
    CheckTransform(selected().GetComponent<TransformComponent>(), expectedTransform);
    transforms[8]->setValue(3);
    expectedTransform.scale.z = 3;
    CheckTransform(selected().GetComponent<TransformComponent>(), expectedTransform);

    const auto colors = Group(window, "SPRITE RENDERER")->findChildren<LuxUI::DoubleSpinBox*>();
    colors[2]->setValue(.5);
    const auto color = selected().GetComponent<SpriteRendererComponent>().color;
    Check(color.x == 1.234567f && color.y == -.25f && color.z == .5f && color.w == .9876543f,
          "editing one color channel preserves HDR, negative and precise untouched channels");

    const auto materials = Group(window, "MESH RENDERER")->findChildren<LuxUI::DoubleSpinBox*>();
    materials[0]->setValue(.4);
    Check(selected().GetComponent<MeshRendererComponent>().material.roughness == 2,
          "metallic edits preserve out-of-range roughness");
    materials[1]->setValue(.7);
    Check(selected().GetComponent<MeshRendererComponent>().material.metallic == .4f,
          "roughness edits preserve metallic");

    auto* alphaMode = window.findChild<LuxUI::ComboBox*>(LUX_UI_TEXT("materialAlphaMode"));
    auto* alphaCutoff = window.findChild<LuxUI::DoubleSpinBox*>(LUX_UI_TEXT("materialAlphaCutoff"));
    auto* doubleSided = window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("materialDoubleSided"));
    auto* mipmaps = window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("materialMipmaps"));
    auto* address = window.findChild<LuxUI::ComboBox*>(LUX_UI_TEXT("materialAddressMode"));
    auto* anisotropic = window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("materialAnisotropic"));
    auto* instancing = window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("materialGpuInstancing"));
    Check(instancing && !instancing->isChecked(), "inspector exposes optional GPU instancing");
    instancing->setChecked(true);
    Check(selected().GetComponent<MeshRendererComponent>().material.gpuInstancing,
          "GPU instancing reaches the selected material");
    undo->undo();
    Check(!instancing->isChecked() &&
              !selected().GetComponent<MeshRendererComponent>().material.gpuInstancing,
          "GPU instancing undo restores both material and inspector");
    undo->redo();
    auto* specularAA =
        window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("materialSpecularAntialiasing"));
    Check(alphaMode && alphaCutoff && doubleSided && mipmaps && address && anisotropic &&
              specularAA,
          "material mode and sampling controls exist");
    Check(!specularAA->isChecked(), "existing materials start with specular antialiasing disabled");
    specularAA->setChecked(true);
    Check(selected().GetComponent<MeshRendererComponent>().material.specularAntialiasing,
          "specular antialiasing edits reach the scene");
    undo->undo();
    Check(!selected().GetComponent<MeshRendererComponent>().material.specularAntialiasing,
          "specular antialiasing undo restores the scene");
    undo->redo();
    alphaMode->setCurrentIndex(2);
    Check(selected().GetComponent<MeshRendererComponent>().material.alphaMode ==
              MaterialAlphaMode::Blend,
          "alpha mode edits reach the scene");
    undo->undo();
    Check(selected().GetComponent<MeshRendererComponent>().material.alphaMode ==
              MaterialAlphaMode::Mask,
          "alpha mode undo restores the scene");
    undo->redo();
    alphaMode->setCurrentIndex(1);
    alphaCutoff->setValue(.6);
    doubleSided->setChecked(false);
    mipmaps->setChecked(false);
    address->setCurrentIndex(0);
    anisotropic->setChecked(false);
    auto* normalScale = window.findChild<LuxUI::DoubleSpinBox*>(LUX_UI_TEXT("materialNormalScale"));
    auto* aoStrength =
        window.findChild<LuxUI::DoubleSpinBox*>(LUX_UI_TEXT("materialOcclusionStrength"));
    Check(normalScale && aoStrength, "PBR map controls exist");
    normalScale->setValue(2);
    aoStrength->setValue(.4);
    const auto& editedMaterial = selected().GetComponent<MeshRendererComponent>().material;
    Check(editedMaterial.alphaCutoff == .6f && !editedMaterial.doubleSided &&
              !editedMaterial.textureSampling.mipmaps &&
              editedMaterial.textureSampling.addressMode == TextureAddressMode::Clamp &&
              !editedMaterial.textureSampling.anisotropic && editedMaterial.normalScale == 2 &&
              editedMaterial.occlusionStrength == .4f && editedMaterial.specularAntialiasing &&
              editedMaterial.gpuInstancing,
          "material controls preserve authored settings");
    auto* tileGroup = Group(window, "TILEMAP");
    const auto dimensions = tileGroup->findChildren<LuxUI::SpinBox*>();
    dimensions[0]->setValue(9);
    auto tilemap = selected().GetComponent<TilemapComponent>();
    Check(tilemap.width == 9 && tilemap.height == 8 && tilemap.tileSize == .01234567f &&
              tilemap.Get(0, 0) == 3,
          "resizing a tilemap preserves precise sub-minimum tile size and painted cells");
    dimensions[1]->setValue(10);
    tilemap = selected().GetComponent<TilemapComponent>();
    Check(tilemap.width == 9 && tilemap.height == 10 && tilemap.tileSize == .01234567f,
          "height edits preserve other tilemap fields");

    auto* physics = Group(window, "2D PHYSICS");
    const auto physicsFields = physics->findChildren<LuxUI::DoubleSpinBox*>();
    LuxUI::CheckBox* trigger = nullptr;
    for (auto* checkbox : physics->findChildren<LuxUI::CheckBox*>())
        if (checkbox->text() == LUX_UI_TEXT("트리거"))
            trigger = checkbox;
    Check(trigger != nullptr && physicsFields.size() == 5, "physics fields exist");
    trigger->setChecked(true);
    auto actualCollider = selected().GetComponent<BoxCollider2DComponent>();
    Check(actualCollider.size.x == originalCollider.size.x &&
              actualCollider.size.y == originalCollider.size.y &&
              actualCollider.offset.x == originalCollider.offset.x &&
              actualCollider.offset.y == originalCollider.offset.y && actualCollider.isTrigger,
          "trigger toggles preserve every precise and out-of-range collider field");
    auto actualBody = selected().GetComponent<Rigidbody2DComponent>();
    Check(actualBody.gravityScale == -1 && actualBody.mass == 4.567891f &&
              actualBody.velocity.x == 1.234567f && actualBody.velocity.y == 2.345678f,
          "collider edits preserve negative gravity and all rigidbody values");
    physicsFields[1]->setValue(2);
    actualCollider = selected().GetComponent<BoxCollider2DComponent>();
    Check(actualCollider.size.x == 2 && actualCollider.size.y == originalCollider.size.y &&
              actualCollider.offset.x == originalCollider.offset.x &&
              actualCollider.offset.y == originalCollider.offset.y,
          "one collider dimension edit preserves other dimensions and offsets");
    window.findChild<LuxUI::CheckBox*>(LUX_UI_TEXT("editorCollider2D"))->setChecked(false);
    Check(!selected().HasComponent<BoxCollider2DComponent>() &&
              selected().GetComponent<Rigidbody2DComponent>().gravityScale == -1,
          "removing a collider preserves the body's negative gravity");
    undo->undo();
    Check(selected().HasComponent<BoxCollider2DComponent>() &&
              selected().GetComponent<Rigidbody2DComponent>().gravityScale == -1,
          "undo restores collider removal without changing gravity");
    undo->redo();
    Check(!selected().HasComponent<BoxCollider2DComponent>() &&
              selected().GetComponent<Rigidbody2DComponent>().gravityScale == -1,
          "redo preserves independent body fields");
    physics->findChild<LuxUI::ComboBox*>()->setCurrentIndex(0);
    Check(selected().GetComponent<Rigidbody2DComponent>().gravityScale == -1,
          "changing body type also preserves negative gravity");

    LuxUI::CheckBox* loop = nullptr;
    for (auto* checkbox : window.findChild<LuxUI::DockWidget*>(LUX_UI_TEXT("AnimationWorkspace"))
                              ->findChildren<LuxUI::CheckBox*>())
        if (checkbox->text() == LUX_UI_TEXT("반복 재생"))
            loop = checkbox;
    Check(loop != nullptr, "animation loop control exists");
    loop->setChecked(false);
    Check(!selected().GetComponent<AnimationComponent>().clip.loop &&
              selected().GetComponent<AnimationComponent>().clip.duration == originalDuration,
          "loop changes preserve precise animation duration above the UI range");
    undo->undo();
    Check(selected().GetComponent<AnimationComponent>().clip.loop &&
              selected().GetComponent<AnimationComponent>().clip.duration == originalDuration,
          "animation loop undo preserves the exact duration");
    undo->redo();
    Check(selected().GetComponent<AnimationComponent>().clip.duration == originalDuration,
          "animation loop redo preserves the exact duration");
    Check(window.GetDocument().Save(), "edited scene saves");
    EditorDocument reopened;
    Check(reopened.Open(path.toUtf8().toStdString()), "edited scene reopens");
    reopened.Select(selected().GetId());
    CheckTransform(reopened.GetSelected().GetComponent<TransformComponent>(), expectedTransform);
    Check(reopened.GetSelected().GetComponent<PointLightComponent>() == light,
          "reopened inspector scene preserves the disabled light");
    Check(reopened.GetSelected().GetComponent<MeshRendererComponent>().material.gpuInstancing,
          "save and reopen preserve GPU instancing");
    Check(reopened.GetSelected().GetComponent<AnimationComponent>().clip.duration ==
              originalDuration,
          "save and reopen preserve untouched precision");
}
} // namespace

int main(int argc, char** argv) {
    LuxUI::Application app(argc, argv);
    LuxUI::CoreApplication::setOrganizationName(LUX_UI_TEXT("LuxEngineTests"));
    LuxUI::CoreApplication::setApplicationName(LUX_UI_TEXT("LuxEditorInspectorTests"));
    LuxUI::TemporaryDir settings, files;
    if (!settings.isValid() || !files.isValid())
        return 1;
    LuxUI::Settings::setDefaultFormat(LuxUI::Settings::IniFormat);
    LuxUI::Settings::setPath(LuxUI::Settings::IniFormat, LuxUI::Settings::UserScope,
                             settings.path());
    try {
        TestFields(app, files.path());
        std::cout << "Inspector field preservation checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
