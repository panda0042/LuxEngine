#include <LuxEditor/Project/EditorProject.hpp>
#include <LuxEditor/Project/PathEncoding.hpp>
#include <LuxEditor/Scene/EditorDocument.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>
#include <LuxEngine/Testing/SceneSaveFault.hpp>
#include <LuxUI/Widgets.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace LuxEngine;
using namespace LuxEditor;

void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Files {
    fs::path root = fs::weakly_canonical(fs::temp_directory_path()) /
                    ("lux-scene-documents-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    Files() {
        fs::create_directories(root);
    }

    ~Files() {
        LuxEngine::Testing::ClearSaveFaults();
        std::error_code error;
        fs::remove_all(root, error);
    }
};

std::string Bytes(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    Check(input.is_open(), "fixture file can be read");
    return {std::istreambuf_iterator<char>(input), {}};
}

std::string Snapshot(Scene* scene) {
    std::string data;
    Check(scene && scene->SerializeToString(data), "scene snapshot serializes");
    return data;
}

void TestFirstSaveKeepsRelativeAssets() {
    Files files;
    const auto directory = files.root / "Scenes";
    fs::create_directories(directory);
    const auto texture = files.root / "Badge.png";
    std::ofstream(texture) << "asset path fixture";

    struct WorkingDirectory {
        fs::path previous = fs::current_path();

        ~WorkingDirectory() {
            std::error_code error;
            fs::current_path(previous, error);
        }
    } workingDirectory;

    fs::current_path(files.root);

    EditorDocument document;
    const auto id = document.CreateEntity("Badge").GetId();
    document.GetScene().AddComponent<SpriteRendererComponent>(id).texturePath = "Badge.png";
    const auto draft = Snapshot(&document.GetScene());
    const auto file = PathUtf8(directory / "First.lux");
    Check(document.SaveAs(file), "first save with a relative texture succeeds");
    Scene disk;
    Check(disk.Deserialize(file), "the first save can be reopened");
    for (const auto* scene : {&document.GetScene(), &disk}) {
        const auto& path = scene->GetComponent<SpriteRendererComponent>(id).texturePath;
        Check(fs::equivalent(PathFromUtf8(scene->ResolveAssetPath(path)), texture),
              "the texture remains accessible in both the live scene and saved file");
    }
    Check(document.ReplaceSceneFromData(document.GetActiveTabId(), draft, id, std::string{}),
          "a history snapshot captured before the first save can be restored");
    const auto& restored = document.GetScene();
    const auto& path = restored.GetComponent<SpriteRendererComponent>(id).texturePath;
    Check(fs::equivalent(PathFromUtf8(restored.ResolveAssetPath(path)), texture),
          "undo across the first save keeps the original texture");
}

void TestTabsAndHistory() {
    Files files;
    EditorDocument document;
    const auto first = document.GetActiveTabId();
    const auto firstPath = PathUtf8(files.root / PathFromUtf8("첫 번째 씬.lux"));
    const auto secondPath = PathUtf8(files.root / "second.lux");
    auto hero = document.CreateEntity("Hero");
    hero.GetComponent<TransformComponent>().position.x = 3;
    Check(document.SaveAs(firstPath), "first tab saves");
    const auto before = Snapshot(document.GetScene(first));
    document.GetScene().CreateEntity("First local edit");
    document.MarkDirty();
    const auto edited = Snapshot(document.GetScene(first));

    const auto second = document.NewTab();
    Check(first != second && document.ListTabs().size() == 2, "new scenes have stable tab IDs");
    document.CreateEntity("Second");
    Check(document.SaveAs(secondPath), "second tab saves independently");
    Check(document.IsDirty(first) && !document.IsDirty(second), "each tab retains its dirty state");
    Check(document.GetSelectedId(first) == hero.GetId(), "inactive tab retains selection");
    Check(document.GetScene(first)->GetEntityCount() == 2 &&
              document.GetScene(second)->GetEntityCount() == 1,
          "scene contents are independent");
    Check(document.ReplaceSceneFromData(first, before, hero.GetId()),
          "history can restore an inactive scene by stable ID");
    Check(document.GetActiveTabId() == second && document.GetScene(first)->GetEntityCount() == 1 &&
              document.GetScene(second)->GetEntityCount() == 1,
          "inactive history does not switch or overwrite the active scene");
    Check(document.ReplaceSceneFromData(first, edited, hero.GetId()), "redo restores the same tab");
    Check(!document.ReplaceSceneFromData(first, "broken", {}) &&
              Snapshot(document.GetScene(first)) == edited,
          "invalid history preserves the target scene");
    Check(!document.ActivateTab(0) && document.GetActiveTabId() == second,
          "unknown tab activation is harmless");

    const auto count = document.ListTabs().size();
    Check(document.OpenTab(firstPath) == first && document.ListTabs().size() == count &&
              document.IsDirty() && document.GetScene().GetEntityCount() == 2,
          "reopening an existing tab activates its unsaved contents");
    const auto alias = files.root / "hardlink.lux";
    std::error_code error;
    fs::create_hard_link(PathFromUtf8(firstPath), alias, error);
    if (!error)
        Check(document.OpenTab(PathUtf8(alias)) == first && document.ListTabs().size() == count,
              "physical file aliases do not create duplicate editable tabs");
    Check(document.ActivateTab(second), "second tab activates");
    Check(document.Save(first) && document.GetActiveTabId() == second && !document.IsDirty(first),
          "saving an inactive tab preserves the active document");
    const auto savedFirst = Bytes(PathFromUtf8(firstPath));
    const auto savedSecond = Bytes(PathFromUtf8(secondPath));
    document.CreateEntity("Second local edit");
    const auto secondSnapshot = Snapshot(document.GetScene(second));
    std::string preflightError;
    Check(document.CanSave(first, preflightError) && document.CanSave(second, preflightError),
          "save preflight accepts unchanged disk state");
    std::ofstream(PathFromUtf8(firstPath), std::ios::binary | std::ios::trunc) << "external change";
    Check(!document.CanSave(first, preflightError) && !preflightError.empty() &&
              Bytes(PathFromUtf8(secondPath)) == savedSecond && document.IsDirty(second),
          "preflight detects conflicts without writing other tabs");
    std::ofstream(PathFromUtf8(firstPath), std::ios::binary | std::ios::trunc) << savedFirst;
    Check(document.CanSave(first, preflightError), "save preflight retries after repair");
    Check(!document.SaveAs(firstPath) && document.IsDirty() && document.GetPath() == secondPath &&
              Bytes(PathFromUtf8(firstPath)) == savedFirst,
          "Save As cannot overwrite a scene open in another tab");
    Check(!document.Open(firstPath) && document.GetActiveTabId() == second &&
              Snapshot(document.GetScene(second)) == secondSnapshot,
          "legacy replacement Open cannot silently duplicate another tab's file");
    Check(!document.OpenTab(PathUtf8(files.root / "missing.lux")) &&
              document.GetActiveTabId() == second && document.ListTabs().size() == count,
          "failed tab open leaves the workspace intact");
    LuxEngine::Testing::InjectSaveFault(LuxEngine::Testing::SaveFault::DiskFull);
    Check(!document.Save() && document.IsDirty() && Bytes(PathFromUtf8(secondPath)) == savedSecond,
          "failed tab save preserves bytes and dirty state");
    LuxEngine::Testing::ClearSaveFaults();
    Check(!document.CloseTab(second) && document.GetActiveTabId() == second,
          "dirty tabs require explicit discard authorization");
    Check(document.CloseTab(second, true) && document.GetActiveTabId() == first,
          "closing the active tab chooses a remaining scene");
    Check(!document.GetScene(second) && !document.ReplaceSceneFromData(second, before, {}),
          "closed tab history cannot target a different document");
    const auto lastEntity = document.GetSelected();
    Check(document.CloseTab(first, true) && document.ListTabs().size() == 1 &&
              document.GetActiveTabId() != first && document.GetScene().GetEntityCount() == 0 &&
              !document.IsDirty() && document.GetPath().empty() && !lastEntity,
          "closing the final tab creates a fresh document and invalidates old handles");
    const auto previous = document.GetActiveTabId();
    document.NewTab();
    document.ResetTabs();
    Check(document.ListTabs().size() == 1 && document.GetActiveTabId() != previous &&
              !document.GetScene(previous),
          "project reset retires all tab IDs rather than reusing them");
}

