#include <LuxEditor/App/EditorWindow.hpp>
#include <LuxEditor/Project/ErrorEncoding.hpp>
#include <LuxEditor/Project/PathEncoding.hpp>
#include <LuxEditor/Scene/SceneAuthoringIO.hpp>
#include <LuxEditor/Scene/SceneDependencies.hpp>
#include <LuxEditor/Scene/SceneHistory.hpp>
#include <LuxEditor/Scene/SceneSettingsDialog.hpp>
#include <LuxEditor/Viewport/EngineSceneRenderer.hpp>
#include <LuxEditor/Viewport/SceneViewport2D.hpp>
#include <LuxEditor/Viewport/SceneViewport3D.hpp>
#include <LuxEngine/Runtime/ScenePlayer.hpp>
#include <LuxUI/Widgets.hpp>
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <unordered_set>

#ifdef MessageBox
#undef MessageBox
#endif

namespace LuxEditor {
namespace {
LuxUI::String Q(const std::filesystem::path& path) {
    return LuxUI::String::fromUtf8(PathUtf8(path));
}

LuxUI::String Q(const std::string& text) {
    return LuxUI::String::fromUtf8(text);
}

bool SameFile(const std::filesystem::path& left, const std::filesystem::path& right) {
    if (left.empty() || right.empty())
        return false;
    std::error_code ec;
    const auto a = std::filesystem::weakly_canonical(left, ec);
    if (ec)
        return false;
    const auto b = std::filesystem::weakly_canonical(right, ec);
    return !ec && a == b;
}

bool OwnsLoadedScene(const EditorProject& project, const LuxEngine::Scene& scene) {
    const auto source = PathFromUtf8(scene.GetSourcePath());
    if (!source.is_absolute())
        return false;
    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(project.GetFile().parent_path(), error);
    if (error)
        return false;
    const auto relative = source.lexically_relative(root);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != ".." &&
           relative.extension() == ".lux";
}

LuxUI::String SceneName(const EditorDocument::TabInfo& tab) {
    return tab.path.empty() ? LUX_UI_TEXT("새 씬 %1").arg(tab.id)
                            : LuxUI::FileInfo(Q(tab.path)).fileName();
}

std::vector<LuxEngine::uint32> SelectedSubtreeRoots(const LuxEngine::Scene& scene,
                                                    std::vector<LuxEngine::uint32> selected) {
    const std::unordered_set<LuxEngine::uint32> all(selected.begin(), selected.end());
    std::erase_if(selected, [&](auto id) {
        for (auto parent = scene.GetParent(id); parent; parent = scene.GetParent(parent))
            if (all.contains(parent))
                return true;
        return false;
    });
    return selected;
}
} // namespace

void EditorWindow::BuildSceneMenus() {
    auto* menu = menuBar()->addMenu(LUX_UI_TEXT("씬"));
    menu->setObjectName(LUX_UI_TEXT("sceneMenu"));
    BuildPrefabMenus(menu);
    const auto add = [&](const LuxUI::String& label, const char* name, auto callback) {
        auto* action = menu->addAction(label);
        action->setObjectName(LuxUI::String::fromLatin1(name));
        connect(action, &LuxUI::Action::triggered, this, callback);
        return action;
    };
    add(LUX_UI_TEXT("모든 씬 저장"), "saveAllScenes", [this] { SaveAllScenes(); });
    add(LUX_UI_TEXT("씬 닫기 / 언로드"), "closeScene",
        [this] { RequestCloseScene(document_.GetActiveTabId()); });
    add(LUX_UI_TEXT("씬 복제..."), "duplicateScene", [this] { DuplicateScene(); });
    add(LUX_UI_TEXT("씬 파일 삭제..."), "deleteSceneFile", [this] { DeleteSceneFile(); });
    add(LUX_UI_TEXT("시작 씬으로 지정"), "setStartupScene", [this] { SetStartupScene(); });
    add(LUX_UI_TEXT("시작 씬 실행"), "runStartupScene", [this] {
        if (project_ && OpenSceneDocument(project_->GetSceneFile()))
            RunSceneInWindow();
    });
    menu->addSeparator();
    add(LUX_UI_TEXT("비동기 씬 열기..."), "openSceneAsync", [this] {
        const auto file = LuxUI::FileDialog::getOpenFileName(this, LUX_UI_TEXT("씬 열기"), {},
                                                             LUX_UI_TEXT("Lux 씬 (*.lux)"));
        if (!file.isEmpty())
            LoadSceneAsync(PathFromUtf8(file.toUtf8().toStdString()), false);
    });
    add(LUX_UI_TEXT("씬 프리로드..."), "preloadScene", [this] {
        const auto file = LuxUI::FileDialog::getOpenFileName(this, LUX_UI_TEXT("씬 프리로드"), {},
                                                             LUX_UI_TEXT("Lux 씬 (*.lux)"));
        if (!file.isEmpty())
            LoadSceneAsync(PathFromUtf8(file.toUtf8().toStdString()), true);
    });
    add(LUX_UI_TEXT("프리로드 캐시 비우기"), "unloadSceneCache",
        [this] { sceneManager_.ClearCache(); });
    menu->addSeparator();
    add(LUX_UI_TEXT("씬 중첩 / 인스턴스 추가..."), "instanceScene",
        [this] { AddSceneReference(LuxEngine::SceneReferenceMode::Nested); });
    add(LUX_UI_TEXT("씬 상속..."), "inheritScene",
        [this] { AddSceneReference(LuxEngine::SceneReferenceMode::Inherited); });
    add(LUX_UI_TEXT("Additive 씬 로드..."), "additiveScene",
        [this] { AddSceneReference(LuxEngine::SceneReferenceMode::Additive); });
    add(LUX_UI_TEXT("참조 씬 갱신"), "refreshSceneReferences",
        [this] { RefreshSceneReferences(); });
    add(LUX_UI_TEXT("선택 참조 씬 경로 변경..."), "relinkSceneReference",
        [this] { RelinkSceneReference(); });
    add(LUX_UI_TEXT("선택 참조 씬 다시 로드"), "loadSceneReference", [this] {
        const auto selected = document_.GetSelected();
        if (!selected || !selected.HasComponent<LuxEngine::SceneReferenceComponent>())
            return;
        const auto root = selected.GetId();
        RecordEdit(LUX_UI_TEXT("참조 씬 다시 로드"), [this, root] {
            std::string error;
            if (!sceneManager_.RefreshInstance(document_.GetScene(), root, error))
                throw std::runtime_error(error);
        });
        RefreshAll();
    });
    add(LUX_UI_TEXT("선택 참조 씬 언로드"), "unloadSceneReference", [this] {
        const auto selected = document_.GetSelected();
        if (!selected || !selected.HasComponent<LuxEngine::SceneReferenceComponent>())
            return;
        const auto root = selected.GetId();
        RecordEdit(LUX_UI_TEXT("참조 씬 언로드"), [this, root] {
            std::string error;
            if (!sceneManager_.UnloadInstance(document_.GetScene(), root, error))
                throw std::runtime_error(error);
        });
        RefreshAll();
    });
    add(LUX_UI_TEXT("선택 씬 스트리밍..."), "configureSceneStreaming",
        [this] { ConfigureSceneStreaming(); });
    menu->addSeparator();
    add(LUX_UI_TEXT("선택 항목 그룹화"), "groupEntities", [this] { GroupSelection(); });
    add(LUX_UI_TEXT("그룹 해제"), "ungroupEntities", [this] { UngroupSelection(); });
    add(LUX_UI_TEXT("부모 연결 해제"), "detachEntity", [this] {
        const auto selected = document_.GetSelected();
        if (selected)
            ReparentSelection({selected.GetId()}, 0);
    });
    add(LUX_UI_TEXT("다른 씬으로 이동..."), "moveEntityToScene",
        [this] { ChooseMoveDestination(); });
    menu->addSeparator();
    add(LUX_UI_TEXT("씬 설정..."), "sceneSettings", [this] { EditSceneSettings(); });
    auto* qualityMenu = menu->addMenu(LUX_UI_TEXT("렌더링 품질"));
    using LuxEngine::SceneRenderQuality;
    const auto qualityAction = [&](const LuxUI::String& label, const char* name,
                                   SceneRenderQuality quality) {
        auto* action = qualityMenu->addAction(label);
        action->setObjectName(LuxUI::String::fromLatin1(name));
        connect(action, &LuxUI::Action::triggered, this, [this, quality] {
            if (preview_.IsActive())
                return;
            RecordEdit(LUX_UI_TEXT("렌더링 품질"), [this, quality] {
                auto& scene = document_.GetScene();
                auto settings = scene.GetSettings();
                if (!ApplySceneRenderQuality(settings.render3D, quality) ||
                    !scene.SetSettings(settings))
                    throw std::runtime_error("렌더링 품질을 적용할 수 없습니다.");
            });
            RefreshAll();
        });
    };
    qualityAction(LUX_UI_TEXT("균형 · TAA"), "sceneQualityBalanced", SceneRenderQuality::Balanced);
    qualityAction(LUX_UI_TEXT("높음 · DLSS Quality + RT"), "sceneQualityHigh",
                  SceneRenderQuality::High);
    qualityAction(LUX_UI_TEXT("시네마틱 · DLAA + RT 간접광"), "sceneQualityCinematic",
                  SceneRenderQuality::Cinematic);
    auto* transitions = add(LUX_UI_TEXT("씬 전환 효과"), "sceneTransitions", [] {});
    transitions->setCheckable(true);
    sceneTransitions_ = LuxUI::Settings().value(LUX_UI_TEXT("sceneTransitions"), true).toBool();
    transitions->setChecked(sceneTransitions_);
    connect(transitions, &LuxUI::Action::toggled, this, [this](bool enabled) {
        sceneTransitions_ = enabled;
        LuxUI::Settings().setValue(LUX_UI_TEXT("sceneTransitions"), enabled);
    });
    for (const auto& [name, next] : std::array<std::pair<const char*, bool>, 2>{
             {{"nextScene", true}, {"previousScene", false}}}) {
        auto* action =
            add(next ? LUX_UI_TEXT("다음 씬") : LUX_UI_TEXT("이전 씬"), name, [this, next] {
                const auto tabs = document_.ListTabs();
                const auto current =
                    std::find_if(tabs.begin(), tabs.end(), [this](const auto& tab) {
                        return tab.id == document_.GetActiveTabId();
                    });
                const auto index = static_cast<size_t>(std::distance(tabs.begin(), current));
                SwitchSceneDocument(tabs[(index + (next ? 1 : tabs.size() - 1)) % tabs.size()].id);
            });
        action->setShortcut(next ? LuxUI::KeySequence(LuxUI::Flags::CTRL | LuxUI::Flags::Key_Tab)
                                 : LuxUI::KeySequence(LuxUI::Flags::CTRL | LuxUI::Flags::SHIFT |
                                                      LuxUI::Flags::Key_Tab));
    }
}

void EditorWindow::RefreshSceneTabs() {
    if (!sceneTabs_)
        return;
    refreshingSceneTabs_ = true;
    const LuxUI::SignalBlocker block(sceneTabs_);
    const auto tabs = document_.ListTabs();
    while (sceneTabs_->count() > static_cast<int>(tabs.size()))
        sceneTabs_->removeTab(sceneTabs_->count() - 1);
    for (size_t index = 0; index < tabs.size(); ++index) {
        const auto& tab = tabs[index];
        const auto label = SceneName(tab) + (tab.dirty ? LUX_UI_TEXT(" *") : LuxUI::String());
        if (static_cast<int>(index) >= sceneTabs_->count())
            sceneTabs_->addTab(label);
        else
            sceneTabs_->setTabText(static_cast<int>(index), label);
        sceneTabs_->setTabData(static_cast<int>(index),
                               LuxUI::Variant::fromValue<qulonglong>(tab.id));
        sceneTabs_->setTabToolTip(static_cast<int>(index), Q(tab.path));
        if (tab.id == document_.GetActiveTabId())
            sceneTabs_->setCurrentIndex(static_cast<int>(index));
    }
    refreshingSceneTabs_ = false;
}

EditorDocument::TabId EditorWindow::NewSceneDocument() {
    StopPreview();
    EndTimelineEdit();
    CancelViewportEdit();
    tabSessions_[document_.GetActiveTabId()].project = project_;
    const auto tab = document_.NewTab();
    tabSessions_[tab].project = project_;
    ApplyProjectPreferences();
    RememberSceneBaseline();
    RefreshAll();
    return tab;
}

bool EditorWindow::SwitchSceneDocument(EditorDocument::TabId id, bool animate) {
    if (!document_.GetScene(id))
        return false;
    if (id == document_.GetActiveTabId())
        return true;
    if (!restoringHistory_) {
        StopPreview();
        EndTimelineEdit();
        CancelViewportEdit();
    } else {
        viewportEditBefore_.clear();
        timelineBefore_.clear();
    }
    canvas_->CancelInteraction();
    overviewCanvas_->CancelInteraction();
    canvas3D_->CancelInteraction();
    const LuxUI::Pixmap previous =
        animate && sceneTransitions_ && isVisible() ? viewportTabs_->grab() : LuxUI::Pixmap();
    tabSessions_[document_.GetActiveTabId()].project = project_;
    if (!document_.ActivateTab(id))
        return false;
    if (const auto context = tabSessions_.find(id); context != tabSessions_.end())
        project_ = context->second.project;
    ApplyProjectPreferences();
    RefreshAll();
    if (!previous.isNull())
        AnimateSceneTransition(previous);
    return true;
}

bool EditorWindow::OpenSceneDocument(const std::filesystem::path& path, bool asynchronous) {
    if (asynchronous) {
        LoadSceneAsync(path, false);
        return true;
    }
    return OpenProjectScene(path);
}

bool EditorWindow::CloseSceneDocument(EditorDocument::TabId id, bool discardDirty) {
    if (!document_.GetScene(id) || (document_.IsDirty(id) && !discardDirty))
        return false;
    StopPreview();
    EndTimelineEdit();
    CancelViewportEdit();
    const auto path = document_.GetPath(id);
    if (!document_.CloseTab(id, discardDirty))
        return false;
    InvalidateSceneHistory(id);
    tabSessions_[id].ClearRecovery();
    tabSessions_.erase(id);
    if (!path.empty())
        sceneManager_.Unload(PathFromUtf8(path));
    const auto active = document_.GetActiveTabId();
    if (const auto context = tabSessions_.find(active); context != tabSessions_.end())
        project_ = context->second.project;
    else {
        tabSessions_[active].project = project_;
        RememberSceneBaseline();
    }
    ApplyProjectPreferences();
    RefreshAll();
    return true;
}

bool EditorWindow::RequestCloseScene(EditorDocument::TabId id) {
    if (!document_.GetScene(id))
        return false;
    if (document_.IsDirty(id)) {
        if (!SwitchSceneDocument(id, false))
            return false;
        const auto answer = LuxUI::MessageBox::question(
            this, LUX_UI_TEXT("씬 닫기"), LUX_UI_TEXT("변경 사항을 저장하시겠습니까?"),
            LuxUI::MessageBox::Save | LuxUI::MessageBox::Discard | LuxUI::MessageBox::Cancel,
            LuxUI::MessageBox::Save);
        if (answer == LuxUI::MessageBox::Cancel ||
            (answer == LuxUI::MessageBox::Save && !SaveScene(false)))
            return false;
    }
    return CloseSceneDocument(id, true);
}

void EditorWindow::ResetSceneWorkspace() {
    ++sceneLoadGeneration_;
    undo_->clear();
    tabSessions_.clear();
    const auto active = document_.GetActiveTabId();
    for (const auto& tab : document_.ListTabs())
        if (tab.id != active)
            document_.CloseTab(tab.id, true);
    viewportEditBefore_.clear();
    timelineBefore_.clear();
    canvas_->CancelInteraction();
    overviewCanvas_->CancelInteraction();
    canvas3D_->CancelInteraction();
}

void EditorWindow::LoadSceneAsync(const std::filesystem::path& path, bool preload) {
    if (!preload) {
        if (const auto tab = document_.FindTabByPath(PathUtf8(path))) {
            SwitchSceneDocument(tab);
            return;
        }
    }
    for (const auto& pending : pendingSceneLoads_)
        if (pending.generation == sceneLoadGeneration_ && pending.preload == preload &&
            SameFile(path, pending.path))
            return;
    if (pendingSceneLoads_.size() >= 8) {
        Log(LUX_UI_TEXT("진행 중인 씬 로드가 끝난 후 다시 시도해 주세요."), true);
        return;
    }
    PendingSceneLoad request;
    request.path = path;
    request.project = project_;
    request.generation = sceneLoadGeneration_;
    request.origin = document_.GetActiveTabId();
    request.preload = preload;
    try {
        if (!preload) {
            std::string error;
            request.diskRevision = ReadSceneFileRevision(path, error);
            if (!request.diskRevision) {
                Log(Q(error), true);
                return;
            }
        }
        request.result = preload ? sceneManager_.PreloadAsync(path) : sceneManager_.LoadAsync(path);
    } catch (const std::exception& error) {
        Log(LUX_UI_TEXT("씬 로드를 시작하지 못했습니다: %1")
                .arg(LuxUI::String::fromUtf8(error.what())),
            true);
        return;
    }
    pendingSceneLoads_.push_back(std::move(request));
    sceneLoadProgress_->setToolTip(
        LUX_UI_TEXT("씬 로드 %1개 진행 중").arg(pendingSceneLoads_.size()));
    sceneLoadProgress_->show();
    sceneLoadTimer_.start();
}

void EditorWindow::PollSceneLoads() {
    for (size_t index = 0; index < pendingSceneLoads_.size();) {
        if (pendingSceneLoads_[index].result.wait_for(std::chrono::seconds(0)) !=
            std::future_status::ready) {
            ++index;
            continue;
        }
        const auto& pending = pendingSceneLoads_[index];
        std::error_code autosaveError;
        if (LuxUI::Application::activeModalWidget() && !pending.preload &&
            pending.generation == sceneLoadGeneration_ && pending.project &&
            !document_.FindTabByPath(PathUtf8(pending.path)) &&
            std::filesystem::is_regular_file(pending.project->GetAutosaveFile(pending.path),
                                             autosaveError)) {
            ++index;
            continue;
        }
        auto request = std::move(pendingSceneLoads_[index]);
        pendingSceneLoads_.erase(pendingSceneLoads_.begin() + static_cast<std::ptrdiff_t>(index));
        LuxEngine::SceneLoadResult result;
        try {
            result = request.result.get();
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        if (request.generation != sceneLoadGeneration_)
            continue;
        std::string warning;
        if (!result && !request.preload) {
            const auto originalError = result.error;
            result.scene = ReadAuthoredScene(request.path, result.error);
            if (result.scene)
                warning = originalError;
        }
        const bool brokenOriginal = !result;
        if (brokenOriginal && (request.preload || !request.project ||
                               !request.project->ContainsScene(request.path))) {
            Log(LUX_UI_TEXT("씬 로드 실패: %1").arg(Q(result.error)), true);
            continue;
        }
        if (request.preload)
            continue;
        if (request.project) {
            if (result && !OwnsLoadedScene(*request.project, *result.scene)) {
                request.project.reset();
            } else if (project_ && project_->GetFile() == request.project->GetFile()) {
                request.project = project_;
            } else {
                for (const auto& [tab, session] : tabSessions_) {
                    const auto& context = session.project;
                    (void)tab;
                    if (context && context->GetFile() == request.project->GetFile()) {
                        request.project = context;
                        break;
                    }
                }
            }
        }
        if (const auto existing = document_.FindTabByPath(PathUtf8(request.path))) {
            if (document_.GetActiveTabId() == request.origin &&
                !LuxUI::Application::activeModalWidget())
                SwitchSceneDocument(existing);
            continue;
        }
        bool recovered = false;
        if (request.project &&
            (brokenOriginal || request.project->HasNewerAutosave(request.path))) {
            const auto autosave = request.project->GetAutosaveFile(request.path);
            if (brokenOriginal) {
                LuxEngine::Scene validation;
                if (autosave.empty() || !validation.Deserialize(PathUtf8(autosave))) {
                    Log(LUX_UI_TEXT("씬 로드 실패: %1").arg(Q(result.error)), true);
                    continue;
                }
            }
            using Box = LuxUI::MessageBox;
            const auto text =
                brokenOriginal
                    ? LUX_UI_TEXT("%1 원본을 읽을 수 없습니다. 자동 저장본으로 복구하시겠습니까?")
                    : LUX_UI_TEXT("%1의 최신 자동 저장본을 복구하시겠습니까?\n"
                                  "아니요를 선택하면 원본을 엽니다.");
            const auto answer = Box::question(
                this, LUX_UI_TEXT("씬 자동 저장 복구"), text.arg(Q(request.path)),
                brokenOriginal ? Box::Yes | Box::Cancel : Box::Yes | Box::No | Box::Cancel,
                brokenOriginal ? Box::Cancel : Box::Yes);
            if (request.generation != sceneLoadGeneration_ ||
                document_.FindTabByPath(PathUtf8(request.path)) ||
                (answer != Box::Yes && (brokenOriginal || answer != Box::No)))
                continue;
            if (answer == Box::Yes) {
                recovered = request.project->RecoverAutosave(request.path, autosave, [&] {
                    warning.clear();
                    result.scene = LuxEngine::SceneManager().Load(autosave, warning);
                    if (!result.scene)
                        result.scene = ReadAuthoredScene(autosave, result.error);
                    return bool(result.scene);
                });
                if (!recovered) {
                    Log(LUX_UI_TEXT("자동 저장본을 복구할 수 없습니다: %1").arg(Q(autosave)), true);
                    continue;
                }
            }
        }
        const bool foreground = document_.GetActiveTabId() == request.origin &&
                                !LuxUI::Application::activeModalWidget();
        if (foreground) {
            StopPreview();
            EndTimelineEdit();
            CancelViewportEdit();
        }
        tabSessions_[document_.GetActiveTabId()].project = project_;
        const auto previous = document_.GetActiveTabId();
        const auto id =
            document_.AdoptTab(PathUtf8(request.path), std::move(result.scene), recovered,
                               std::move(warning), std::move(request.diskRevision));
        if (!id) {
            Log(Q(document_.GetLastError()), true);
            continue;
        }
        project_ = request.project;
        tabSessions_[id].project = project_;
        if (!document_.GetLoadWarning().empty())
            Log(Q(document_.GetLoadWarning()), true);
        RememberSceneBaseline(!recovered);
        if (!foreground) {
            document_.ActivateTab(previous);
            project_ = tabSessions_[previous].project;
        }
        ApplyProjectPreferences();
        RefreshAll();
    }
    if (pendingSceneLoads_.empty()) {
        sceneLoadTimer_.stop();
        sceneLoadProgress_->hide();
    }
}

void EditorWindow::RememberSceneBaseline(bool clean) {
    RememberSceneBaseline(document_.GetActiveTabId(), clean);
}

void EditorWindow::RememberSceneBaseline(EditorDocument::TabId tab, bool clean) {
    if (clean) {
        const auto snapshot = SnapshotScene(tab);
        if (!snapshot.isEmpty())
            tabSessions_[tab].clean = snapshot;
        tabSessions_[tab].autosavedAt = std::chrono::steady_clock::now();
    } else
        tabSessions_[tab].clean.clear();
}

void EditorWindow::UpdateSceneDirty(EditorDocument::TabId id, const EditorSnapshot& snapshot) {
    const auto& clean = tabSessions_[id].clean;
    document_.SetDirty(id, clean.isEmpty() || clean.scene != snapshot.scene);
}

EditorSnapshot EditorWindow::SnapshotScene(EditorDocument::TabId id) {
    auto* scene = document_.GetScene(id);
    std::string serialized;
    if (!scene || !scene->SerializeToString(serialized))
        return {};
    EditorSnapshot snapshot;
    snapshot.scene = LuxUI::ByteArray(serialized.data(), static_cast<qsizetype>(serialized.size()));
    snapshot.sourcePath = scene->GetSourcePath();
    snapshot.selection = document_.GetSelection(id);
    for (const auto entity : scene->GetComponentEntityIds<LuxEngine::AnimationComponent>())
        snapshot.animationTimes.emplace_back(
            entity, scene->GetComponent<LuxEngine::AnimationComponent>(entity).currentTime);
    return snapshot;
}

void EditorWindow::RestoreSceneAt(EditorDocument::TabId id, const EditorSnapshot& snapshot,
                                  std::optional<LuxEngine::uint32> selected, bool activate) {
    if (snapshot.isEmpty() || !document_.GetScene(id))
        return;
    CancelViewportEdit();
    const LuxUI::ScopedValueRollback<bool> restoring(restoringHistory_, true);
    const std::string data(snapshot.scene.constData(), static_cast<size_t>(snapshot.scene.size()));
    if (!document_.ReplaceSceneFromData(id, data, selected, snapshot.sourcePath)) {
        Log(LUX_UI_TEXT("씬 편집 이력을 복원하지 못했습니다."), true);
        return;
    }
    document_.SetSelection(id, snapshot.selection, selected);
    auto* scene = document_.GetScene(id);
    for (const auto& [entity, time] : snapshot.animationTimes)
        if (auto* animation = scene->TryGetComponent<LuxEngine::AnimationComponent>(entity))
            animation->currentTime = time;
    UpdateSceneDirty(id,
                     snapshot.sourcePath == scene->GetSourcePath() ? snapshot : SnapshotScene(id));
    if (activate)
        SwitchSceneDocument(id, false);
    RefreshAll();
}

void EditorWindow::InvalidateSceneHistory(EditorDocument::TabId id) {
    for (int index = 0; index < undo_->count(); ++index)
        if (auto* command = dynamic_cast<SceneEditCommand*>(
                const_cast<LuxUI::UndoCommand*>(undo_->command(index)));
            command && command->Touches(id))
            command->Discard();
}

void EditorWindow::PushSceneCommand(SceneEditCommand* command) {
    constexpr size_t Budget = 256 * 1024 * 1024;
    size_t bytes = command->Bytes();
    for (int index = 0; index < undo_->index(); ++index)
        if (const auto* previous = dynamic_cast<const SceneEditCommand*>(undo_->command(index)))
            bytes += previous->Bytes();
    const auto limit = std::max(Budget, command->Bytes());
    for (int index = 0; index < undo_->index() && bytes > limit; ++index)
        if (auto* previous = dynamic_cast<SceneEditCommand*>(
                const_cast<LuxUI::UndoCommand*>(undo_->command(index)))) {
            bytes -= previous->Bytes();
            previous->Discard();
        }
    undo_->push(command);
}

bool EditorWindow::SaveAllScenes(bool currentProjectOnly) {
    EndTimelineEdit();
    CancelViewportEdit();
    const auto selectedProject = project_;
    std::vector<EditorDocument::TabId> pending;
    for (const auto& tab : document_.ListTabs()) {
        if (!tab.dirty)
            continue;
        if (currentProjectOnly) {
            const auto context = tabSessions_.find(tab.id);
            if (!selectedProject || context == tabSessions_.end() || !context->second.project ||
                context->second.project->GetFile() != selectedProject->GetFile())
                continue;
        }
        pending.push_back(tab.id);
    }
    if (pending.size() > 1) {
        std::string error;
        for (auto id : pending)
            if (!document_.CanSave(id, error)) {
                ShowError(LUX_UI_TEXT("모두 저장 전 확인 실패"), Q(error));
                return false;
            }
    }
    for (size_t i = 0; i < pending.size(); ++i) {
        if (SaveSceneTab(pending[i], false))
            continue;
        Log(LUX_UI_TEXT("모두 저장 중단 · 저장 완료 %1개 · 중단한 탭 %2 · 미시도 %3개")
                .arg(static_cast<int>(i))
                .arg(static_cast<unsigned long long>(pending[i]))
                .arg(static_cast<int>(pending.size() - i - 1)),
            true);
        return false;
    }
    return true;
}

void EditorWindow::DuplicateScene() {
    StopPreview();
    EndTimelineEdit();
    CancelViewportEdit();
    auto path = LuxUI::FileDialog::getSaveFileName(this, LUX_UI_TEXT("씬 복제"), {},
                                                   LUX_UI_TEXT("Lux 씬 (*.lux)"));
    if (path.isEmpty())
        return;
    if (LuxUI::FileInfo(path).suffix().isEmpty())
        path += LUX_UI_TEXT(".lux");
    const auto context = project_;
    const auto id = document_.DuplicateTab(document_.GetActiveTabId(), path.toUtf8().toStdString());
    if (!id) {
        ShowError(LUX_UI_TEXT("씬 복제 실패"), Q(document_.GetLastError()));
        return;
    }
    project_ = context && context->ContainsScene(PathFromUtf8(document_.GetPath())) ? context
                                                                                    : std::nullopt;
    tabSessions_[id].project = project_;
    ApplyProjectPreferences();
    RememberSceneBaseline();
    RefreshAll();
}

void EditorWindow::DeleteSceneFile() {
    const auto path = PathFromUtf8(document_.GetPath());
    if (!project_ || path.empty() || !project_->ContainsScene(path)) {
        Log(LUX_UI_TEXT("프로젝트에 저장된 씬을 선택해 주세요."), true);
        return;
    }
    if (SameFile(path, project_->GetSceneFile())) {
        Log(LUX_UI_TEXT("다른 시작 씬을 지정한 후 삭제해 주세요."), true);
        return;
    }
    if (LuxUI::MessageBox::question(
            this, LUX_UI_TEXT("씬 파일 삭제"),
            LUX_UI_TEXT("%1 파일을 삭제하시겠습니까?").arg(Q(path.filename())),
            LuxUI::MessageBox::Yes | LuxUI::MessageBox::Cancel,
            LuxUI::MessageBox::Cancel) != LuxUI::MessageBox::Yes)
        return;
    std::error_code error;
    if (!std::filesystem::remove(path, error)) {
        ShowError(LUX_UI_TEXT("씬 삭제 실패"),
                  Q(error ? ErrorMessageUtf8(error) : "씬 파일을 찾을 수 없습니다."));
        return;
    }
    project_->ClearAutosave(path);
    CloseSceneDocument(document_.GetActiveTabId(), true);
}

void EditorWindow::SetStartupScene() {
    if (!project_)
        return;
    if ((document_.GetPath().empty() || document_.IsDirty()) && !SaveScene(false))
        return;
    if (!project_) {
        Log(LUX_UI_TEXT("시작 씬은 프로젝트 안에 저장해 주세요."), true);
        return;
    }
    std::string error;
    if (!project_->SetStartScene(PathFromUtf8(document_.GetPath()), error)) {
        ShowError(LUX_UI_TEXT("시작 씬 지정 실패"), Q(error));
        return;
    }
    for (auto& [id, session] : tabSessions_)
        if (session.project && session.project->GetFile() == project_->GetFile())
            session.project = project_;
    for (auto& pending : pendingSceneLoads_)
        if (pending.project && pending.project->GetFile() == project_->GetFile())
            pending.project = project_;
    RefreshAll();
}

void EditorWindow::EditSceneSettings() {
    if (preview_.IsActive())
        return;
    const auto settings = ShowSceneSettingsDialog(this, document_.GetScene().GetSettings(),
                                                  document_.GetScene().GetSourcePath());
    if (!settings)
        return;
    RecordEdit(LUX_UI_TEXT("씬 설정"), [this, &settings] {
        if (!document_.GetScene().SetSettings(*settings))
            throw std::runtime_error("씬 설정 값이 유효하지 않습니다.");
    });
    RefreshAll();
}

void EditorWindow::AddSceneReference(LuxEngine::SceneReferenceMode mode) {
    if (preview_.IsActive())
        return;
    const auto file = LuxUI::FileDialog::getOpenFileName(this, LUX_UI_TEXT("참조 씬 선택"), {},
                                                         LUX_UI_TEXT("Lux 씬 (*.lux)"));
    if (file.isEmpty())
        return;
    const auto path = PathFromUtf8(file.toUtf8().toStdString());
    if (SameFile(path, PathFromUtf8(document_.GetPath()))) {
        Log(LUX_UI_TEXT("씬 자체를 참조할 수 없습니다."), true);
        return;
    }
    if (project_) {
        std::string error;
        auto source = sceneManager_.Load(path, error);
        if (!project_->ContainsScene(path) || !source ||
            !ValidateProjectSceneReferences(*project_, *source, error)) {
            Log(error.empty() ? LUX_UI_TEXT("프로젝트 안의 씬을 선택해 주세요.") : Q(error), true);
            return;
        }
    }
    RecordEdit(LUX_UI_TEXT("씬 참조 추가"), [this, path, mode] {
        std::string error;
        const auto root = sceneManager_.AddSceneInstance(document_.GetScene(), path, mode, error);
        if (!root)
            throw std::runtime_error(error);
        document_.Select(root);
    });
    RefreshAll();
}

void EditorWindow::RefreshSceneReferences() {
    RecordEdit(LUX_UI_TEXT("참조 씬 갱신"), [this] {
        std::string error;
        if (!sceneManager_.RefreshInstances(document_.GetScene(), error))
            throw std::runtime_error(error);
    });
    RefreshAll();
}

void EditorWindow::RelinkSceneReference() {
    const auto selected = document_.GetSelected();
    if (preview_.IsActive() || !selected ||
        !selected.HasComponent<LuxEngine::SceneReferenceComponent>())
        return;
    const auto file = LuxUI::FileDialog::getOpenFileName(
        this, LUX_UI_TEXT("참조 씬 경로 변경"),
        Q(selected.GetComponent<LuxEngine::SceneReferenceComponent>().path),
        LUX_UI_TEXT("Lux 씬 (*.lux)"));
    if (file.isEmpty())
        return;
    const auto path = PathFromUtf8(file.toUtf8().toStdString());
    if (SameFile(path, PathFromUtf8(document_.GetPath())) ||
        (project_ && !project_->ContainsScene(path))) {
        Log(LUX_UI_TEXT("참조할 다른 프로젝트 씬을 선택해 주세요."), true);
        return;
    }
    std::string error;
    auto source = sceneManager_.Load(path, error);
    if (!source || (project_ && !ValidateProjectSceneReferences(*project_, *source, error))) {
        Log(Q(error), true);
        return;
    }
    const auto root = selected.GetId();
    RecordEdit(LUX_UI_TEXT("참조 씬 경로 변경"), [this, root, path] {
        auto& scene = document_.GetScene();
        scene.GetComponent<LuxEngine::SceneReferenceComponent>(root).path =
            PathUtf8(std::filesystem::weakly_canonical(path));
        std::string error;
        if (!sceneManager_.RefreshInstance(scene, root, error))
            throw std::runtime_error(error);
    });
    RefreshAll();
}

void EditorWindow::ConfigureSceneStreaming() {
    const auto selected = document_.GetSelected();
    if (!selected || !selected.HasComponent<LuxEngine::SceneReferenceComponent>() ||
        preview_.IsActive())
        return;
    const auto reference = selected.GetComponent<LuxEngine::SceneReferenceComponent>();
    LuxUI::Dialog dialog(this);
    dialog.setWindowTitle(LUX_UI_TEXT("씬 스트리밍"));
    auto* layout = new LuxUI::FormLayout(&dialog);
    auto number = [&](const LuxUI::String& label, double value, double minimum, double maximum) {
        auto* field = new LuxUI::DoubleSpinBox(&dialog);
        field->setDecimals(2);
        field->setRange(minimum, maximum);
        field->setValue(value);
        layout->addRow(label, field);
        return field;
    };
    auto* enabled = new LuxUI::CheckBox(LUX_UI_TEXT("거리 기반 스트리밍"), &dialog);
    enabled->setChecked(reference.streamLoadRadius > 0);
    layout->addRow(enabled);
    const auto position = document_.GetScene().GetWorldTransform(selected.GetId()).position;
    auto* x =
        number(LUX_UI_TEXT("중심 X"),
               reference.streamLoadRadius > 0 ? reference.streamCenter.x : position.x, -1e15, 1e15);
    auto* y =
        number(LUX_UI_TEXT("중심 Y"),
               reference.streamLoadRadius > 0 ? reference.streamCenter.y : position.y, -1e15, 1e15);
    auto* spatial = new LuxUI::CheckBox(LUX_UI_TEXT("3D 거리 사용"), &dialog);
    spatial->setChecked(reference.streamCenterZ.has_value());
    layout->addRow(spatial);
    auto* z =
        number(LUX_UI_TEXT("중심 Z"), reference.streamCenterZ.value_or(position.z), -1e15, 1e15);
    z->setEnabled(spatial->isChecked());
    connect(spatial, &LuxUI::CheckBox::toggled, z, &LuxUI::DoubleSpinBox::setEnabled);
    auto* load =
        number(LUX_UI_TEXT("로드 반경"),
               reference.streamLoadRadius > 0 ? reference.streamLoadRadius : 30, .01, 1000000);
    auto* unload =
        number(LUX_UI_TEXT("언로드 반경"),
               reference.streamUnloadRadius > 0 ? reference.streamUnloadRadius : 40, .01, 1000000);
    const auto initialX = x->value(), initialY = y->value(), initialZ = z->value();
    const auto initialLoad = load->value(), initialUnload = unload->value();
    auto* buttons = new LuxUI::DialogButtonBox(
        LuxUI::DialogButtonBox::Ok | LuxUI::DialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &LuxUI::DialogButtonBox::accepted, &dialog, &LuxUI::Dialog::accept);
    connect(buttons, &LuxUI::DialogButtonBox::rejected, &dialog, &LuxUI::Dialog::reject);
    if (dialog.exec() != LuxUI::Dialog::Accepted)
        return;
    const auto id = selected.GetId();
    const bool wasEnabled = reference.streamLoadRadius > 0;
    const auto picked = [wasEnabled](const auto* field, double initial, double original) {
        return wasEnabled && field->value() == initial ? original : field->value();
    };
    const LuxEngine::Vec2 center{picked(x, initialX, reference.streamCenter.x),
                                 picked(y, initialY, reference.streamCenter.y)};
    const auto centerZ = picked(z, initialZ, reference.streamCenterZ.value_or(position.z));
    const bool use3D = spatial->isChecked();
    const float radius =
        enabled->isChecked() ? picked(load, initialLoad, reference.streamLoadRadius) : 0;
    const float outer =
        enabled->isChecked() ? picked(unload, initialUnload, reference.streamUnloadRadius) : 0;
    RecordEdit(LUX_UI_TEXT("씬 스트리밍 설정"), [this, id, center, centerZ, use3D, radius, outer] {
        std::string error;
        auto& scene = document_.GetScene();
        const bool configured =
            use3D ? sceneManager_.ConfigureStreaming3D(scene, id, {center.x, center.y, centerZ},
                                                       radius, outer, error)
                  : sceneManager_.ConfigureStreaming(scene, id, center, radius, outer, error);
        if (!configured)
            throw std::runtime_error(error);
    });
    RefreshAll();
}

void EditorWindow::TickSceneStreaming() {
    if (!viewportEditBefore_.isEmpty() || !timelineBefore_.isEmpty())
        return;
    if (preview_.IsActive() || refreshingHierarchy_ || restoringHistory_)
        return;
    double x, y, height;
    canvas_->GetView(x, y, height);
    bool changed = false;
    std::string error;
    auto& scene = document_.GetScene();
    const bool spatial = viewportTabs_->currentWidget() == canvas3D_;
    const auto start = std::chrono::steady_clock::now();
    const bool updated =
        spatial ? sceneManager_.UpdateStreaming3D(scene, canvas3D_->GetViewCamera().GetPosition(),
                                                  error, &changed)
                : sceneManager_.UpdateStreaming(scene, {x, y}, error, &changed);
    if (sceneManager_.GetStreamingStats().applyTimeMs > 0)
        if (const auto renderer = canvas3D_->GetRenderer())
            renderer->QueueProfileWork(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count(),
                sceneManager_.GetStreamingStats().applyTimeMs);
    if (!updated) {
        // A failing source is reported once for its current configuration, never once per frame.
        if (Q(error) != property("streamingError").toString()) {
            setProperty("streamingError", Q(error));
            Log(Q(error), true);
        }
    } else if (changed) {
        setProperty("streamingError", LuxUI::String());
    }
    if (changed)
        RefreshAll();
}

void EditorWindow::ReparentSelection(const std::vector<LuxEngine::uint32>& children,
                                     LuxEngine::uint32 parent) {
    RecordEdit(LUX_UI_TEXT("부모 변경"), [this, children, parent] {
        for (const auto id : children)
            if (!document_.GetScene().SetParent(id, parent, true))
                throw std::runtime_error("부모 관계 또는 변환을 적용할 수 없습니다.");
    });
    RefreshAll();
}

void EditorWindow::GroupSelection() {
    const auto selected = SelectedSubtreeRoots(document_.GetScene(), document_.GetSelection());
    if (selected.empty())
        return;
    RecordEdit(LUX_UI_TEXT("그룹 만들기"), [this, selected] {
        std::array<double, 3> center{};
        for (const auto id : selected) {
            const auto matrix = document_.GetScene().GetWorldMatrix(id);
            for (size_t axis = 0; axis < center.size(); ++axis)
                center[axis] += matrix.elements[12 + axis] / static_cast<double>(selected.size());
        }
        auto group = document_.GetScene().CreateEntity("그룹");
        group.GetComponent<LuxEngine::TransformComponent>().position = {
            static_cast<float>(center[0]), static_cast<float>(center[1]),
            static_cast<float>(center[2])};
        group.AddComponent<LuxEngine::HierarchyComponent>().group = true;
        for (const auto id : selected)
            if (!document_.GetScene().SetParent(id, group.GetId(), true))
                throw std::runtime_error("그룹으로 이동할 수 없습니다.");
        document_.Select(group.GetId());
    });
    RefreshAll();
}

void EditorWindow::UngroupSelection() {
    const auto selected = document_.GetSelected();
    if (!selected || !selected.HasComponent<LuxEngine::HierarchyComponent>() ||
        !selected.GetComponent<LuxEngine::HierarchyComponent>().group)
        return;
    const auto id = selected.GetId();
    RecordEdit(LUX_UI_TEXT("그룹 해제"), [this, id] {
        auto& scene = document_.GetScene();
        const auto parent = scene.GetParent(id);
        for (const auto child : scene.GetChildren(id))
            if (!scene.SetParent(child, parent, true))
                throw std::runtime_error("그룹 해제 변환을 적용할 수 없습니다.");
        scene.DestroyEntity({id, &scene});
        document_.Select(std::nullopt);
    });
    RefreshAll();
}

void EditorWindow::ChooseMoveDestination() {
    LuxUI::StringList names;
    std::vector<EditorDocument::TabId> ids;
    for (const auto& tab : document_.ListTabs())
        if (tab.id != document_.GetActiveTabId()) {
            names.push_back(SceneName(tab) + LUX_UI_TEXT(" (#%1)").arg(tab.id));
            ids.push_back(tab.id);
        }
    if (names.isEmpty() || !document_.GetSelected())
        return;
    bool accepted = false;
    const auto name = LuxUI::InputDialog::getItem(
        this, LUX_UI_TEXT("씬 간 이동"), LUX_UI_TEXT("대상 씬"), names, 0, false, &accepted);
    if (accepted)
        MoveSelectionToScene(ids[static_cast<size_t>(names.indexOf(name))]);
}

bool EditorWindow::MoveSelectionToScene(EditorDocument::TabId targetId) {
    if (preview_.IsActive())
        return false;
    CancelViewportEdit();
    EndTimelineEdit();
    const auto sourceId = document_.GetActiveTabId();
    auto& source = document_.GetScene();
    const auto selected = document_.GetSelection();
    auto* target = document_.GetScene(targetId);
    if (selected.empty() || !target || sourceId == targetId)
        return false;
    const auto roots = SelectedSubtreeRoots(source, selected);
    const auto sourceBefore = SnapshotScene(sourceId), targetBefore = SnapshotScene(targetId);
    if (sourceBefore.isEmpty() || targetBefore.isEmpty())
        return false;
    if (tabSessions_[targetId].clean.isEmpty() && !document_.IsDirty(targetId))
        tabSessions_[targetId].clean = targetBefore;
    const auto sourceSelected = document_.GetSelectedId(sourceId),
               targetSelected = document_.GetSelectedId(targetId);
    const auto restore = [this, sourceId, targetId](const EditorSnapshot& source,
                                                    const EditorSnapshot& destination,
                                                    std::optional<LuxEngine::uint32> sourceEntity,
                                                    std::optional<LuxEngine::uint32> targetEntity) {
        RestoreSceneAt(sourceId, source, sourceEntity, false);
        RestoreSceneAt(targetId, destination, targetEntity, false);
    };
    LuxEngine::uint32 importedId = 0;
    try {
        const auto ids = target->ImportEntities(source, roots);
        std::vector<LuxEngine::uint32> imported;
        imported.reserve(selected.size());
        for (const auto id : selected) {
            if (!ids.contains(id))
                throw std::runtime_error("씬 간 이동 복사에 실패했습니다.");
            imported.push_back(ids.at(id));
        }
        importedId = imported.back();
        for (const auto root : roots)
            source.DestroyEntity({root, &source});
        document_.Select(sourceId, std::nullopt);
        document_.SetSelection(targetId, std::move(imported), importedId);
    } catch (const std::exception& error) {
        restore(sourceBefore, targetBefore, sourceSelected, targetSelected);
        Log(Q(std::string(error.what())), true);
        return false;
    }
    const auto sourceAfter = SnapshotScene(sourceId), targetAfter = SnapshotScene(targetId);
    if (sourceAfter.isEmpty() || targetAfter.isEmpty()) {
        restore(sourceBefore, targetBefore, sourceSelected, targetSelected);
        return false;
    }
    PushSceneCommand(new SceneEditCommand(
        LUX_UI_TEXT("씬 간 오브젝트 이동"),
        [this, restore, sourceBefore, targetBefore, sourceSelected, targetSelected, sourceId] {
            restore(sourceBefore, targetBefore, sourceSelected, targetSelected);
            SwitchSceneDocument(sourceId, false);
        },
        [this, restore, sourceAfter, targetAfter, targetId, importedId] {
            restore(sourceAfter, targetAfter, std::nullopt, importedId);
            SwitchSceneDocument(targetId, false);
        },
        {sourceId, targetId},
        SceneHistoryBytes(sourceBefore) + SceneHistoryBytes(targetBefore) +
            SceneHistoryBytes(sourceAfter) + SceneHistoryBytes(targetAfter)));
    UpdateSceneDirty(sourceId, sourceAfter);
    UpdateSceneDirty(targetId, targetAfter);
    SwitchSceneDocument(targetId);
    RefreshAll();
    return true;
}

void EditorWindow::AnimateSceneTransition(const LuxUI::Pixmap& previous) {
    if (auto* old = viewportTabs_->findChild<LuxUI::Label*>(LUX_UI_TEXT("sceneTransition")))
        delete old;
    auto* overlay = new LuxUI::Label(viewportTabs_);
    overlay->setObjectName(LUX_UI_TEXT("sceneTransition"));
    overlay->setAttribute(LuxUI::Flags::WA_TransparentForMouseEvents);
    overlay->setGeometry(viewportTabs_->rect());
    overlay->setPixmap(previous);
    overlay->setScaledContents(true);
    auto* opacity = new LuxUI::GraphicsOpacityEffect(overlay);
    overlay->setGraphicsEffect(opacity);
    auto* animation = new LuxUI::PropertyAnimation(opacity, "opacity", overlay);
    animation->setStartValue(1.0);
    animation->setEndValue(0.0);
    animation->setDuration(160);
    connect(animation, &LuxUI::PropertyAnimation::finished, overlay, &LuxUI::Label::deleteLater);
    overlay->show();
    overlay->raise();
    animation->start();
}
} // namespace LuxEditor
