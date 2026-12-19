#include <LuxEditor/Project/EditorProject.hpp>
#include <LuxEditor/Project/PathEncoding.hpp>
#include <LuxEditor/Project/ProjectFileOperations.hpp>
#include <LuxEditor/Scene/SceneDependencies.hpp>
#include <LuxEngine/Animation/Animator.hpp>
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Environment/EnvironmentMap.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/PrefabLibrary.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace LuxEditor {
namespace {
namespace fs = std::filesystem;
constexpr size_t MaximumDepth = 16;
constexpr std::uintmax_t MaximumBytes = 128 * 1024 * 1024;

class ReferenceValidator final {
public:
    explicit ReferenceValidator(const EditorProject& project,
                                const ExternalImageHandler& externalImage = {},
                                bool inspectAssets = true)
        : project_(project), externalImage_(externalImage), inspectAssets_(inspectAssets) {
        std::error_code error;
        root = fs::canonical(project.GetFile().parent_path(), error);
        if (error)
            throw std::runtime_error("프로젝트 경로를 확인할 수 없습니다.");
    }

    void ValidateMemory(LuxEngine::Scene& scene) {
        const auto origin = scene.GetSourcePath().empty() ? project_.GetSceneFile()
                                                          : PathFromUtf8(scene.GetSourcePath());
        std::error_code error;
        const auto canonical = fs::weakly_canonical(origin, error);
        const bool hasOrigin = !scene.GetSourcePath().empty() && !error;
        if (hasOrigin)
            active_.insert(canonical);
        Inspect(scene, origin, 0);
        if (hasOrigin)
            active_.erase(canonical);
    }

    void ValidateFile(const fs::path& path, size_t depth = 0) {
        CheckDepth(depth);
        const auto canonical = RequireFile(path);
        if (active_.contains(canonical))
            throw std::runtime_error("씬 참조가 순환합니다: " + GenericPathUtf8(canonical));
        if (const auto checked = checked_.find(canonical);
            checked != checked_.end() && checked->second >= depth)
            return;
        const auto data = Read(canonical);
        LuxEngine::Scene parsed;
        if (!parsed.DeserializeFromString(data))
            throw std::runtime_error("씬 파일 형식이 올바르지 않습니다: " +
                                     GenericPathUtf8(canonical));
        active_.insert(canonical);
        Inspect(parsed, canonical, depth);
        active_.erase(canonical);
        checked_[canonical] = depth;
    }

    void ValidateAnimationFile(const fs::path& path, bool controller) {
        if (controller)
            ValidateController(GenericPathUtf8(path), path);
        else
            ValidateClip(GenericPathUtf8(path), path);
    }

    fs::path root;

private:
    static void CheckDepth(size_t depth) {
        if (depth > MaximumDepth)
            throw std::runtime_error("씬 참조 검증의 중첩 한도 16을 넘었습니다.");
    }

    void Charge(std::uintmax_t bytes) {
        if (bytes > remaining_)
            throw std::runtime_error("씬 참조 검증 데이터가 128 MiB를 넘었습니다.");
        remaining_ -= bytes;
    }

    fs::path RequireFile(const fs::path& path) const {
        std::error_code error;
        const auto resolved = fs::canonical(path, error);
        if (error || !fs::is_regular_file(resolved, error) || error)
            throw std::runtime_error("참조 씬 파일을 찾을 수 없습니다: " + GenericPathUtf8(path));
        const auto relative = resolved.lexically_relative(root);
        if (IsExcludedProjectPath(relative))
            throw std::runtime_error("이 씬은 백업과 내보내기에서 제외되는 경로에 있습니다: " +
                                     GenericPathUtf8(path));
        const bool prefab = LuxEngine::PrefabLibrary::IsPrefabPath(resolved) && !relative.empty() &&
                            !relative.is_absolute() && *relative.begin() != "..";
        if (!project_.ContainsScene(resolved) && !prefab)
            throw std::runtime_error("프로젝트 밖의 씬은 게임에 포함할 수 없습니다: " +
                                     GenericPathUtf8(path));
        return resolved;
    }

    std::string Read(const fs::path& path) {
        std::error_code error;
        const auto size = fs::file_size(path, error);
        if (error || size == 0)
            throw std::runtime_error("씬 파일을 읽을 수 없습니다: " + GenericPathUtf8(path));
        Charge(size);
        std::ifstream input(path, std::ios::binary);
        std::string data(static_cast<size_t>(size), '\0');
        if (!input || !input.read(data.data(), static_cast<std::streamsize>(data.size())) ||
            input.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("씬 파일을 읽는 동안 내용이 변경되었습니다: " +
                                     GenericPathUtf8(path));
        return data;
    }

    fs::path ResolveModel(const std::string& resource, const fs::path& owner,
                          bool image = false) const {
        if (resource.empty() || resource.size() > 4096 || resource.find('\0') != std::string::npos)
            throw std::runtime_error("모델 경로가 올바르지 않습니다.");
        const auto input = PathFromUtf8(resource);
        std::error_code error;
        const auto file =
            fs::canonical(input.is_absolute() ? input : owner.parent_path() / input, error);
        if (error || !fs::is_regular_file(file, error) || error)
            throw std::runtime_error("프로젝트 자산 파일을 읽을 수 없습니다: " + resource);
        const auto relative = file.lexically_relative(root);
        const bool outside =
            relative.empty() || relative.is_absolute() || *relative.begin() == "..";
        const auto extension = owner.extension();
        if (outside && image && externalImage_ &&
            (extension == ".lux" || LuxEngine::PrefabLibrary::IsPrefabPath(owner)))
            externalImage_(file);
        else if (outside || IsExcludedProjectPath(relative))
            throw std::runtime_error("자산 파일은 프로젝트 내부에 있어야 합니다: " + resource);
        return file;
    }

    const LuxEngine::ModelAsset& LoadModel(const fs::path& file, bool allowStaticGltf = false) {
        const auto path = GenericPathUtf8(file);
        const bool gltf = LuxEngine::ModelAsset::IsGltfPath(path);
        if (gltf && !allowStaticGltf)
            throw std::runtime_error("glTF 모델은 애니메이션 원본으로 사용할 수 없습니다: " + path);
        if (const auto found = models_.find(file); found != models_.end())
            return *found->second;
        if (meshFiles_.insert(file).second)
            Charge(fs::file_size(file));
        std::string error;
        auto model = gltf ? LuxEngine::ModelAsset::Load(path, error)
                          : LuxEngine::ModelAsset::LoadFbx(path, error);
        if (!model || (gltf && !error.empty()))
            throw std::runtime_error("모델 파일이 올바르지 않습니다: " + path + " (" + error + ")");
        if (gltf) {
            for (const auto& texture : model->textures) {
                if (!texture.path.empty()) {
                    ValidateImage(texture.path, file);
                } else if (!texture.embedded.empty()) {
                    int width = 0, height = 0;
                    std::vector<LuxEngine::uint8> pixels;
                    if (!LuxEngine::AssetManager::DecodeTextureCpu(texture.embedded, width, height,
                                                                   pixels))
                        throw std::runtime_error("glTF 내장 이미지를 읽지 못했습니다: " + path);
                }
            }
            for (const auto& dependency : model->sourceDependencies) {
                const auto resource = ResolveModel(dependency, file);
                if (!textureFiles_.contains(resource) && meshFiles_.insert(resource).second)
                    Charge(fs::file_size(resource));
            }
        }
        return *models_.emplace(file, std::move(model)).first->second;
    }

    void ValidateImage(const std::string& resource, const fs::path& owner) {
        if (resource.empty())
            return;
        const auto file = ResolveModel(resource, owner, true);
        if (textureFiles_.insert(file).second) {
            Charge(fs::file_size(file));
            int width = 0, height = 0;
            std::vector<LuxEngine::uint8> pixels;
            if (!LuxEngine::AssetManager::DecodeTextureCpu(GenericPathUtf8(file), width, height,
                                                           pixels))
                throw std::runtime_error("이미지 자산을 읽지 못했습니다: " + resource);
        }
    }

    void ValidateClipData(const LuxEngine::AnimationClip& clip, const fs::path& owner) {
        ValidateImage(clip.spriteSheet, owner);
        if (!clip.modelPath.empty()) {
            const auto& model = LoadModel(ResolveModel(clip.modelPath, owner));
            if (clip.modelClip < -1 ||
                (clip.modelClip >= 0 && size_t(clip.modelClip) >= model.animations.size()))
                throw std::runtime_error("애니메이션의 FBX 클립 번호가 올바르지 않습니다.");
        }
    }

    void ValidateClip(const std::string& resource, const fs::path& owner) {
        if (resource.empty())
            return;
        const auto file = ResolveModel(resource, owner);
        if (!clips_.insert(file).second)
            return;
        Read(file);
        std::string error;
        auto clip = LuxEngine::AnimationClip::Load(GenericPathUtf8(file), error);
        if (!clip)
            throw std::runtime_error("애니메이션 클립을 읽지 못했습니다: " + error);
        ValidateClipData(*clip, file);
    }

    void ValidateController(const std::string& resource, const fs::path& owner) {
        if (resource.empty())
            return;
        const auto file = ResolveModel(resource, owner);
        if (!controllers_.insert(file).second)
            return;
        Read(file);
        std::string error;
        auto controller = LuxEngine::AnimatorController::Load(GenericPathUtf8(file), error);
        if (!controller)
            throw std::runtime_error("Animator를 읽지 못했습니다: " + error);
        for (const auto& layer : controller->layers)
            for (const auto& state : layer.states) {
                ValidateClip(state.clip, file);
                for (const auto& point : state.blendTree)
                    ValidateClip(point.clip, file);
            }
    }

    std::set<fs::path> clips_, controllers_, gradingFiles_;

    void InspectAssets(LuxEngine::Scene& scene, const fs::path& owner) {
        const auto& render = scene.GetSettings().render3D;
        for (const auto* path : {&render.colorGradingLut, &render.secondaryColorGradingLut}) {
            if (path->empty())
                continue;
            const auto file = ResolveModel(*path, owner, true);
            if (gradingFiles_.insert(file).second) {
                Charge(fs::file_size(file));
                std::string error;
                if (!LuxEngine::ValidateColorGradingLutFile(GenericPathUtf8(file), error))
                    throw std::runtime_error("색보정 LUT를 읽을 수 없습니다: " + *path + " (" +
                                             error + ")");
            }
        }
        for (const auto* environment :
             {&render.environmentPath, &render.waterReflection.environmentPath}) {
            if (environment->empty())
                continue;
            const auto file = ResolveModel(*environment, owner, true);
            if (textureFiles_.insert(file).second) {
                Charge(fs::file_size(file));
                std::string error;
                if (!LuxEngine::EnvironmentData::ValidateFile(GenericPathUtf8(file), error))
                    throw std::runtime_error(error);
            }
        }
        for (const auto& entity : scene.GetEntities()) {
            if (const auto* sprite = entity.TryGetComponent<LuxEngine::SpriteRendererComponent>())
                ValidateImage(sprite->texturePath, owner);
            if (const auto* animation = entity.TryGetComponent<LuxEngine::AnimationComponent>()) {
                ValidateClip(animation->assetPath, owner);
                ValidateClipData(animation->clip, owner);
            }
            if (const auto* animator = entity.TryGetComponent<LuxEngine::AnimatorComponent>())
                ValidateController(animator->controllerPath, owner);
            if (const auto* mesh = entity.TryGetComponent<LuxEngine::MeshRendererComponent>();
                mesh && !mesh->meshPath.empty()) {
                const auto file = ResolveModel(mesh->meshPath, owner);
                bool hasUvs = false;
                if (mesh->modelSubmesh >= 0 ||
                    LuxEngine::ModelAsset::IsGltfPath(GenericPathUtf8(file))) {
                    const auto& model = LoadModel(file, true);
                    if (mesh->modelSubmesh >= 0) {
                        const auto index = static_cast<size_t>(mesh->modelSubmesh);
                        if (index >= model.submeshes.size())
                            throw std::runtime_error("모델 하위 메시 번호가 올바르지 않습니다: " +
                                                     mesh->meshPath);
                        hasUvs = model.submeshes[index].hasTexCoords;
                    } else {
                        hasUvs = std::ranges::all_of(model.submeshes,
                                                     &LuxEngine::ModelSubmesh::hasTexCoords);
                    }
                } else {
                    if (!meshHasUvs_.contains(file)) {
                        if (meshFiles_.insert(file).second)
                            Charge(fs::file_size(file));
                        if (!LuxEngine::AssetManager::ValidateMeshFile(GenericPathUtf8(file),
                                                                       &hasUvs))
                            throw std::runtime_error("모델 파일이 올바르지 않습니다: " +
                                                     mesh->meshPath);
                        meshHasUvs_[file] = hasUvs;
                    }
                    hasUvs = meshHasUvs_.at(file);
                }
                if ((!mesh->material.baseColorTexture.empty() ||
                     !mesh->material.normalTexture.empty() ||
                     !mesh->material.metallicTexture.empty() ||
                     !mesh->material.roughnessTexture.empty() ||
                     !mesh->material.occlusionTexture.empty() ||
                     !mesh->material.emissiveTexture.empty() ||
                     !mesh->material.heightTexture.empty() ||
                     mesh->material.terrainLayer.has_value()) &&
                    !hasUvs)
                    throw std::runtime_error("텍스처를 적용할 UV 좌표가 없는 모델입니다: " +
                                             mesh->meshPath);
            }
            if (const auto* animation =
                    entity.TryGetComponent<LuxEngine::ModelAnimationComponent>()) {
                const auto& model = LoadModel(ResolveModel(animation->modelPath, owner));
                if (animation->nodeIndex >= model.nodes.size() || animation->clip < -1 ||
                    (animation->clip >= 0 &&
                     static_cast<size_t>(animation->clip) >= model.animations.size()))
                    throw std::runtime_error("FBX 애니메이션 참조가 올바르지 않습니다.");
                if (const auto* mesh = entity.TryGetComponent<LuxEngine::MeshRendererComponent>();
                    mesh && mesh->modelSubmesh >= 0) {
                    if (ResolveModel(mesh->meshPath, owner) !=
                            ResolveModel(animation->modelPath, owner) ||
                        static_cast<size_t>(mesh->modelSubmesh) >= model.submeshes.size() ||
                        model.submeshes[static_cast<size_t>(mesh->modelSubmesh)].node !=
                            animation->nodeIndex)
                        throw std::runtime_error("FBX 메시와 애니메이션의 원본 노드가 다릅니다.");
                }
            }
            if (const auto* mesh = entity.TryGetComponent<LuxEngine::MeshRendererComponent>();
                mesh) {
                for (const auto* texturePath : LuxEngine::MaterialTexturePaths(mesh->material)) {
                    const auto& resource = *texturePath;
                    if (resource.empty())
                        continue;
                    if (!LuxEngine::AssetManager::IsBaseColorTextureFile(resource))
                        throw std::runtime_error("지원하지 않는 기본 색상 텍스처 형식입니다: " +
                                                 resource);
                    const auto file = ResolveModel(resource, owner, true);
                    std::error_code error;
                    if (textureFiles_.insert(file).second) {
                        const auto size = fs::file_size(file, error);
                        if (error)
                            throw std::runtime_error("텍스처 파일을 읽을 수 없습니다: " + resource);
                        Charge(size);
                        int width = 0, height = 0;
                        std::vector<LuxEngine::uint8> pixels;
                        if (!LuxEngine::AssetManager::DecodeTextureCpu(GenericPathUtf8(file), width,
                                                                       height, pixels))
                            throw std::runtime_error("기본 색상 텍스처 파일이 올바르지 않습니다: " +
                                                     resource);
                    }
                }
            }
        }
    }

    void Inspect(LuxEngine::Scene& scene, const fs::path& owner, size_t depth) {
        CheckDepth(depth);
        if (inspectAssets_)
            InspectAssets(scene, owner);
        for (const auto id : scene.GetComponentEntityIds<LuxEngine::SceneReferenceComponent>()) {
            const auto& reference = scene.GetComponent<LuxEngine::SceneReferenceComponent>(id);
            if (reference.path.empty() || reference.path.size() > 4096)
                throw std::runtime_error("씬 참조 경로가 올바르지 않습니다.");
            const auto path = PathFromUtf8(reference.path);
            ValidateFile(path.is_absolute() ? path : owner.parent_path() / path, depth + 1);
            for (const std::string* data : {&reference.baseline, &reference.suspended}) {
                if (data->empty())
                    continue;
                CheckDepth(depth + 1);
                Charge(data->size());
                LuxEngine::Scene snapshot;
                if (!snapshot.DeserializeFromString(*data))
                    throw std::runtime_error("저장된 씬 참조 상태가 손상되었습니다.");
                // On-disk snapshots share the containing scene's path context. Manager-loaded
                // snapshots contain absolute paths, so the same rule also accepts live scenes.
                Inspect(snapshot, owner, depth + 1);
            }
        }
    }

    const EditorProject& project_;
    ExternalImageHandler externalImage_;
    bool inspectAssets_;
    std::uintmax_t remaining_ = MaximumBytes;
    std::set<fs::path> active_;
    std::set<fs::path> meshFiles_;
    std::map<fs::path, bool> meshHasUvs_;
    std::map<fs::path, LuxEngine::Ref<LuxEngine::ModelAsset>> models_;
    std::set<fs::path> textureFiles_;
    std::map<fs::path, size_t> checked_;
};
} // namespace

bool ValidateProjectStartupReferences(const EditorProject& project, std::string& error) {
    error.clear();
    try {
        ReferenceValidator(project, {}, false).ValidateFile(project.GetSceneFile());
        return static_cast<bool>(LuxEngine::SceneManager().Load(project.GetSceneFile(), error));
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool ValidateProjectSceneReferences(const EditorProject& project, LuxEngine::Scene& scene,
                                    std::string& error) {
    error.clear();
    try {
        ReferenceValidator validator(project);
        validator.ValidateMemory(scene);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool ValidateProjectScenes(const EditorProject& project, std::string& error,
                           const ExternalImageHandler& externalImage) {
    error.clear();
    try {
        const auto root = ReferenceValidator(project).root;
        LuxEngine::SceneManager manager;
        const auto validateGraph = [&](const fs::path& path) {
            // Limits apply to each composed graph, not the sum of independent authored scenes.
            ReferenceValidator graph(project, externalImage);
            graph.ValidateFile(path);
            // The file walk already includes saved baselines and suspended snapshots. A second
            // memory walk would charge that same graph again after runtime composition.
            return static_cast<bool>(manager.Load(path, error));
        };
        if (!validateGraph(project.GetSceneFile()))
            return false;
        std::error_code errorCode;
        fs::recursive_directory_iterator entry(root, errorCode), end;
        if (errorCode)
            throw std::runtime_error("프로젝트의 씬 목록을 읽을 수 없습니다.");
        for (; entry != end; entry.increment(errorCode)) {
            if (errorCode)
                throw std::runtime_error("프로젝트의 씬 목록을 읽을 수 없습니다.");
            const auto relative = entry->path().lexically_relative(root);
            if (IsExcludedProjectPath(relative)) {
                entry.disable_recursion_pending();
                continue;
            }
            auto extension = PathUtf8(entry->path().extension());
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const bool animation =
                externalImage && (extension == ".luxanim" || extension == ".luxanimator");
            if (!animation && entry->path().extension() != ".lux" &&
                !(externalImage && LuxEngine::PrefabLibrary::IsPrefabPath(entry->path())))
                continue;
            const bool directory = entry->is_directory(errorCode);
            if (errorCode)
                throw std::runtime_error("씬 파일 상태를 확인할 수 없습니다.");
            if (directory)
                continue;
            if (animation)
                ReferenceValidator(project, externalImage)
                    .ValidateAnimationFile(entry->path(), extension == ".luxanimator");
            else if (!validateGraph(entry->path()))
                return false;
        }
        if (errorCode)
            throw std::runtime_error("프로젝트의 씬 목록을 읽을 수 없습니다.");
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}
} // namespace LuxEditor