void TestInvalidFilePaths() {
    Files files;

    struct WorkingDirectory {
        fs::path previous = fs::current_path();

        explicit WorkingDirectory(const fs::path& root) {
            fs::current_path(root);
        }

        ~WorkingDirectory() {
            std::error_code error;
            fs::current_path(previous, error);
        }
    } directory(files.root);

    EditorDocument document;
    document.CreateEntity("Saved");
    const auto file = files.root / "original.lux";
    Check(document.SaveAs(PathUtf8(file)), "invalid-path document fixture saves");
    const auto saved = Bytes(file);
    const auto active = document.GetActiveTabId();
    document.CreateEntity("Unsaved");
    const auto snapshot = Snapshot(document.GetScene(active));
    const auto selected = document.GetSelectedId(active);
    const auto warning = document.GetLoadWarning();
    const auto count = document.ListTabs().size();
    const std::string invalid = std::string("original.lux") + '\0' + "suffix";
    Check(!document.SaveAs(invalid) && Bytes(file) == saved && document.IsDirty() &&
              document.GetPath() == PathUtf8(file),
          "relative NUL save paths preserve the file, document path and dirty state");
    Check(!document.OpenTab(invalid) && document.GetActiveTabId() == active &&
              document.GetScene().GetEntityCount() == 2,
          "invalid open paths preserve all existing document state");
    const auto preserved = [&] {
        return document.GetActiveTabId() == active && document.ListTabs().size() == count &&
               document.GetPath() == PathUtf8(file) && document.IsDirty() &&
               document.GetSelectedId(active) == selected && document.GetLoadWarning() == warning &&
               Snapshot(document.GetScene(active)) == snapshot && Bytes(file) == saved;
    };
    const auto candidate = std::make_shared<Scene>();
    candidate->CreateEntity("Pending");
    candidate->SetSourcePath(PathUtf8(file));
    const auto candidateSnapshot = Snapshot(candidate.get());
    const bool adoptionRejected = !document.AdoptTab(invalid, candidate) && preserved() &&
                                  candidate->GetSourcePath() == PathUtf8(file) &&
                                  Snapshot(candidate.get()) == candidateSnapshot;
    const bool recoveryRejected = !document.Recover(invalid, PathUtf8(file)) && preserved();
    std::cout << "invalid adoption rejected=" << adoptionRejected
              << " invalid recovery rejected=" << recoveryRejected << '\n';
    Check(adoptionRejected && recoveryRejected,
          "NUL adoption and recovery paths reject requests without replacing document state");
    Check(!document.Recover(PathUtf8(file), invalid) && preserved(),
          "invalid autosave paths preserve all existing document state");
    Check(document.AdoptTab("", candidate) && document.GetPath().empty() &&
              document.ListTabs().size() == count + 1 &&
              candidate->GetSourcePath() == PathUtf8(file),
          "valid scenes can still be adopted without a file path");
}

