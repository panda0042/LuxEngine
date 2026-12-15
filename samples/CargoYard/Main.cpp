#include "Common/SampleApplication.hpp"
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace le = LuxEngine;
namespace fs = std::filesystem;

namespace {
constexpr std::array<double, 3> Stations{0, 22, 44};
constexpr std::array<std::string_view, Stations.size()> StationNames{"A 입고", "B 보관", "C 출고"};
constexpr std::array<size_t, 5> TourStops{0, 1, 2, 1, 0};
constexpr le::Vec4 Steel{.20f, .32f, .39f, 1};
constexpr le::Vec4 Gold{.94f, .60f, .20f, 1};
constexpr le::Vec4 Teal{.23f, .78f, .68f, 1};
constexpr le::Vec4 Blue{.26f, .53f, .82f, 1};
constexpr std::array<le::Vec4, Stations.size()> StationColors{Gold, Blue, Teal};

le::Entity Box(le::Scene& scene, const std::string& name, le::Vec3 position, le::Vec3 size,
               le::Vec4 color) {
    auto box = scene.CreateEntity(name);
    auto& transform = box.GetComponent<le::TransformComponent>();
    transform.position = position;
    transform.scale = size;
    auto& material = box.AddComponent<le::MeshRendererComponent>().material;
    material.albedoColor = color;
    material.roughness = .63f;
    return box;
}

class StationFiles final {
public:
    ~StationFiles() {
        if (directory_.empty())
            return;
        std::error_code error;
        for (const auto& file : paths_)
            if (!file.empty())
                fs::remove(file, error);
        fs::remove(directory_, error);
    }

    const auto& Prepare() {
        if (!directory_.empty())
            return paths_;
        const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = fs::temp_directory_path() / ("LuxCargoYard-" + std::to_string(id));
        if (!fs::create_directory(directory))
            throw std::runtime_error("화물 기지의 임시 씬 디렉터리를 만들 수 없습니다.");
        directory_ = directory;
        for (size_t index = 0; index < Stations.size(); ++index) {
            const auto x = Stations[index];
            le::Scene station;
            Box(station, "적재 플랫폼", {x, .14, -3.5}, {10, .28, 2.8}, Steel)
                .AddComponent<le::BoxCollider3DComponent>();
            for (const double dx : {-4.0, 4.0})
                Box(station, "갠트리 기둥", {x + dx, 2.25, -4.5}, {.42, 4.5, .42}, Steel);
            Box(station, "갠트리 보", {x, 4.5, -4.5}, {8.6, .48, .55}, StationColors[index]);
            Box(station, "출입 표시등", {x, 3.35, -4.1}, {1.6, .35, .2}, StationColors[index]);
            for (int strip = 0; strip < 6; ++strip)
                Box(station, "적재 구역 경계", {x - 3.75 + strip * 1.5, .285, -2.12},
                    {1.05, .018, .14}, StationColors[index]);
            for (int crate = 0; crate < 8; ++crate) {
                const auto offset = double(crate % 4) * 1.28 - 1.92;
                const auto z = crate < 4 ? -3.7 : -2.45;
                auto box = Box(station, "화물", {x + offset, .91, z}, {1.1, 1.1, 1.1},
                               crate % 2 ? StationColors[index] : Steel);
                box.AddComponent<le::BoxCollider3DComponent>();
                box.AddComponent<le::Rigidbody3DComponent>();
            }
            paths_[index] = directory_ / ("station-" + std::to_string(index) + ".lux");
            std::string error;
            if (!le::SceneManager::Save(station, paths_[index], {}, error))
                throw std::runtime_error(error);
        }
        return paths_;
    }

private:
    fs::path directory_;
    std::array<fs::path, Stations.size()> paths_;
};

class CargoYard final : public LuxSamples::SampleApplication {
public:
    static constexpr std::string_view Help =
        "화물 기지: 좌우로 이동해 세 검수 지점을 방문하세요. WASD 이동, E 검수, Space 점프.";

    CargoYard(LuxSamples::Options options, bool tour, fs::path sequence)
        : SampleApplication("화물 기지",
                            tour ? "자동 시연   입고 → 보관 → 출고 → 입고"
                                 : "WASD / 방향키 이동    E 검수    Space 점프",
                            std::move(options)),
          tour_(tour), sequence_(std::move(sequence)) {}

