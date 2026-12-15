#pragma once
#include <LuxEditor/Project/EditorProject.hpp>
#include <LuxEditor/Scene/EditorDocument.hpp>
#include <LuxEditor/Scene/EditorSnapshot.hpp>
#include <chrono>
#include <filesystem>
#include <optional>

namespace LuxEditor {
struct SceneTabSession {
    std::optional<EditorProject> project;
    EditorSnapshot clean;
    std::chrono::steady_clock::time_point autosavedAt{};
    std::filesystem::path recovery;
    std::string revision;

    bool SaveDetached(LuxEngine::Scene& scene, const std::filesystem::path& folder,
                      std::string& error);
    void ClearRecovery(const std::filesystem::path& saved = {});
    static EditorDocument::TabId RecoverDetached(EditorDocument& document,
                                                 const std::filesystem::path& file,
                                                 std::string& error);
};
} // namespace LuxEditor