void TestMeshAssetPaths() {
    Files files;
    const auto model = files.root / PathFromUtf8("곡면 모델.obj");
    std::ofstream(model) << "v -1 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nf 1//1 2//1 3//1\n";
    const auto first = files.root / "Scenes" / "First.lux";
    const auto second = files.root / "Moved" / "Scenes" / "Second.lux";
    fs::create_directories(first.parent_path());
    fs::create_directories(second.parent_path());
    EditorDocument document;
    auto entity = document.CreateEntity("Mesh");
    entity.AddComponent<MeshRendererComponent>().meshPath = PathUtf8(model);
    Check(document.SaveAs(PathUtf8(first)), "mesh scene saves with a relative on-disk asset path");
    Scene disk;
    Check(
        disk.Deserialize(PathUtf8(first)) &&
            fs::equivalent(PathFromUtf8(disk.ResolveAssetPath(
                               disk.GetComponent<MeshRendererComponent>(entity.GetId()).meshPath)),
                           model),
        "direct scene loading resolves asset paths against the source scene");
    entity.GetComponent<MeshRendererComponent>().meshPath =
        GenericPathUtf8(model.lexically_relative(first.parent_path()));
    const auto previousSource = document.GetScene().GetSourcePath();
    std::string undoState;
    Check(document.GetScene().SerializeToString(undoState), "relative undo snapshot saves");
    Check(
        document.SaveAs(PathUtf8(second)) && disk.Deserialize(PathUtf8(second)) &&
            fs::equivalent(PathFromUtf8(disk.ResolveAssetPath(
                               disk.GetComponent<MeshRendererComponent>(entity.GetId()).meshPath)),
                           model),
        "Save As rebases mesh paths without changing the referenced model");
    const auto id = entity.GetId();
    Check(entity.IsValid() &&
              fs::equivalent(PathFromUtf8(document.GetScene().ResolveAssetPath(
                                 entity.GetComponent<MeshRendererComponent>().meshPath)),
                             model),
          "live handles resolve the same asset immediately after Save As");
    Check(document.ReplaceSceneFromData(document.GetActiveTabId(), undoState, id, previousSource) &&
              fs::equivalent(
                  PathFromUtf8(document.GetScene().ResolveAssetPath(
                      document.GetScene().GetComponent<MeshRendererComponent>(id).meshPath)),
                  model),
          "undo restores relative paths against their captured scene directory");
    EditorDocument reopened;
    Check(reopened.Open(PathUtf8(second)) &&
              fs::equivalent(PathFromUtf8(reopened.GetScene().ResolveAssetPath(
                                 reopened.GetScene()
                                     .GetComponent<MeshRendererComponent>(entity.GetId())
                                     .meshPath)),
                             model),
          "composed editor scenes retain the same mesh resource after reopening");
    Scene owner;
    std::string error;
    SceneManager manager;
    Check(manager.AddSceneInstance(owner, second, SceneReferenceMode::Nested, error) != 0,
          "mesh scene can be instanced from another directory");
    bool found = false;
    for (auto object : owner.GetEntities())
        if (const auto* mesh = object.TryGetComponent<MeshRendererComponent>())
            found |= fs::equivalent(PathFromUtf8(owner.ResolveAssetPath(mesh->meshPath)), model);
    Check(found, "instanced mesh paths preserve their original owning scene");
}

void TestBaseColorPaths() {
    Files files;
    const auto texture = files.root / PathFromUtf8("기본 색상.PnG");
    LuxUI::Image image(2, 2, LuxUI::Image::Format_RGBA8888);
    image.fill(LuxUI::Color(128, 70, 20));
    Check(image.save(LuxUI::String::fromUtf8(PathUtf8(texture)), "PNG"), "texture fixture writes");
    const auto first = files.root / "Scenes/First.lux";
    const auto second = files.root / "Moved/Scenes/Second.lux";
    fs::create_directories(first.parent_path());
    fs::create_directories(second.parent_path());
    EditorDocument document;
    const auto entity = document.CreateEntity("Textured cube");
    document.GetScene()
        .AddComponent<MeshRendererComponent>(entity.GetId())
        .material.baseColorTexture = PathUtf8(texture);
    const auto environment = files.root / "Assets" / PathFromUtf8("환경.HDR");
    fs::create_directories(environment.parent_path());
    {
        std::ofstream output(environment, std::ios::binary);
        output << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
        const unsigned char pixels[8] = {128, 128, 128, 129, 64, 64, 64, 129};
        output.write(reinterpret_cast<const char*>(pixels), 8);
    }
    auto settings = document.GetScene().GetSettings();
    settings.render3D.mode = Render3DMode::Pbr;
    settings.render3D.environmentPath = PathUtf8(environment);
    Check(document.GetScene().SetSettings(settings), "environment fixture settings apply");
    Check(document.SaveAs(PathUtf8(first)) && document.SaveAs(PathUtf8(second)),
          "textured default cubes can be saved and moved without an OBJ path");
    Scene disk;
    Check(disk.Deserialize(PathUtf8(second)), "version 6 textured environment scene reopens");
    const auto path =
        disk.GetComponent<MeshRendererComponent>(entity.GetId()).material.baseColorTexture;
    Check(PathFromUtf8(path).is_relative() &&
              fs::equivalent(PathFromUtf8(disk.ResolveAssetPath(path)), texture),
          "Save As preserves portable texture paths against the new scene owner");
    const auto& envPath = disk.GetSettings().render3D.environmentPath;
    Check(PathFromUtf8(envPath).is_relative() &&
              fs::equivalent(PathFromUtf8(disk.ResolveAssetPath(envPath)), environment),
          "v6 Save As preserves environment path against new scene owner");
    EditorDocument reopened;
    Check(reopened.Open(PathUtf8(second)), "textured editor scene opens");
    Scene owner;
    SceneManager manager;
    std::string error;
    Check(manager.AddSceneInstance(owner, second, SceneReferenceMode::Nested, error) != 0,
          "textured scenes can be instanced");
    bool found = false;
    for (auto object : owner.GetEntities())
        if (const auto* mesh = object.TryGetComponent<MeshRendererComponent>())
            found |= fs::equivalent(
                PathFromUtf8(owner.ResolveAssetPath(mesh->material.baseColorTexture)), texture);
    Check(found, "nested texture paths retain their original source owner");
}