    bool TourCompleted() const {
        return tourStop_ == TourStops.size() && restoredStart_;
    }

private:
    void Reset() override {
        if (!renderer_.IsDeviceValid())
            renderer_.Init(&GetGpuDevice());
        manager_ = std::make_unique<le::SceneManager>();
        scene_ = std::make_unique<le::Scene>();
        checked_.fill(false);
        resident_.fill(true);
        tourStop_ = tourFrames_ = holdFrames_ = 0;
        restoredStart_ = false;
        cameraLead_ = 1.6;
        lastChange_.clear();
        lastApplyMs_ = 0;
        const auto& files = stationFiles_.Prepare();
        std::string error;
        for (size_t i = 0; i < files.size(); ++i) {
            roots_[i] = manager_->AddSceneInstance(*scene_, files[i],
                                                   le::SceneReferenceMode::Nested, error);
            if (!roots_[i] ||
                !manager_->ConfigureStreaming(*scene_, roots_[i], {Stations[i], 0}, 15, 19, error))
                throw std::runtime_error(error);
        }

        Box(*scene_, "통로", {22, -.45, 0}, {62, .9, 12}, {.31f, .37f, .41f, 1})
            .AddComponent<le::BoxCollider3DComponent>();
        for (const double z : {-5.8, 5.8})
            Box(*scene_, "안전 난간", {22, .36, z}, {62, .72, .3}, Steel)
                .AddComponent<le::BoxCollider3DComponent>();
        for (const double x : {-8.7, 52.7})
            Box(*scene_, "경계 펜스", {x, .56, 0}, {.3, 1.12, 12}, Steel)
                .AddComponent<le::BoxCollider3DComponent>();
        for (int x = -6; x <= 50; x += 2)
            Box(*scene_, "차선", {double(x), .014, 2.9}, {1.05, .025, .12}, Gold);
        for (size_t i = 0; i < Stations.size(); ++i)
            markers_[i] =
                Box(*scene_, "검수 지점", {Stations[i], .027, 1.1}, {1.85, .05, 1.85}, Gold);

        player_ = scene_->CreateEntity("검수원");
        player_.GetComponent<le::TransformComponent>().position = {-4, 1.1, 1.1};
        player_.AddComponent<le::CharacterController3DComponent>();
        auto uniform = Box(*scene_, "작업복", {}, {.62, 1.58, .58}, Teal);
        if (!scene_->SetParent(uniform.GetId(), player_.GetId(), false))
            throw std::runtime_error("검수원 메시를 연결할 수 없습니다.");
        auto helmet = Box(*scene_, "안전모", {0, .78, 0}, {.68, .25, .66}, Gold);
        if (!scene_->SetParent(helmet.GetId(), player_.GetId(), false))
            throw std::runtime_error("안전모 메시를 연결할 수 없습니다.");
        le::Input::BindAction("cargo-check", le::LuxKey::E);
        le::Input::BindAction("cargo-jump", le::LuxKey::Space);
        auto settings = scene_->GetSettings();
        settings.render3D.dlss = false;
        settings.render3D.temporalAntialiasing = true;
        settings.render3D.environmentColor = {.29, .34, .40};
        settings.render3D.sun = {{.47, -1, .6}, {1, .93, .82}, 1.8f};
        settings.render3D.gtaoRadius = .25f;
        scene_->SetSettings(settings);
        UpdateZones(-4);
    }

    void UpdateZones(double x) {
        std::string error;
        if (!manager_->UpdateStreaming(*scene_, {x, 0}, error))
            throw std::runtime_error(error);
        const auto stats = manager_->GetStreamingStats();
        if (!(stats.loadedRegions || stats.unloadedRegions))
            return;
        lastApplyMs_ = stats.applyTimeMs;
        lastChange_.clear();
        for (size_t i = 0; i < Stations.size(); ++i) {
            const bool loaded = scene_->GetComponent<le::SceneReferenceComponent>(roots_[i]).loaded;
            if (loaded == resident_[i])
                continue;
            if (!lastChange_.empty())
                lastChange_ += "   ";
            lastChange_ += StationNames[i];
            lastChange_ += loaded ? " 로드" : " 해제";
            resident_[i] = loaded;
            if (i == 0 && loaded && tourStop_ >= 3)
                restoredStart_ = true;
        }
        if (tour_ && !lastChange_.empty())
            le::Log::Info(lastChange_ + " | x=" + std::to_string(x));
    }

