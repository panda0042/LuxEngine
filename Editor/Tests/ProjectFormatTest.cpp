#include <LuxEditor/Project/EditorProject.hpp>
#include <LuxEditor/Project/PathEncoding.hpp>
#include <LuxEditor/Project/ProjectArchive.hpp>
#include <LuxEngine/Runtime/ProjectManifest.hpp>
#include <LuxUI/Widgets.hpp>
#include <chrono>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

using namespace LuxEditor;
using Json = nlohmann::ordered_json;

namespace {
void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Files {
    std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("lux-project-json-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    Files() {
        std::filesystem::create_directories(root);
    }

    ~Files() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

std::string Read(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void Write(const std::filesystem::path& path, const std::string& data) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << data;
}

void TestConcurrentProjectEdits() {
    Files files;
    std::string error;
    auto writer = EditorProject::Create(files.root / PathFromUtf8("동시 작업"), "Original",
                                        ProjectTemplate::Empty, error);
    Check(writer.has_value(), "project creates for concurrent edits");
    const auto path = writer->GetFile();
    const auto dependencies = path.parent_path() / "Dependencies.cmake";
    const auto originalScene = writer->GetSceneFile();
    const auto alternate = originalScene.parent_path() / "Alternate.lux";
    std::filesystem::copy_file(originalScene, alternate);
    auto stale = EditorProject::Open(path, error);
    Check(stale.has_value(), "second project session opens");
    auto settings = writer->GetSettings();
    settings.version = "1.2.3";
    settings.dependencies = {{"ExamplePackage", "1.2"}};
    Check(writer->UpdateSettings(settings, error), "first session saves dependencies");
    const auto manifest = Read(path);
    const auto generated = Read(dependencies);
    auto local = stale->GetSettings();
    local.autosaveSeconds = 30;
    Check(!stale->UpdateSettings(local, error) && !error.empty(),
          "stale settings must not overwrite the first session");
    Check(!stale->SetStartScene(alternate, error) && !error.empty() &&
              !stale->Rename("Stale", error) && !error.empty() &&
              stale->GetSceneFile() == originalScene && stale->GetName() == "Original" &&
              stale->GetSettings().autosaveSeconds == 120 && local.autosaveSeconds == 30 &&
              Read(path) == manifest && Read(dependencies) == generated,
          "conflicts preserve both files, the stale snapshot and pending edits");

    auto current = EditorProject::Open(path, error);
    Check(current.has_value(), "reopen the current revision");
    auto merged = current->GetSettings();
    merged.autosaveSeconds = local.autosaveSeconds;
    Check(current->UpdateSettings(merged, error) && current->SetStartScene(alternate, error) &&
              current->BumpVersion(2, error) && current->GetSettings().version == "1.2.4" &&
              current->GetSettings().dependencies == settings.dependencies &&
              Read(dependencies) == generated,
          "reapplied edits keep the first session's dependencies and advance the revision");
    const auto latest = Read(path);
    Check(!stale->SetStartScene(originalScene, error) && !error.empty() && Read(path) == latest,
          "an unchanged local start scene must not hide a conflicting disk change");
    const auto custom = generated + "include(LocalOverrides.cmake)\n";
    Write(dependencies, custom);
    merged = current->GetSettings();
    merged.dependencies.push_back({"AnotherPackage", "2"});
    Check(!current->UpdateSettings(merged, error) && !error.empty() && Read(path) == latest &&
              Read(dependencies) == custom &&
              current->GetSettings().dependencies == settings.dependencies,
          "external dependency edits survive an attempted replacement");
    Write(dependencies, generated);
    {
        LuxUI::LockFile lock(LuxUI::String::fromStdU16String(path.u16string()) +
                             LUX_UI_TEXT(".lux-save-lock"));
        Check(lock.tryLock() && !current->UpdateSettings(merged, error) && !error.empty() &&
                  Read(path) == latest && Read(dependencies) == generated,
              "a competing writer blocks the complete settings transaction");
    }
    Check(current->UpdateSettings(merged, error) && error.empty(),
          "retry after releasing the lock");
    auto reopened = EditorProject::Open(path, error);
    Check(reopened && reopened->GetSettings().dependencies == merged.dependencies &&
              reopened->GetSettings().autosaveSeconds == 30 &&
              reopened->GetSceneFile() == alternate &&
              Read(dependencies).find("AnotherPackage") != std::string::npos,
          "retry persists all settings and the start scene");
}

void TestOccupiedTemporaryFiles() {
    Files files;
    std::string error;
    const auto root = files.root / "project";
    auto project = EditorProject::Create(root, "Original", ProjectTemplate::Empty, error);
    Check(project.has_value(), "temporary file fixture");
    const auto depTemp = root / "Dependencies.cmake.tmp";
    const auto recentTemp = files.root / "recent.txt.tmp";
    const auto indexTemp = root / ".lux/assets.index.tmp";
    std::filesystem::create_directories(indexTemp.parent_path());
    Write(depTemp, "unfinished dependencies");
    Write(recentTemp, "unfinished recent list");
    Write(indexTemp, "unfinished index");
    auto settings = project->GetSettings();
    settings.dependencies = {{"First", "1.0"}};
    Check(project->UpdateSettings(settings, error) &&
              Read(root / "Dependencies.cmake").find("First") != std::string::npos,
          "save dependencies with occupied temporary path");
    const auto storage = files.root / "recent.txt";
    RecentProjects recent(storage);
    Check(recent.Add(project->GetFile()) && Read(storage).find("LUXRECENT1") != std::string::npos,
          "save recent projects with occupied temporary path");
    Write(root / "Assets/marker.txt", "item");
    project->RescanResources(error);
    Check(error.empty() && Read(root / ".lux/assets.index").find("marker.txt") != std::string::npos,
          "write resource index with occupied temporary path");
    Check(Read(depTemp) == "unfinished dependencies" &&
              Read(recentTemp) == "unfinished recent list" && Read(indexTemp) == "unfinished index",
          "saving must preserve all pre-existing temporary files");

    const auto blocked = files.root / "blocked.txt";
    std::filesystem::create_directory(blocked);
    RecentProjects retry(blocked);
    Check(!retry.Add(project->GetFile()) && retry.Get().empty() &&
              std::filesystem::is_directory(blocked),
          "failed recent save leaves storage and memory untouched");
    std::filesystem::remove(blocked);
    Check(retry.Add(project->GetFile()) && retry.Get().size() == 1,
          "recent save retries without duplication");
    retry.Load();
    Check(retry.Get().size() == 1 && retry.Get().front() == project->GetFile(),
          "retry persists exactly one entry");
}

void Test() {
    Files files;
    std::string error;
    auto project = EditorProject::Create(files.root / "project", "한국어 프로젝트",
                                         ProjectTemplate::Empty, error);
    Check(project.has_value(), "project creation");
    Check(project->GetFile().extension() == ".luxproject", "new canonical project extension");
    {
        const auto source = Read(files.root / "project/Source/Main.cpp");
        const auto begin = source.find("le::Renderer3D::BeginScene(");
        const auto end = source.find(';', begin);
        Check(begin != std::string::npos && end != std::string::npos &&
                  source.substr(begin, end - begin).find("scene_->MakeRenderView(") !=
                      std::string::npos,
              "generated game renders the scene view with its point lights");
    }
    auto settings = project->GetSettings();
    settings.version = "1.2.3";
    settings.autosaveSeconds = 30;
    settings.backupLimit = 3;
    settings.snapToGrid = false;
    settings.dependencies = {{"ExamplePackage", "1.2"}};
    Check(project->UpdateSettings(settings, error), "settings saved");
    const auto original = Read(project->GetFile());
    const auto json = Json::parse(original);
    Check(json.at("format") == "LuxEngine.Project" && json.at("version") == 1,
          "explicit project schema");
    auto reopened = EditorProject::Open(project->GetFile(), error);
    Check(reopened && reopened->GetName() == project->GetName() &&
              reopened->GetSettings().dependencies == settings.dependencies &&
              reopened->GetSettings().version == settings.version &&
              !reopened->GetSettings().snapToGrid,
          "project fields roundtrip");
    const auto content = project->GetFile().parent_path();
    std::filesystem::path target;
    Check(LuxEngine::ReadProjectStartScene(content, target, error) &&
              target == std::filesystem::canonical(project->GetSceneFile()),
          "runtime resolves JSON start scene");
    Write(project->GetFile(), "\xef\xbb\xbf" + original);
    Check(EditorProject::Open(project->GetFile(), error) &&
              LuxEngine::ReadProjectStartScene(content, target, error),
          "the editor and runtime accept JSON saved with a UTF-8 BOM");
    Write(project->GetFile(), original);
    const auto reject = [&](const std::string& invalid) {
        Write(project->GetFile(), invalid);
        Check(!EditorProject::Open(project->GetFile(), error), "invalid project rejected");
        Write(project->GetFile(), original);
        Check(EditorProject::Open(project->GetFile(), error).has_value(),
              "valid project remains readable");
    };
    const auto mutate = [&](auto fn) {
        auto bad = json;
        fn(bad);
        reject(bad.dump());
    };
    mutate([](auto& j) { j["version"] = 2; });
    mutate([](auto& j) { j["version"] = true; });
    mutate([](auto& j) { j["engine_version"] = "99.0.0"; });
    mutate([](auto& j) { j["settings"]["autosave_seconds"] = -1; });
    mutate([](auto& j) { j["settings"]["backup_limit"] = 4294967297ull; });
    mutate([](auto& j) { j["settings"]["snap_to_grid"] = 1; });
    mutate([](auto& j) { j["start_scene"] = "../outside.lux"; });
    reject("{\"format\":\"LuxEngine.Project\",\"format\":\"LuxEngine.Project\"}");
    reject(original + " trailing");
    reject(std::string("{\"deep\":") + std::string(30, '[') + "0" + std::string(30, ']') + "}");
    auto invalid = json;
    invalid["start_scene"] = "../outside.lux";
    Write(project->GetFile(), invalid.dump());
    const auto previous = target;
    Check(!LuxEngine::ReadProjectStartScene(content, target, error) && target == previous,
          "runtime rejects traversal without changing caller output");
    Write(project->GetFile(), original);
    auto partial = json;
    partial.erase("settings");
    Write(project->GetFile(), partial.dump());
    Check(!EditorProject::Open(project->GetFile(), error) &&
              !LuxEngine::ReadProjectStartScene(content, target, error),
          "editor and runtime require the same JSON manifest fields");
    Write(project->GetFile(), original);
    auto badDependency = json;
    badDependency["dependencies"][0]["package"] = "Package with spaces";
    Write(project->GetFile(), badDependency.dump());
    Check(!EditorProject::Open(project->GetFile(), error) &&
              !LuxEngine::ReadProjectStartScene(content, target, error),
          "the runtime rejects the same malformed package names as the editor");
    Write(project->GetFile(), original);
    auto malformedVersion = settings;
    malformedVersion.dependencies[0].version = "1..2";
    Check(!project->UpdateSettings(malformedVersion, error) && Read(project->GetFile()) == original,
          "invalid CMake version is rejected before saving project settings");
    const auto dependencies = content / "Dependencies.cmake";
    const auto customised = Read(dependencies) + "include(LocalOverrides.cmake)\n";
    Write(dependencies, customised);
    Check(project->Rename("Project renamed", error) && Read(dependencies) == customised,
          "renaming a project preserves unchanged dependency configuration");
    Write(project->GetFile(), original);
    const auto old = content / "project.luxproj";
    std::filesystem::rename(project->GetFile(), old);
    Check(EditorProject::Open(old, error).has_value() &&
              LuxEngine::ReadProjectStartScene(content, target, error),
          "old project extension remains readable in editor and runtime");
    // Legacy positional project manifests are still importable; the extracted manifest is
    // canonicalized.
    Write(old, "LUXPROJECT 2\nname \"Legacy\"\nengine_version \"" +
                   EditorProject::CurrentEngineVersion() +
                   "\"\nproject_version \"0.1.0\"\ntemplate \"empty\"\nstart_scene "
                   "\"Scenes/Main.lux\"\nicon \"\"\n"
                   "autosave_seconds 120\nbackup_limit 10\nsnap_to_grid 1\ndependency_count 0\n");
    auto legacy = EditorProject::Open(old, error);
    Check(legacy && LuxEngine::ReadProjectStartScene(content, target, error),
          "legacy v2 manifest opens");
    const auto archive = files.root / "old.luxpack";
    Check(ExportProject(*legacy, archive, error), "legacy export");
    auto imported = ImportProject(archive, files.root / "imported", error);
    Check(imported && imported->GetFile().extension() == ".luxproject",
          "legacy archive imports under canonical name");
    Check(legacy->Rename("이름 변경", error) && Json::parse(Read(old)).at("name") == "이름 변경",
          "legacy next save upgrades its contents without changing the caller's path");
    std::filesystem::path backup;
    Check(CreateProjectBackup(*legacy, backup, error), "legacy-name project backup");
    Check(legacy->Rename("백업 이후 이름", error), "legacy-name project edit");
    Check(RestoreProjectBackup(*legacy, backup, error), "legacy-name project restoration");
    auto restored = EditorProject::Open(old, error);
    Check(restored && restored->GetName() == "이름 변경",
          "restore preserves the original .luxproj path and backed-up metadata");
}
} // namespace

int main() {
    try {
        Test();
        TestConcurrentProjectEdits();
        TestOccupiedTemporaryFiles();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