void TestAdoptionAndDuplication() {
    Files files;
    EditorDocument document;
    const auto original = document.GetActiveTabId();
    auto parent = document.CreateEntity("Parent");
    auto child = document.CreateEntity("Child");
    parent.GetComponent<TransformComponent>().position = {5, 6, 0};
    child.GetComponent<TransformComponent>().position = {2, 3, 0};
    Check(document.GetScene().SetParent(child.GetId(), parent.GetId(), false),
          "duplicate fixture hierarchy attaches");
    const auto before = Snapshot(document.GetScene(original));
    const auto copiedPath = PathUtf8(files.root / "copy.lux");
    const auto copied = document.DuplicateTab(original, copiedPath);
    Check(copied && copied != original && document.GetPath() == copiedPath && !document.IsDirty(),
          "scene duplication creates a separately saved tab");
    Check(Snapshot(document.GetScene(copied)) == before && document.IsDirty(original),
          "duplication preserves hierarchy and does not mark its source saved");
    document.GetScene().GetComponent<TagComponent>(child.GetId()).tag = "Copy only";
    document.MarkDirty();
    Check(document.GetScene(original)->GetComponent<TagComponent>(child.GetId()).tag == "Child",
          "copied scene data does not alias its source");
    const auto count = document.ListTabs().size();
    Check(!document.DuplicateTab(original, copiedPath) && document.ListTabs().size() == count,
          "duplicate refuses existing target files");

    const auto lateResult = std::make_shared<Scene>();
    lateResult->CreateEntity("Stale async result");
    Check(document.AdoptTab(copiedPath, lateResult) == copied &&
              document.GetScene().GetComponent<TagComponent>(child.GetId()).tag == "Copy only" &&
              document.IsDirty(),
          "a late asynchronous result never overwrites an already open dirty tab");
    const auto adoptedPath = PathUtf8(files.root / "adopted.lux");
    const auto adopted = document.AdoptTab(adoptedPath, lateResult);
    Check(adopted && document.GetScene().GetEntityCount() == 1,
          "a loaded independent scene can be adopted without a disk reparse");
    Check(!document.AdoptTab(PathUtf8(files.root / "alias.lux"), lateResult),
          "two editable tabs cannot share one mutable scene instance");
    Check(!document.AdoptTab("", {}) && document.GetActiveTabId() == adopted,
          "null asynchronous results do not mutate tabs");
}

void TestExternalSceneChanges() {
    Files files;
    const auto path = files.root / "shared.lux";
    const auto filename = PathUtf8(path);
    EditorDocument first, second;
    first.CreateEntity("Original");
    Check(first.SaveAs(filename) && second.OpenTab(filename), "shared scene opens independently");
    const auto originalTimestamp = std::filesystem::last_write_time(path);
    const auto originalLength = std::filesystem::file_size(path);
    auto secondEntities = second.GetScene().GetEntities();
    secondEntities.front().GetComponent<TagComponent>().tag = "External";
    second.MarkDirty();
    Check(second.Save() && std::filesystem::file_size(path) == originalLength,
          "external edit saves with the same length");
    std::filesystem::last_write_time(path, originalTimestamp);
    const auto savedBySecond = Bytes(path);
    first.CreateEntity("Local change");
    Check(!first.Save() && !first.SaveAs(filename) && first.IsDirty() &&
              first.GetScene().GetEntityCount() == 2 && Bytes(path) == savedBySecond,
          "a stale editor cannot replace the other writer's scene even at the same file size and "
          "time");
    const auto copy = PathUtf8(files.root / "local-copy.lux");
    Check(first.SaveAs(copy) && first.Save() && Bytes(path) == savedBySecond,
          "Save As to a new path preserves both editors' changes");
}

void TestExternalAliasesAndNativePaths() {
    Files files;
    EditorDocument document;
    const auto first = document.GetActiveTabId();
    const auto a = files.root / "first.lux", b = files.root / "second.lux";
    document.CreateEntity("First");
    Check(document.SaveAs(PathUtf8(a)), "alias first scene saves");
    const auto second = document.NewTab();
    document.CreateEntity("Second");
    Check(document.SaveAs(PathUtf8(b)), "alias second scene saves");
    fs::remove(b);
    std::error_code error;
    fs::create_hard_link(a, b, error);
    if (!error) {
        Check(document.FindTabByPath(PathUtf8(b)) == second,
              "exact tab paths remain preferred after external file replacement");
        Check(document.ActivateTab(first), "alias source activates");
        document.CreateEntity("Unsaved");
        const auto bytes = Bytes(a);
        Check(!document.SaveAs(PathUtf8(b)) && !document.Save() && Bytes(a) == bytes &&
                  Bytes(b) == bytes && document.IsDirty(),
              "all other tabs are checked even when the first alias match is the current tab");
    }
    const auto dangling = files.root / "dangling.lux";
    error.clear();
    fs::create_symlink(files.root / "absent.lux", dangling, error);
    if (!error)
        Check(!document.DuplicateTab(first, PathUtf8(dangling)) && fs::is_symlink(dangling),
              "duplication preserves an existing dangling symbolic link");

    fs::create_directories(files.root / "inside");
    fs::create_directories(files.root / "outside/child");
    Scene firstScene, secondScene;
    firstScene.CreateEntity("Native first");
    secondScene.CreateEntity("Native second");
    Check(firstScene.Serialize(PathUtf8(files.root / "inside/native.lux")) &&
              secondScene.Serialize(PathUtf8(files.root / "outside/native.lux")),
          "native traversal fixtures save");
    const auto link = files.root / "inside/link";
    error.clear();
    fs::create_directory_symlink(files.root / "outside/child", link, error);
    if (error)
        return;

    struct CurrentDirectory {
        fs::path previous = fs::current_path();

        ~CurrentDirectory() {
            std::error_code error;
            fs::current_path(previous, error);
        }
    } restoreDirectory;

    fs::current_path(files.root);
    const auto requested = fs::path("inside/link/../native.lux");
    Scene expected;
    Check(expected.Deserialize(PathUtf8(requested)), "native path traversal opens its actual file");
    EditorDocument native;
    Check(native.Open(PathUtf8(requested)) && Snapshot(&native.GetScene()) == Snapshot(&expected),
          "relative paths are anchored without collapsing symbolic-link parent traversal");
    const auto originalFile = fs::canonical(requested);
    fs::current_path(files.root / "inside");
    native.CreateEntity("Saved after CWD changed");
    Check(native.Save(), "relative scene save remains anchored after working-directory change");
    Scene saved;
    Check(saved.Deserialize(PathUtf8(originalFile)) && saved.GetEntityCount() == 2,
          "saving uses the document's original physical destination");
}

