#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace LuxEngine {
class Scene;
}

namespace LuxEditor {

enum class ProjectTemplate { Empty, Platformer, TopDown, Rpg, Puzzle, Pbr3D };

struct ProjectDependency {
    std::string package;
    std::string version;
    bool operator==(const ProjectDependency&) const;
};

struct ProjectSettings {
    std::string name;
    std::string version = "0.1.0";
    std::filesystem::path icon;
    uint32_t autosaveSeconds = 120;
    uint32_t backupLimit = 10;
    bool snapToGrid = true;
    std::vector<ProjectDependency> dependencies;
};

const char* ProjectTemplateName(ProjectTemplate value);

class EditorProject final {
public:
    EditorProject();
    static constexpr const char* FileName = "project.luxproject";
    static std::optional<EditorProject> Create(const std::filesystem::path& directory,
                                               const std::string& name,
                                               ProjectTemplate projectTemplate, std::string& error);
    static std::optional<EditorProject> Open(const std::filesystem::path& file, std::string& error);
    // Editor recovery only: a broken/missing start scene is accepted only with a valid autosave.
    // Archive validation must continue using Open().
    static std::optional<EditorProject> OpenForRecovery(const std::filesystem::path& file,
                                                        std::string& error);
    bool Rename(const std::string& name, std::string& error);
    bool UpdateSettings(const ProjectSettings& settings, std::string& error);
    bool SetStartScene(const std::filesystem::path& sceneFile, std::string& error);
    bool SetIcon(const std::filesystem::path& image, std::string& error);
    bool UpdateSettings(const ProjectSettings& settings, const std::filesystem::path& iconSource,
                        std::string& error);
    bool BumpVersion(int part, std::string& error);
    std::filesystem::path GetAutosaveFile(const std::filesystem::path& sceneFile) const;
    bool SaveAutosave(const std::filesystem::path& sceneFile, LuxEngine::Scene& scene,
                      std::string& error) const;
    bool ContainsScene(const std::filesystem::path& sceneFile) const;
    bool HasNewerAutosave(const std::filesystem::path& sceneFile) const;
    bool RecoverAutosave(const std::filesystem::path& sceneFile,
                         const std::filesystem::path& recovery,
                         const std::function<bool()>& load) const;
    bool ClearAutosave(const std::filesystem::path& sceneFile) const;
    size_t RescanResources(std::string& error) const;

    const std::filesystem::path& GetFile() const noexcept;

    std::filesystem::path GetSceneFile() const;

    const std::string& GetName() const noexcept;

    const std::string& GetEngineVersion() const noexcept;

    ProjectTemplate GetTemplate() const noexcept;

    const ProjectSettings& GetSettings() const noexcept;

    const std::filesystem::path& GetIcon() const noexcept;

    static std::string CurrentEngineVersion();

private:
    static std::optional<EditorProject> Read(const std::filesystem::path& file, std::string& error,
                                             bool allowRecovery);
    bool CommitChanges(EditorProject next, std::string& error);
    std::filesystem::path AutosaveBase(const std::filesystem::path& sceneFile) const;
    struct AutosaveSession;
    std::shared_ptr<AutosaveSession> autosaves_;
    std::string manifestData_;
    std::optional<std::string> dependencyData_;
    std::filesystem::path file_;
    std::filesystem::path scene_ = "Scenes/Main.lux";
    std::string engineVersion_ = "0.1.0";
    ProjectTemplate projectTemplate_ = ProjectTemplate::Empty;
    ProjectSettings settings_;
};

class RecentProjects final {
public:
    explicit RecentProjects(std::filesystem::path storageFile);

    void Load();
    bool Add(const std::filesystem::path& projectFile);

    const std::vector<std::filesystem::path>& Get() const noexcept;

private:
    bool Save() const;
    std::filesystem::path storageFile_;
    std::vector<std::filesystem::path> files_;
};

} // namespace LuxEditor
