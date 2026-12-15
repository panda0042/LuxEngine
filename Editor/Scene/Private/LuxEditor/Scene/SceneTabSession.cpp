#include <LuxEditor/Project/PathEncoding.hpp>
#include <LuxEditor/Scene/SceneAuthoringIO.hpp>
#include <LuxEditor/Scene/SceneTabSession.hpp>
#include <atomic>

namespace LuxEditor {
bool SceneTabSession::SaveDetached(LuxEngine::Scene& scene, const std::filesystem::path& folder,
                                   std::string& error) {
    if (folder.empty()) {
        error = "자동 저장 위치가 없습니다.";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        error = "복구 폴더를 만들 수 없습니다: " + PathUtf8(folder);
        return false;
    }
    if (recovery.empty()) {
        static std::atomic<unsigned> sequence{};
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        recovery =
            folder / ("scene-" + std::to_string(stamp) + "-" + std::to_string(++sequence) + ".lux");
    }
    if (SaveAuthoredScene(scene, recovery, PathFromUtf8(scene.GetSourcePath()), error, false,
                          &revision))
        return true;
    std::string detail;
    const auto disk = ReadSceneFileRevision(recovery, detail);
    if (disk && *disk != revision) {
        recovery.clear();
        revision.clear();
    }
    return false;
}

void SceneTabSession::ClearRecovery(const std::filesystem::path& saved) {
    if (recovery.empty())
        return;
    std::error_code ec;
    const bool keep = !saved.empty() && std::filesystem::equivalent(saved, recovery, ec);
    if (!keep && !ec && !revision.empty()) {
        std::string error;
        const auto disk = ReadSceneFileRevision(recovery, error);
        if (disk && *disk == revision)
            std::filesystem::remove(recovery, ec);
    }
    revision.clear();
    recovery.clear();
}

EditorDocument::TabId SceneTabSession::RecoverDetached(EditorDocument& document,
                                                       const std::filesystem::path& file,
                                                       std::string& error) {
    auto scene = ReadAuthoredScene(file, error);
    if (!scene)
        return 0;
    const auto id = document.AdoptTab({}, std::move(scene), true, {});
    if (!id)
        error = document.GetLastError();
    return id;
}
} // namespace LuxEditor