void TestStartScene() {
    Files files;
    std::string error;
    auto project = EditorProject::Create(files.root / PathFromUtf8("한글 프로젝트"), "씬 검사",
                                         ProjectTemplate::Empty, error);
    Check(project.has_value(), "start-scene project creates");
    const auto original = project->GetSceneFile();
    const auto next = original.parent_path().parent_path() / PathFromUtf8("Levels/첫 시작.lux");
    fs::create_directories(next.parent_path());
    Scene scene;
    scene.CreateEntity("Different entry scene");
    Check(scene.Serialize(PathUtf8(next)), "alternate entry scene saves");
    Check(project->SetStartScene(next.lexically_relative(project->GetFile().parent_path()), error),
          "start scene accepts a valid relative project path");
    auto reopened = EditorProject::Open(project->GetFile(), error);
    Check(reopened && fs::equivalent(reopened->GetSceneFile(), next),
          "start-scene selection survives project reload");
    const auto descriptor = Bytes(project->GetFile());
    const auto outside = files.root / "outside.lux";
    Check(scene.Serialize(PathUtf8(outside)), "external scene fixture saves");
    Check(!project->SetStartScene(outside, error) && Bytes(project->GetFile()) == descriptor &&
              fs::equivalent(project->GetSceneFile(), next),
          "external start-scene rejection preserves the project descriptor");
    const auto invalid = project->GetFile().parent_path() / "broken.lux";
    std::ofstream(invalid) << "invalid scene";
    Check(!project->SetStartScene(invalid, error) && Bytes(project->GetFile()) == descriptor,
          "invalid start-scene rejection preserves metadata");
    Check(!project->SetStartScene("missing.lux", error), "missing start scene is rejected");

    const auto alias = project->GetFile().parent_path() / "outside-link.lux";
    std::error_code ec;
    fs::create_symlink(outside, alias, ec);
    if (!ec)
        Check(!project->SetStartScene(alias, error) && Bytes(project->GetFile()) == descriptor,
              "symlink aliases cannot escape the project start-scene boundary");

    // A failed metadata replacement must not leave the in-memory start path half updated.
    fs::remove(project->GetFile());
    fs::create_directory(project->GetFile());
    Check(!project->SetStartScene(original, error) && fs::equivalent(project->GetSceneFile(), next),
          "failed project save preserves the selected start scene");
}

void TestIndependentAutosaves() {
    Files files;
    std::string error;
    auto first =
        EditorProject::Create(files.root / "autosaves", "Sessions", ProjectTemplate::Empty, error);
    Check(bool(first), "first autosave session opens");
    auto second = EditorProject::Open(first->GetFile(), error);
    Check(bool(second), "second autosave session opens");
    const auto source = first->GetSceneFile();
    const auto original = Bytes(source);
    Scene a, b;
    a.CreateEntity("Only A");
    b.CreateEntity("Only B");
    const auto beforeA = Snapshot(&a);
    const auto beforeB = Snapshot(&b);
    Check(first->SaveAutosave(source, a, error), "first session autosaves");
    const auto fileA = first->GetAutosaveFile(source);
    const auto bytesA = Bytes(fileA);
    Check(second->SaveAutosave(source, b, error), "second session autosaves");
    const auto fileB = second->GetAutosaveFile(source);
    const auto bytesB = Bytes(fileB);
    Check(fileA != fileB && bytesA != bytesB && Bytes(fileA) == bytesA,
          "independent sessions must keep both recovery copies");
    fs::last_write_time(fileB, fs::last_write_time(fileA) + std::chrono::seconds(2));
    auto observer = EditorProject::OpenForRecovery(first->GetFile(), error);
    Check(observer && observer->HasNewerAutosave(source) &&
              observer->GetAutosaveFile(source) == fileB && !observer->ClearAutosave(source) &&
              Bytes(fileB) == bytesB,
          "finding a recovery does not grant deletion rights");
    auto tab = *first;
    Check(tab.ClearAutosave(source) && !fs::exists(fileA) && Bytes(fileB) == bytesB &&
              !first->ClearAutosave(source) && Bytes(fileB) == bytesB,
          "a copied tab clears only its own recovery, even on repeat");
    Check(observer->GetAutosaveFile(source) == fileB,
          "recovery survives removal of the first slot");
    {
        LuxUI::LockFile lock(LuxUI::String::fromStdU16String(fileB.u16string()) +
                             LUX_UI_TEXT(".lux-save-lock"));
        Check(lock.tryLock() && !second->ClearAutosave(source) && Bytes(fileB) == bytesB,
              "cleanup respects a concurrent writer");
    }
    std::ofstream(fileB, std::ios::binary | std::ios::trunc) << bytesA;
    Check(!second->ClearAutosave(source) && Bytes(fileB) == bytesA &&
              !second->SaveAutosave(source, b, error) && !error.empty() && Bytes(fileB) == bytesA,
          "changed recovery cannot be removed or overwritten");
    std::ofstream(fileB, std::ios::binary | std::ios::trunc) << bytesB;
    Check(second->SaveAutosave(source, b, error) && second->GetAutosaveFile(source) == fileB &&
              second->ClearAutosave(source) && !fs::exists(fileB) &&
              !observer->HasNewerAutosave(source) && Bytes(source) == original &&
              Snapshot(&a) == beforeA && Snapshot(&b) == beforeB,
          "retry preserves both live scenes and the original file without duplicate autosaves");
    LuxUI::LockFile writer(LuxUI::String::fromStdU16String(fileA.u16string()) +
                           LUX_UI_TEXT(".lux-save-lock"));
    Check(writer.tryLock() && observer->SaveAutosave(source, b, error) && error.empty() &&
              observer->GetAutosaveFile(source) != fileA && !fs::exists(fileA) &&
              observer->ClearAutosave(source),
          "a second initial autosave can complete while the first writer still holds its lock");
}