    le::Vec3 Simulate(double dt, le::Vec3 movement, bool jump) {
        if (!scene_->SetCharacterMotion3D(player_.GetId(), movement, jump ? 5 : 0))
            throw std::runtime_error("검수원 이동을 설정할 수 없습니다.");
        scene_->OnUpdate(dt);
        if (!scene_->GetLastPhysicsError3D().empty())
            throw std::runtime_error(scene_->GetLastPhysicsError3D());
        const auto position = scene_->GetWorldTransform(player_.GetId()).position;
        UpdateZones(position.x);
        return position;
    }

    void Inspect(size_t index) {
        checked_[index] = true;
        markers_[index].GetComponent<le::MeshRendererComponent>().material.albedoColor = Teal;
    }

    void Step(float dt) override {
        if (tour_)
            return;
        const auto movement = LuxSamples::Movement();
        const auto position = Simulate(dt, {movement.x * 7, 0, -movement.y * 7},
                                       le::Input::WasActionPressed("cargo-jump"));
        if (!le::Input::WasActionPressed("cargo-check"))
            return;
        for (size_t i = 0; i < Stations.size(); ++i)
            if (resident_[i] && std::hypot(position.x - Stations[i], position.z - 1.1) < 1.45)
                Inspect(i);
    }

    void AdvanceTour() {
        if (++tourFrames_ > 540)
            throw std::runtime_error("제한 시간 안에 화물 기지 시연을 완료하지 못했습니다.");
        constexpr double StepTime = 1.0 / 30.0;
        const auto station = TourStops[tourStop_];
        const auto before = scene_->GetWorldTransform(player_.GetId()).position.x;
        const auto distance = Stations[station] - before;
        const auto speed = std::clamp(distance * 8, -13.0, 13.0);
        const auto position = Simulate(StepTime, {speed, 0, 0}, false);
        const double lead = speed < -.1 ? -2.4 : speed > .1 ? 2.4 : cameraLead_;
        cameraLead_ += (lead - cameraLead_) * .08;
        if (std::abs(Stations[station] - position.x) >= .34 || !resident_[station])
            return;
        Inspect(station);
        if (++holdFrames_ >= 16) {
            holdFrames_ = 0;
            ++tourStop_;
        }
    }

    void Draw(float) override {
        if (tour_ && !IsPaused() && tourStop_ < TourStops.size())
            AdvanceTour();
        const auto position = scene_->GetWorldTransform(player_.GetId()).position;
        const auto aspect = double(GetWindow().GetWidth()) / std::max(1u, GetWindow().GetHeight());
        camera_.SetPerspective(le::ToRadians(48), aspect, .1, 100);
        camera_.SetPosition({position.x + cameraLead_ * 1.35, 14, 13});
        camera_.SetTarget({position.x + cameraLead_, .6, -.8});
        const auto& settings = scene_->GetSettings();
        le::Renderer3D::ScopedContext context(renderer_);
        renderer_.ResetStats();
        renderer_.BeginScene(camera_, settings.render3D, settings.exposure);
        scene_->OnRender3D();
        renderer_.EndScene();
        if (!renderer_.GetStats().meshCount)
            throw std::runtime_error("화물 기지의 3D 메시를 렌더러에 제출하지 못했습니다.");

        const auto complete = std::ranges::count(checked_, true);
        const auto loaded = std::ranges::count(resident_, true);
        const auto left = HalfWidth() - 6.45f;
        LuxSamples::Panel({left + 3.17f, 3.44f}, {6.35f, 2.1f});
        LuxSamples::Text(complete == std::ssize(checked_)
                             ? "전체 화물 검수 완료"
                             : "검수 " + std::to_string(complete) + "/3",
                         {left + .25f, 4.26f}, .045f);
        for (size_t i = 0; i < Stations.size(); ++i) {
            const auto x = left + .75f + double(i) * 1.95;
            LuxSamples::Quad({x - .25, 3.58}, {.18, .18},
                             resident_[i] ? StationColors[i] : le::Vec4{.43f, .42f, .39f, 1});
            LuxSamples::Text(StationNames[i], {x, 3.69}, .038f);
        }
        std::ostringstream status;
        status << "로드 " << loaded << "/3   적용 " << std::fixed << std::setprecision(1)
               << lastApplyMs_ << " ms";
        LuxSamples::Text(status.str(), {left + .25f, 3.29f}, .038f);
        LuxSamples::Text(lastChange_, {left + .25f, 2.86f}, .035f);
        if (!sequence_.empty() && !GetGpuDevice().RequestFrameCapture())
            throw std::runtime_error("시연 프레임 캡처를 요청하지 못했습니다.");
    }