void TestRecoveredAutosaveChanges() {
    Files files;
    std::string error;
    auto writer =
        EditorProject::Create(files.root / "recovery", "Recovery", ProjectTemplate::Empty, error);
    Check(bool(writer), "create a project for concurrent recovery");
    const auto source = writer->GetSceneFile();
    Scene live;
    live.CreateEntity("First version");
    Check(writer->SaveAutosave(source, live, error), "write initial recovery");
    const auto file = writer->GetAutosaveFile(source);
    auto reader = EditorProject::OpenForRecovery(writer->GetFile(), error);
    Check(reader && !reader->RecoverAutosave(source, file, [] { return false; }) &&
              !reader->ClearAutosave(source) && fs::exists(file),
          "failed recovery cannot authorize cleanup");
    Scene restored;
    const auto recover = [&] { return restored.Deserialize(PathUtf8(file)); };
    Check(reader->RecoverAutosave(source, file, recover) && restored.GetEntityCount() == 1,
          "read the first version");
    live.CreateEntity("Second version");
    Check(writer->SaveAutosave(source, live, error),
          "replace recovery after another session read it");
    const auto latest = Bytes(file);
    Check(!reader->ClearAutosave(source) && Bytes(file) == latest && restored.GetEntityCount() == 1,
          "a later recovery version survives stale cleanup");
    Check(reader->RecoverAutosave(source, file, recover) && restored.GetEntityCount() == 2 &&
              reader->ClearAutosave(source) && !fs::exists(file),
          "only a successfully recovered matching version can be cleared");
    Check(writer->SaveAutosave(source, live, error) && Bytes(file) == latest,
          "the original session can autosave again after a recovery was cleared");
}

void TestAutosavePreservation() {
    Files files;
    std::string error;
    auto project =
        EditorProject::Create(files.root / "autosave", "Autosave", ProjectTemplate::Empty, error);
    Check(project.has_value(), "autosave project creates");
    Scene scene;
    auto entity = scene.CreateEntity("Recovery copy");
    const auto source = project->GetSceneFile();
    scene.SetSourcePath(PathUtf8(source));
    Check(project->SaveAutosave(source, scene, error), "initial autosave succeeds");
    Check(scene.GetSourcePath() == PathUtf8(source),
          "autosave does not redirect the live scene's reference context");
    const auto target = project->GetAutosaveFile(source);
    const auto previous = Bytes(target);
    entity.GetComponent<TagComponent>().tag = "Unsaved replacement";
    for (const auto fault : {LuxEngine::Testing::SaveFault::DiskFull,
                             LuxEngine::Testing::SaveFault::ReplaceAccessDenied}) {
        LuxEngine::Testing::InjectSaveFault(fault);
        const bool saved = project->SaveAutosave(source, scene, error);
        LuxEngine::Testing::ClearSaveFaults();
        Check(!saved && Bytes(target) == previous,
              "failed autosave replacement retains the last recovery copy");
    }
    const auto missing = source.parent_path() / "DeletedReference.lux";
    auto reference = scene.CreateEntity("Reference under repair");
    reference.AddComponent<SceneReferenceComponent>().path = PathUtf8(missing);
    scene.CreateEntity("Cached authored content");
    const auto beforeMissingAutosave = Snapshot(&scene);
    Check(project->SaveAutosave(source, scene, error) && error.empty() &&
              Snapshot(&scene) == beforeMissingAutosave &&
              scene.GetSourcePath() == PathUtf8(source),
          "missing references do not prevent autosaving authored repair work");
    const auto missingRecovery = Bytes(target);
    LuxEngine::Testing::InjectSaveFault(LuxEngine::Testing::SaveFault::ReplaceAccessDenied);
    const bool rejectedReplacement = project->SaveAutosave(source, scene, error);
    LuxEngine::Testing::ClearSaveFaults();
    Check(!rejectedReplacement && Bytes(target) == missingRecovery,
          "failed authored autosave retains the previous recovery file");
    EditorDocument recovered;
    Check(
        recovered.Recover(PathUtf8(source), PathUtf8(target)) && recovered.IsDirty() &&
            !recovered.GetLoadWarning().empty() &&
            recovered.GetScene().GetEntityCount() == scene.GetEntityCount() &&
            PathFromUtf8(
                recovered.GetScene().GetComponent<SceneReferenceComponent>(reference.GetId()).path)
                    .lexically_normal() == missing.lexically_normal(),
        "authored autosave recovers cached content and missing reference paths");
    Check(!SceneManager().Load(target, error),
          "authored autosave does not relax missing-reference runtime validation");

    reference.GetComponent<SceneReferenceComponent>().path = PathUtf8(source);
    Check(scene.Serialize(PathUtf8(source)) && project->SaveAutosave(source, scene, error),
          "cyclic references can be autosaved while awaiting repair");
    Check(recovered.Recover(PathUtf8(source), PathUtf8(target)) &&
              !recovered.GetLoadWarning().empty() && !SceneManager().Load(target, error),
          "cyclic authored autosave recovers in the editor while runtime remains strict");
    const auto outside = files.root / "outside-autosave";
    fs::create_directories(outside / "Scenes");
    const auto victim = outside / "Scenes/Main.lux";
    std::ofstream(victim) << "external data must survive";
    const auto victimBytes = Bytes(victim);
    const auto autosaveDirectory = target.parent_path().parent_path();
    fs::remove_all(autosaveDirectory);
    std::error_code ec;
    fs::create_directory_symlink(outside, autosaveDirectory, ec);
    if (!ec)
        Check(project->GetAutosaveFile(source).empty() &&
                  !project->SaveAutosave(source, scene, error) && !project->ClearAutosave(source) &&
                  Bytes(victim) == victimBytes,
              "autosave metadata links cannot overwrite or delete external files");
}

void TestDeletedScriptTarget() {
    Files files;
    const auto path = PathUtf8(files.root / "target.lux");
    EditorDocument document;
    auto actor = document.CreateEntity("Actor");
    auto victim = document.CreateEntity("Target");
    actor.AddComponent<ScriptComponent>("Fixture.Actor", true).fields["Target"] =
        ScriptEntityReference{victim.GetId()};
    Check(document.SaveAs(path) && document.DeleteSelected() && !victim && document.Save() &&
              document.Open(path),
          "save and reopen after deleting the selected target");
    const auto fresh = document.CreateEntity("Unrelated");
    const auto& world = document.GetScene();
    const auto& target = std::get<ScriptEntityReference>(
        world.GetComponent<ScriptComponent>(actor.GetId()).fields.at("Target"));
    Check(fresh.GetId() != victim.GetId() && !world.ResolveScriptEntityReference(target),
          "a new object must not receive a deleted target's script link");
    Check(document.Save() && document.Open(path) && !document.IsDirty(),
          "saving and reopening the unrelated object succeeds");
    const auto& reopened = document.GetScene();
    Check(!reopened.ResolveScriptEntityReference(std::get<ScriptEntityReference>(
              reopened.GetComponent<ScriptComponent>(actor.GetId()).fields.at("Target"))),
          "the deleted target remains unresolved");
}

void TestSaveCompositionBudget() {
    Files files;
    const auto file = files.root / "parent.lux", source = files.root / "child.lux";
    const auto copy = files.root / "copy.lux";
    Scene child;
    child.CreateEntity("Nested");
    Check(child.Serialize(PathUtf8(source)), "save dependency");
    EditorDocument document;
    const auto id = document.CreateEntity("Selection").GetId();
    Check(document.SaveAs(PathUtf8(file)), "save previous version");
    const auto original = Bytes(file), path = document.GetPath();
    const auto tab = document.GetActiveTabId();
    SceneManager manager;
    std::string error;
    for (int i = 0; i < 8; ++i)
        Check(manager.AddSceneInstance(document.GetScene(), source, SceneReferenceMode::Nested,
                                       error) != 0,
              "add a repeated dependency");
    document.Select(id);
    document.MarkDirty();
    const auto memory = Snapshot(&document.GetScene());
    std::ofstream(source, std::ios::binary | std::ios::app) << std::string(16 * 1024 * 1024, ' ');
    const bool allowed = document.CanSave(tab, error);
    const bool saved = document.Save();
    const bool copied = document.SaveAs(PathUtf8(copy));
    Check(!allowed && !error.empty() && !saved && !copied && !document.GetLastError().empty() &&
              document.IsDirty() && document.GetSelectedId(tab) == id &&
              document.GetPath() == path && Bytes(file) == original && !fs::exists(copy) &&
              Snapshot(&document.GetScene()) == memory,
          "ordinary saves must not publish a composed scene the player cannot open");
    Check(child.Serialize(PathUtf8(source)) && document.CanSave(tab, error) && error.empty() &&
              document.Save() && !document.IsDirty() && document.GetLastError().empty(),
          "save can retry after shrinking the repeated dependency");
    const auto reopened = SceneManager().Load(file);
    Check(reopened && reopened.scene->GetEntityCount() == 17 &&
              Snapshot(&document.GetScene()) == memory && document.GetSelectedId(tab) == id,
          "successful retry preserves selection and creates no duplicate objects");
}