    void OnFramePresented() override {
        if (!tour_)
            return;
        if (GetGpuDevice().GetFrameStats().dlssPasses)
            throw std::runtime_error("DLSS가 켜진 시연 프레임이 감지되었습니다.");
        if (!sequence_.empty()) {
            std::ostringstream name;
            name << "frame-" << std::setfill('0') << std::setw(4) << ++captured_ << ".ppm";
            LuxSamples::WritePpmCapture(GetGpuDevice(), sequence_ / name.str());
        }
        if (tourStop_ != TourStops.size())
            return;
        if (!TourCompleted() || !std::ranges::all_of(checked_, [](bool value) { return value; }))
            throw std::runtime_error("모든 구역을 검수하고 입고 구역을 다시 로드해야 합니다.");
        le::Log::Info("화물 기지 시연 완료. 세 구역 검수와 입고 구역 재로드 확인.");
        Close();
    }

    StationFiles stationFiles_;
    std::unique_ptr<le::Scene> scene_;
    std::unique_ptr<le::SceneManager> manager_;
    std::array<le::uint32, Stations.size()> roots_{};
    std::array<le::Entity, Stations.size()> markers_{};
    std::array<bool, Stations.size()> checked_{};
    std::array<bool, Stations.size()> resident_{};
    bool tour_;
    fs::path sequence_;
    size_t tourStop_ = 0;
    unsigned tourFrames_ = 0, holdFrames_ = 0, captured_ = 0;
    bool restoredStart_ = false;
    double cameraLead_ = 1.6;
    double lastApplyMs_ = 0;
    std::string lastChange_;
    le::Entity player_;
    le::PerspectiveCamera camera_;
    le::Renderer3D::Context renderer_;
};

int RunCargoYard(int argc, char** argv) {
    bool tour = false;
    fs::path sequence;
    std::vector<char*> common{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const std::string_view option(argv[i]);
        if (option == "--tour")
            tour = true;
        else if (option == "--sequence" && i + 1 < argc) {
            const std::string_view path(argv[++i]);
            sequence =
                fs::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
            if (sequence.empty())
                throw std::runtime_error("시연 이미지 폴더를 지정해 주세요.");
            tour = true;
        } else
            common.push_back(argv[i]);
    }
    auto options = LuxSamples::ParseOptions(static_cast<int>(common.size()), common.data());
    if (options.help) {
        std::cout << CargoYard::Help
                  << "\n--tour: 자동 시연   --sequence 폴더: 시연 영상용 프레임 저장"
                     "\n--smoke-test   --frames N   --capture 파일.ppm\n";
        return 0;
    }
    if (tour && (options.frames || !options.capture.empty()))
        throw std::runtime_error(
            "자동 시연에서는 프레임 제한이나 단일 캡처를 함께 쓸 수 없습니다.");
    if (!sequence.empty() && (!fs::create_directories(sequence) && !fs::is_empty(sequence)))
        throw std::runtime_error("시연 프레임은 비어 있는 폴더에 저장해 주세요.");
    CargoYard app(std::move(options), tour, std::move(sequence));
    if (!app.Initialize())
        return 1;
    const auto result = app.Run();
    return result || (tour && !app.TourCompleted()) ? 1 : 0;
}
} // namespace

LUX_ENGINE_MAIN(RunCargoYard)