void TestBrokenReferenceRepair() {
    Files files;
    const auto source = files.root / "Scenes/Source.lux";
    const auto owner = files.root / "Scenes/Owner.lux";
    fs::create_directories(source.parent_path());
    fs::create_directories(files.root / "Copies");
    fs::create_directories(files.root / ".lux/autosave");
    Scene authoredSource;
    authoredSource.CreateEntity("Cached authored child");
    Check(authoredSource.Serialize(PathUtf8(source)), "repair source saves");
    Scene authored;
    authored.CreateEntity("Authored parent");
    SceneManager manager;
    std::string error;
    const auto reference =
        manager.AddSceneInstance(authored, source, SceneReferenceMode::Nested, error);
    Check(reference && SceneManager::Save(authored, owner, owner, error),
          "composed repair fixture saves cached contents");
    const auto cachedCount = authored.GetEntityCount();
    fs::remove(source);
    Check(!SceneManager().Load(owner, error) && !error.empty(),
          "runtime still rejects missing scene dependencies");

    EditorDocument document;
    Check(document.Open(PathUtf8(owner)) && document.GetLastError().empty() &&
              !document.GetLoadWarning().empty() &&
              document.GetScene().GetEntityCount() == cachedCount && !document.IsDirty(),
          "editor opens intact authored cached contents with a separate warning");
    const auto original = document.GetActiveTabId();
    const auto warning = document.GetLoadWarning();
    const auto blank = document.NewTab();
    Check(document.GetLoadWarning().empty() && document.GetLoadWarning(original) == warning &&
              document.GetLoadWarning(0).empty(),
          "load warnings belong to individual tabs");
    Check(document.OpenTab(PathUtf8(owner)) == original && document.GetLoadWarning() == warning &&
              document.GetLastError().empty(),
          "reopening a repairable document preserves its warning");

    const auto copied = files.root / "Copies/Repaired.lux";
    document.CreateEntity("New repair work");
    const auto protectedFile = files.root / "Playable.lux";
    Scene playable;
    playable.CreateEntity("Keep this scene");
    Check(playable.Serialize(PathUtf8(protectedFile)), "save an unrelated playable file");
    const auto protectedBytes = Bytes(protectedFile);
    const auto draft = Snapshot(&document.GetScene());
    Check(!document.SaveAs(PathUtf8(protectedFile)) && !document.GetLastError().empty() &&
              Bytes(protectedFile) == protectedBytes && document.GetPath() == PathUtf8(owner) &&
              document.IsDirty() && Snapshot(&document.GetScene()) == draft &&
              document.GetLoadWarning() == warning,
          "a recovery warning cannot authorize overwriting a playable scene with a broken draft");
    Check(document.SaveAs(PathUtf8(copied)) && document.GetLastError().empty() &&
              !document.IsDirty() && document.GetLoadWarning() == warning,
          "repair work saves even while a referenced file is missing");
    Scene diskCopy;
    Check(diskCopy.Deserialize(PathUtf8(copied)) && diskCopy.GetEntityCount() == cachedCount + 1,
          "authored save preserves cached entities and new edits");
    const auto diskReference =
        PathFromUtf8(diskCopy.GetComponent<SceneReferenceComponent>(reference).path);
    Check(fs::weakly_canonical(copied.parent_path() / diskReference) ==
              fs::weakly_canonical(source),
          "Save As rebases missing reference paths without retargeting them");
    Check(!SceneManager().Load(copied, error),
          "saving authored repairs does not relax runtime dependency validation");

    const auto autosave = files.root / ".lux/autosave/Owner.lux";
    Check(document.SaveAs(PathUtf8(autosave)), "cached recovery copy saves");
    EditorDocument recovery;
    Check(recovery.Recover(PathUtf8(owner), PathUtf8(autosave)) && recovery.IsDirty() &&
              recovery.GetLastError().empty() && !recovery.GetLoadWarning().empty(),
          "recovery opens cached authored contents when their reference is missing");
    Check(PathFromUtf8(recovery.GetScene().GetComponent<SceneReferenceComponent>(reference).path) ==
              fs::weakly_canonical(source),
          "recovery keeps the autosave reference context after restoring the logical path");

    const auto before = Snapshot(&recovery.GetScene());
    const auto previousPath = recovery.GetPath();
    const auto previousWarning = recovery.GetLoadWarning();
    const auto invalid = files.root / "Invalid.lux";
    std::ofstream(invalid) << "not a scene";
    Check(!recovery.Open(PathUtf8(invalid)) && !recovery.GetLastError().empty() &&
              recovery.GetPath() == previousPath && Snapshot(&recovery.GetScene()) == before &&
              recovery.IsDirty() && recovery.GetLoadWarning() == previousWarning,
          "truly invalid files preserve the current repair document and warning");

    Check(authoredSource.Serialize(PathUtf8(source)) && document.Save() &&
              document.GetLoadWarning().empty() && SceneManager().Load(autosave),
          "repairing the source clears the warning on a successful save");
    fs::remove(source);
    document.CreateEntity("Further edit");
    const auto saved = Bytes(autosave);
    Check(!document.CanSave(document.GetActiveTabId(), error) && !document.Save() &&
              document.IsDirty() && Bytes(autosave) == saved,
          "a repaired document resumes ordinary reference validation");

    Check(document.ActivateTab(blank), "blank tab activates for successful authored adoption");
    auto adoptedScene = std::make_shared<Scene>();
    const auto adopted = document.AdoptTab(PathUtf8(files.root / "Async.lux"), adoptedScene, false,
                                           "비동기 참조 경고");
    Check(adopted && document.GetLoadWarning(adopted) == "비동기 참조 경고" &&
              document.GetLastError().empty(),
          "asynchronous authored fallback can attach a tab warning");
    document.NewScene();
    Check(document.GetLoadWarning().empty(), "a fresh scene clears its previous load warning");

    const auto cyclic = files.root / "Cyclic.lux";
    Scene cycle;
    auto root = cycle.CreateEntity("Self reference awaiting repair");
    root.AddComponent<SceneReferenceComponent>().path = PathUtf8(cyclic);
    Check(cycle.Serialize(PathUtf8(cyclic)) && !SceneManager().Load(cyclic, error),
          "cycle fixture remains invalid for runtime composition");
    Check(recovery.Open(PathUtf8(cyclic)) && !recovery.GetLoadWarning().empty() && recovery.Save(),
          "cyclic dependencies can be opened and saved as authored repair documents");
}
} // namespace

int RunDocumentChecks(int, char**) {
    try {
        TestTabsAndHistory();
        TestFirstSaveKeepsRelativeAssets();
        TestInvalidFilePaths();
        TestMeshAssetPaths();
        TestBaseColorPaths();
        TestAdoptionAndDuplication();
        TestExternalAliasesAndNativePaths();
        TestExternalSceneChanges();
        TestStartScene();
        TestIndependentAutosaves();
        TestRecoveredAutosaveChanges();
        TestAutosavePreservation();
        TestBrokenReferenceRepair();
        TestSaveCompositionBudget();
        TestDeletedScriptTarget();
        std::cout << "씬 탭·저장·복제·시작 씬·자동 저장 검증을 통과했습니다.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "씬 문서 검사 실패: " << error.what() << '\n';
        return 1;
    }
}
LUX_ENGINE_MAIN(RunDocumentChecks)
