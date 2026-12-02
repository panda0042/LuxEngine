// 미니 해랑이 해병대 훈련소 — LuxEngine 샘플 게임
// 입소식 → 유격 장애물 → IBS 상륙 → K2 사격 → 수류탄·연막탄 → 수료식
#include "BootCampGame.hpp"
#include "Hud.hpp"
#include "Props.hpp"
#include "World.hpp"

#include <Common/SampleApplication.hpp>
#include <LuxEngine/Application.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Audio/AudioEngine.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace LuxEngine;
using namespace BootCamp;
namespace fs = std::filesystem;

constexpr double Pi = std::numbers::pi;
constexpr double Patch = 64, HalfPatch = Patch / 2;
constexpr double ModelHeight = 1.35; // 미니 해랑이 키(m)
constexpr Vec3 Up{0, 1, 0};

double Approach(double current, double goal, double rate, double dt) {
    return current + (goal - current) * (1 - std::exp(-rate * dt));
}

Vec3 Approach(Vec3 current, Vec3 goal, double rate, double dt) {
    return current + (goal - current) * (1 - std::exp(-rate * dt));
}

Vec3 Lerp(Vec3 a, Vec3 b, double t) {
    return a + (b - a) * t;
}

double Length(Vec3 v) {
    return std::sqrt(v.Dot(v));
}

Vec3 Forward(double yaw) {
    return {std::sin(yaw), 0, -std::cos(yaw)};
}

double Hash(double x) {
    const double s = std::sin(x * 12.9898) * 43758.5453;
    return s - std::floor(s);
}

Mat4 Basis(Vec3 origin, Vec3 x, Vec3 y, Vec3 z) {
    Mat4 m = Mat4::Identity();
    m.elements[0] = x.x, m.elements[1] = x.y, m.elements[2] = x.z;
    m.elements[4] = y.x, m.elements[5] = y.y, m.elements[6] = y.z;
    m.elements[8] = z.x, m.elements[9] = z.y, m.elements[10] = z.z;
    m.elements[12] = origin.x, m.elements[13] = origin.y, m.elements[14] = origin.z;
    return m;
}

// UnitCylinder(+Y 높이 1, 반지름 1)를 a→b 막대로
Mat4 Segment(Vec3 a, Vec3 b, double radius) {
    const Vec3 axis = b - a;
    const Vec3 dir = axis.Normalized();
    const Vec3 helper = std::abs(dir.y) < .95 ? Up : Vec3{1, 0, 0};
    const Vec3 x = helper.Cross(dir).Normalized();
    const Vec3 z = x.Cross(dir);
    return Basis(a, x * radius, axis, z * radius);
}

Material3D Solid(double roughness = .8, double metallic = 0) {
    Material3D m;
    m.alphaMode = MaterialAlphaMode::Opaque;
    m.doubleSided = false; // 닫힌 메시는 뒷면을 그리지 않는다
    m.roughness = float(roughness);
    m.metallic = float(metallic);
    return m;
}

Material3D Tinted(Vec4 color, double roughness = .6, double metallic = 0) {
    auto m = Solid(roughness, metallic);
    m.albedoColor = color;
    return m;
}

Material3D Textured(const fs::path& root, const std::string& set, Vec4 tint = {1, 1, 1, 1}) {
    Material3D m = Solid(1);
    m.albedoColor = tint;
    m.baseColorTexture = Utf8(root / "textures" / (set + "_albedo.jpg"));
    m.normalTexture = Utf8(root / "textures" / (set + "_normal.png"));
    m.roughnessTexture = Utf8(root / "textures" / (set + "_rough.png"));
    m.textureSampling.anisotropic = true;
    return m;
}

TerrainLayer3D Layer(const fs::path& root, const std::string& set) {
    return {Utf8(root / "textures" / (set + "_albedo.jpg")),
            Utf8(root / "textures" / (set + "_normal.png")),
            Utf8(root / "textures" / (set + "_rough.png"))};
}

// ============================================================== 캐릭터
enum class Anim {
    Idle,
    Walk,
    Attention,
    Salute,
    Run,
    March,
    Jump,
    Climb,
    Crawl,
    Prone,
    Balance,
    Paddle,
    Seat,
    Aim,
    Shoot,
    PortRun,
    Throw,
    Toss,
    Cover,
    Cheer,
    ParadeRest,
    Whistle,
    Count
};
constexpr std::array<const char*, size_t(Anim::Count)> AnimNames{
    "idle",  "walk",  "attention", "salute", "run",         "march",  "jump",  "climb",
    "crawl", "prone", "balance",   "paddle", "seat",        "aim",    "shoot", "port_run",
    "throw", "toss",  "cover",     "cheer",  "parade_rest", "whistle"};

class CharacterModel {
public:
    void Load(const fs::path& folder, const std::string& file) {
        folder_ = folder;
        path_ = Utf8(folder / file);
        std::string error;
        model_ = ModelAsset::LoadFbx(path_, error);
        if (!model_)
            throw std::runtime_error("해랑이 모델을 읽지 못했습니다: " + file + " " + error);
        for (size_t i = 0; i < AnimNames.size(); ++i) {
            const std::string name = AnimNames[i];
            const auto& clips = model_->animations;
            const auto found = std::ranges::find_if(clips, [&](const ModelAnimation& clip) {
                return clip.name == name || clip.name.ends_with("|" + name);
            });
            if (found == clips.end() || !(found->duration > 0))
                throw std::runtime_error(file + "에 애니메이션이 없습니다: " + name);
            clips_[i] = int32(found - clips.begin());
            durations_[i] = found->duration;
        }
        gripR_ = Node("GripR");
        gripL_ = Node("GripL");
        head_ = Node("Head");
        if (gripR_ < 0 || gripL_ < 0 || head_ < 0)
            throw std::runtime_error(file + ": GripR/GripL/Head 노드가 없습니다.");

        ModelPose rest;
        if (!model_->Evaluate(0, clips_[size_t(Anim::Attention)], rest, error))
            throw std::runtime_error("해랑이 기본 자세: " + error);
        double lowY = 1e9, highY = -1e9;
        Vec3 sum{};
        size_t count = 0;
        for (size_t i = 0; i < model_->submeshes.size(); ++i) {
            const auto& world = rest.nodeWorldTransforms.at(model_->submeshes[i].node);
            for (const auto& v : rest.submeshes[i]) {
                const auto p = world.TransformPoint(v.position);
                lowY = std::min(lowY, p.y), highY = std::max(highY, p.y);
                sum += p;
                ++count;
            }
        }
        if (!(highY - lowY > .01) || !count)
            throw std::runtime_error("해랑이 모델 크기를 알 수 없습니다.");
        foot_ = {sum.x / double(count), lowY, sum.z / double(count)};
        scale_ = ModelHeight / (highY - lowY);

        const auto texture = [&](int32 index) -> std::string {
            if (index < 0 || size_t(index) >= model_->textures.size())
                return {};
            const auto& t = model_->textures[size_t(index)];
            for (const auto& candidate : {t.relativePath, t.path, t.name}) {
                if (candidate.empty())
                    continue;
                auto name = FromUtf8(candidate).filename();
                if (const auto at = name.u8string().find_last_of(u8"\\"); at != std::u8string::npos)
                    name = fs::path(name.u8string().substr(at + 1));
                if (fs::is_regular_file(folder / name))
                    return Utf8(folder / name);
            }
            return {};
        };
        for (const auto& part : model_->submeshes) {
            Material3D m = Solid(.8);
            m.doubleSided = true; // 명찰·패치 같은 얇은 판이 있다
            if (part.material >= 0 && size_t(part.material) < model_->materials.size()) {
                const auto& src = model_->materials[size_t(part.material)];
                m.albedoColor = src.baseColor;
                m.roughness = std::clamp(src.roughness, .35f, 1.f);
                m.metallic = std::clamp(src.metallic, 0.f, 1.f);
                m.baseColorTexture = texture(src.baseColorTexture);
                m.normalTexture = texture(src.normalTexture);
                if (!m.normalTexture.empty())
                    m.normalScale = .6f;
                // 천은 무광, 렌즈·금테는 반짝
                if (src.name.find("렌즈") != std::string::npos)
                    m.roughness = .08f, m.metallic = .6f;
                if (src.name.find("금테") != std::string::npos ||
                    src.name.find("은색") != std::string::npos)
                    m.roughness = .22f, m.metallic = 1;
                if (src.name.find("물결무늬") != std::string::npos ||
                    src.name.find("능직") != std::string::npos)
                    m.roughness = .92f, m.metallic = 0;
            }
            materials_.push_back(m);
        }
    }

    int32 Node(std::string_view name) const {
        for (size_t n = 0; n < model_->nodes.size(); ++n) {
            const auto& node = model_->nodes[n].name;
            if (node == name || node.ends_with(":" + std::string(name)))
                return int32(n);
        }
        return -1;
    }

    // 같은 (클립, 프레임)은 한 번만 계산하고, 그 자세의 GPU 버퍼도 모든 해랑이가 함께 쓴다.
    struct Cached {
        Ref<ModelPose> pose;
        uint64 id = 0;
        uint64 used = 0;
    };

    const Cached& Sample(Anim anim, double time) {
        const auto key = std::pair{int(anim), int(std::lround(time * 30))};
        if (const auto found = cache_.find(key); found != cache_.end()) {
            found->second.used = ++clock_;
            return found->second;
        }
        if (cache_.size() >= capacity_) {
            auto oldest = cache_.begin();
            for (auto it = cache_.begin(); it != cache_.end(); ++it)
                if (it->second.used < oldest->second.used)
                    oldest = it;
            cache_.erase(oldest);
        }
        auto pose = CreateRef<ModelPose>();
        std::string error;
        if (!model_->Evaluate(key.second / 30., clips_[size_t(anim)], *pose, error))
            throw std::runtime_error("해랑이 애니메이션: " + error);
        ++evaluations_;
        return cache_.emplace(key, Cached{pose, (base_ << 32) + ++nextId_, ++clock_}).first->second;
    }

    void SetIdentity(uint64 base, size_t capacity) {
        base_ = base, capacity_ = capacity;
    }

    uint64 evaluations_ = 0;

    double Duration(Anim anim) const {
        return durations_[size_t(anim)];
    }

    int Report(std::ostream& out) const {
        int missing = 0;
        out << "model " << path_ << "\n  submeshes " << model_->submeshes.size() << ", clips "
            << model_->animations.size() << ", scale " << scale_ << '\n';
        for (size_t i = 0; i < AnimNames.size(); ++i)
            out << "  clip " << AnimNames[i] << " " << durations_[i] << "s\n";
        for (size_t i = 0; i < model_->submeshes.size(); ++i) {
            const auto& part = model_->submeshes[i];
            const auto& m = materials_[i];
            const bool wantsTexture =
                part.material >= 0 &&
                model_->materials[size_t(part.material)].baseColorTexture >= 0;
            const bool ok = !wantsTexture || !m.baseColorTexture.empty();
            missing += !ok;
            if (!ok || wantsTexture)
                out << (ok ? "  ok   " : "  MISS ") << part.name << " | "
                    << fs::path(FromUtf8(m.baseColorTexture)).filename().string() << '\n';
        }
        return missing;
    }

    const ModelAsset& Asset() const {
        return *model_;
    }

    std::string path_;
    std::vector<Material3D> materials_;
    Vec3 foot_;
    double scale_ = 1;
    int32 gripR_ = -1, gripL_ = -1, head_ = -1;

private:
    fs::path folder_;
    Ref<ModelAsset> model_;
    std::array<int32, size_t(Anim::Count)> clips_{};
    std::array<double, size_t(Anim::Count)> durations_{};
    std::map<std::pair<int, int>, Cached> cache_;
    uint64 base_ = 1, nextId_ = 0, clock_ = 0;
    size_t capacity_ = 64;
};

class Actor {
public:
    Actor(CharacterModel* model, uint64 id) : model_(model), id_(id) {}

    // 클립·시각으로 자세를 정한다. 클립이 바뀌면 .2초 동안 섞는다.
    void Play(Anim anim, double time, bool loop = true) {
        const double duration = model_->Duration(anim);
        const double t =
            loop ? std::fmod(std::max(0., time), duration) : std::clamp(time, 0., duration);
        const auto& cached = model_->Sample(anim, t);
        const auto& target = cached.pose;
        if (anim != anim_) {
            if (pose_) {
                from_ = pose_;
                fade_ = 0;
                step_ = -1;
            }
            anim_ = anim;
        }
        if (from_ && fade_ < 1) {
            // 섞기는 4단계로만: 프레임마다 새 자세를 만들지 않는다
            const int step = std::clamp(int(fade_ * 4) + 1, 1, 4);
            if (step != step_ || target != mixTarget_) {
                step_ = step;
                mixTarget_ = target;
                const double w = step / 4.;
                auto mixed = CreateRef<ModelPose>();
                std::string error;
                if (!model_->Asset().MixPoses(
                        {{from_.get(), 1 - w, 0, false, {}}, {target.get(), w, 0, false, {}}},
                        *mixed, error))
                    throw std::runtime_error("해랑이 자세 섞기: " + error);
                pose_ = mixed;
                instance_ = id_;
                ++revision_;
            }
        } else if (pose_ != target) {
            from_.reset();
            mixTarget_.reset();
            pose_ = target;
            instance_ = cached.id; // 공유 버퍼
        }
    }

    void Advance(double dt) {
        fade_ += dt / .2;
    }

    // 발 밑 위치, 바라보는 방향(yaw: Forward(yaw)), 몸 기울기(roll), 거울(왼쪽 노꾼)
    Mat4 Placement(Vec3 position, double yaw, double roll = 0, bool mirror = false,
                   double size = 1) const {
        const double s = model_->scale_ * size;
        return Mat4::Translate(position) * Mat4::RotateY(Pi - yaw) * Mat4::RotateZ(roll) *
               Mat4::Scale({mirror ? -s : s, s, s}) * Mat4::Translate(model_->foot_ * -1);
    }

    Vec3 Node(const Mat4& placement, int32 node) const {
        return placement.TransformPoint(
            pose_->nodeWorldTransforms.at(size_t(node)).TransformPoint({}));
    }

    Vec3 GripR(const Mat4& p) const {
        return Node(p, model_->gripR_);
    }

    Vec3 GripL(const Mat4& p) const {
        return Node(p, model_->gripL_);
    }

    Vec3 Head(const Mat4& p) const {
        return Node(p, model_->head_);
    }

    void Draw(Renderer3D::Context& renderer, const Mat4& placement) const {
        if (!pose_)
            return;
        const auto& asset = model_->Asset();
        for (size_t i = 0; i < asset.submeshes.size(); ++i) {
            const auto matrix = placement * pose_->nodeWorldTransforms.at(asset.submeshes[i].node);
            const uint64 revision = instance_ == id_ ? revision_ : 1;
            if (!renderer.DrawMeshAsset(model_->path_, matrix, model_->materials_[i], int32(i), -1,
                                        0, instance_, pose_.get(), revision, pose_))
                throw std::runtime_error("해랑이 그리기: " + renderer.GetLastAssetError());
        }
    }

    double Duration(Anim anim) const {
        return model_->Duration(anim);
    }

private:
    CharacterModel* model_;
    uint64 id_;
    Ref<ModelPose> pose_, from_, mixTarget_;
    Anim anim_ = Anim::Count;
    double fade_ = 1;
    int step_ = -1;
    uint64 revision_ = 0, instance_ = 0;
};

// ============================================================== 효과
enum class Sprite { SmokeWhite, SmokeBlack, Explosion, Muzzle, Dirt, Spark, Flare, Circle };

struct Particle {
    Vec3 position, velocity;
    double age = 0, life = 1, size0 = .2, size1 = .5, rotation = 0, spin = 0, drag = 0, gravity = 0,
           fadeIn = .05;
    Sprite sprite = Sprite::SmokeWhite;
    int frame = 0; // 같은 종류 안의 그림 번호
    bool flipbook = false;
    Vec4 color{1, 1, 1, 1};
};

struct Clod { // 폭발에 튀는 흙덩이
    Vec3 position, velocity;
    double age = 0, size = .05;
};

struct Options {
    bool smoke = false;
    fs::path capture, benchmark;
    std::string scene = "title";
};

// ============================================================== 앱
class BootCampApp final : public Application {
public:
    explicit BootCampApp(Options options)
        : Application({"미니 해랑이 해병대 훈련소 · LuxEngine",
                       options.capture.empty() ? 1600u : 1280u,
                       options.capture.empty() ? 900u : 720u}),
          options_(std::move(options)),
          game_(Automated() ? 1949 : uint32_t(std::random_device{}())) {}

    int Run() {
        const int result = Application::Run();
        return result == 0 && Automated() && !finished_ ? 1 : result;
    }

private:
    bool Automated() const {
        return options_.smoke || !options_.capture.empty() || Benchmarking();
    }

    bool Benchmarking() const {
        return !options_.benchmark.empty();
    }

    fs::path Assets(std::string_view sub = {}) const {
        return sub.empty() ? root_ : root_ / FromUtf8(sub);
    }

    // ------------------------------------------------------------ 초기화
    void OnInit() override {
        auto& gpu = GetGpuDevice();
        const char* base = SDL_GetBasePath();
        if (!base)
            throw std::runtime_error("실행 파일 위치를 찾지 못했습니다.");
        assets_ = FromUtf8(base) / "assets";
        root_ = assets_ / "haerang-bootcamp";
        hud_ = std::make_unique<Hud>(gpu, root_ / "font" / "HudFont.otf");
        renderer_.Init(&gpu);

        recruit_.Load(root_ / "haerang", "haerang_recruit.fbx");
        instructor_.Load(root_ / "haerang", "haerang_instructor.fbx");
        recruit_.SetIdentity(1, 72);
        instructor_.SetIdentity(2, 28);
        for (uint64 i = 0; i < 12; ++i)
            recruits_.emplace_back(&recruit_, 10 + i);
        drill_ = std::make_unique<Actor>(&instructor_, 99);
        props_.Load(&gpu, root_);

        const auto upload = [&](const MeshData& data, Mesh3D& mesh) {
            if (!data.Upload(gpu, mesh))
                throw std::runtime_error("메시 업로드 실패: " + gpu.GetLastError());
        };
        upload(Terrain(), terrain_);
        upload(ParadeGround(), parade_);
        upload(CourseTrack(), track_);
        upload(UnitQuad(), quad_);
        upload(UnitCylinder(14), cylinder_);
        upload(Sphere(14), sphere_);
        upload(Disc(32), disc_);
        upload(Ring(.82, 48), ring_);
        upload(LaneMarkers(), markers_);
        {
            MeshData walls, roof, glass, trim;
            const std::array<std::pair<Vec3, double>, 4> buildings{
                {{{-27, 0, -34}, 34}, {{27, 0, -34}, 34}, {{-42, 0, 6}, 26}, {{0, 0, -52}, 40}}};
            for (const auto& [c, length] : buildings) {
                auto w = Barracks(c, length, 10, 7.2, 2, roof, glass, trim);
                walls.Append(w);
            }
            upload(walls, walls_);
            upload(roof, roof_);
            upload(glass, glass_);
            upload(trim, trim_);
            MeshData sign;
            upload(GateFrame(sign), gate_);
            upload(sign, gateSign_);
        }
        flagKorea_ = Flag(0, 2.7, 1.8);
        flagMarine_ = flagKorea_;
        upload(flagKorea_, flagKoreaMesh_);
        upload(flagMarine_, flagMarineMesh_);
        BakeScenery(gpu);
        MakeCapillaryNormal(gpu);

        OceanSpectrumSettings spectrum;
        spectrum.resolution = 64;
        spectrum.patchLength = Patch;
        spectrum.windDirection = {-1, .2};
        spectrum.windSpeed = 8.5;
        spectrum.spectrumAmplitude = .0012;
        spectrum.choppiness = .9;
        spectrum.foamThreshold = .9;
        spectrum.seed = 21;
        if (!ocean_.Initialize(spectrum) || !water_.UploadOcean(&gpu, ocean_))
            throw std::runtime_error("FFT 바다를 만들지 못했습니다.");

        // 재질
        terrainMat_ = Textured(root_, "dirt_floor", {1, 1, 1, 1});
        terrainMat_.terrainLayer = Layer(root_, "coast_sand_04");
        paradeMat_ = Textured(root_, "sand_03");
        paradeMat_.terrainLayer = Layer(root_, "dirt_floor");
        trackMat_ = Textured(root_, "brown_mud_leaves_01");
        trackMat_.terrainLayer = Layer(root_, "aerial_mud_1");
        wallMat_ = Textured(root_, "concrete_layers", {.95f, .93f, .86f, 1});
        roofMat_ = Textured(root_, "rusty_metal_03", {.5f, .62f, .55f, 1});
        roofMat_.metallic = .5f;
        glassMat_ = Tinted({.1f, .12f, .14f, 1}, .06, .3);
        trimMat_ = Solid(.6);
        gateMat_ = Textured(root_, "cracked_concrete", {.95f, .95f, .93f, 1});
        signMat_ = Solid(.6);
        signMat_.doubleSided = true;
        signMat_.baseColorTexture = Utf8(root_ / "gen" / "gate_sign.png");
        signMat_.textureSampling.addressMode = TextureAddressMode::Clamp;
        flagKoreaMat_ = Solid(.85);
        flagKoreaMat_.doubleSided = true;
        flagKoreaMat_.baseColorTexture = Utf8(root_ / "gen" / "flag_korea.png");
        flagKoreaMat_.textureSampling.addressMode = TextureAddressMode::Clamp;
        flagMarineMat_ = flagKoreaMat_;
        flagMarineMat_.baseColorTexture = Utf8(root_ / "gen" / "flag_marine.png");
        bermMat_ = Textured(root_, "rocks_ground_02", {.85f, .8f, .72f, 1});
        for (const auto& [sprite, prefix, count] :
             std::array<std::tuple<Sprite, const char*, int>, 8>{
                 {{Sprite::SmokeWhite, "smoke_white", 4},
                  {Sprite::SmokeBlack, "smoke_black", 4},
                  {Sprite::Explosion, "explosion", 9},
                  {Sprite::Muzzle, "muzzle", 5},
                  {Sprite::Dirt, "dirt", 3},
                  {Sprite::Spark, "spark", 7},
                  {Sprite::Flare, "flare", 1},
                  {Sprite::Circle, "circle", 1}}}) {
            auto& list = sprites_[size_t(sprite)];
            for (int i = 0; i < count; ++i) {
                const auto path = root_ / "vfx" / std::format("{}_{}.png", prefix, i);
                if (!fs::is_regular_file(path))
                    throw std::runtime_error("이펙트 그림이 없습니다: " + Utf8(path));
                list.push_back(Utf8(path));
            }
        }

        settings_.showSkybox = true;
        settings_.sun = {{-.42, -.64, .64}, {1, .96, .9}, 3.2f};
        settings_.environmentPath = Utf8(root_ / "sky" / "kloofendal_48d_partly_cloudy_4k.hdr");
        settings_.environmentIntensity = 1;
        settings_.environmentColor = {.24, .28, .34};
        settings_.shadowRange = 55;
        settings_.shadowResolution = 2048;
        settings_.shadowNormalBias = .04f;
        settings_.waterReflection = {settings_.environmentPath, 0, 1, 256};
        settings_.fog = {}; // 볼류메트릭 안개는 끈다(비용 대비 효과가 작다)
        if (!ValidateRender3DSettings(settings_))
            throw std::runtime_error("렌더 설정이 올바르지 않습니다.");
        settings_.screenSpaceAntialiasing = true;

        const std::array<std::pair<const char*, LuxKey>, 17> keys{{{"action", LuxKey::Space},
                                                                   {"action", LuxKey::Enter},
                                                                   {"crouch", LuxKey::C},
                                                                   {"crouch", LuxKey::LeftCtrl},
                                                                   {"pin", LuxKey::E},
                                                                   {"forward", LuxKey::W},
                                                                   {"forward", LuxKey::Up},
                                                                   {"left", LuxKey::A},
                                                                   {"left", LuxKey::Left},
                                                                   {"right", LuxKey::D},
                                                                   {"right", LuxKey::Right},
                                                                   {"steady", LuxKey::LeftShift},
                                                                   {"aimup", LuxKey::Up},
                                                                   {"aimdown", LuxKey::Down},
                                                                   {"mute", LuxKey::M},
                                                                   {"quit", LuxKey::Escape},
                                                                   {"perf", LuxKey::F3}}};
        for (auto [action, key] : keys)
            Input::BindAction(action, key);
        Input::BindAction("action", LuxMouseButton::Left);
        Input::BindAction("steady", LuxMouseButton::Right);
        const std::array<LuxKey, 6> numbers{LuxKey::Num1, LuxKey::Num2, LuxKey::Num3,
                                            LuxKey::Num4, LuxKey::Num5, LuxKey::Num6};
        for (size_t i = 0; i < numbers.size(); ++i)
            Input::BindAction(std::format("stage{}", i + 1), numbers[i]);

        if (!Automated()) {
            audio_ = AudioEngine::Init();
            if (const char* pref = SDL_GetPrefPath("LuxEngine", "HaerangBootCamp")) {
                savePath_ = FromUtf8(pref) / "best.txt";
                SDL_free(const_cast<char*>(pref));
                std::ifstream in(savePath_);
                int best = 0;
                if (in >> best)
                    game_.SetBest(best);
            }
            Music("march.wav", .35f);
        }
        if (Automated())
            StartScene();
        if (Benchmarking())
            gpu.SetVSync(false);
        start_ = last_ = std::chrono::steady_clock::now();
        initialized_ = true;
        eye_ = {18, 9, 40};
        look_ = {0, 2, 0};
    }

    // 지형 위 소품을 한 메시로 굽는다
    void BakeScenery(GpuDevice& gpu) {
        std::vector<Mat4> grass, rocks, bags, tires, stakes;
        for (const auto& g : GrassClumps())
            grass.push_back(
                Mat4::Translate(g.position) * Mat4::RotateY(g.yaw) *
                Mat4::Scale({g.scale * 1.5, g.scale * (1.3 + .7 * Hash(g.yaw)), g.scale * 1.5}));
        props_.Bake(gpu, "grass_bermuda_01", grass);
        for (const auto& b : Boulders())
            rocks.push_back(Mat4::Translate(b.position) * Mat4::RotateY(b.yaw) *
                            Mat4::Scale({b.scale, b.scale * .8, b.scale}));
        props_.Bake(gpu, "boulder_01", rocks);
        // 사선 모래주머니 벽: 레인마다 두 단
        const auto bag = [&](Vec3 at, double yaw) {
            bags.push_back(Mat4::Translate({at.x, TerrainHeight(at.x, at.z) + at.y, at.z}) *
                           Mat4::RotateY(yaw));
        };
        const auto& r = Layout::RangeLine;
        for (int lane = -3; lane <= 3; ++lane)
            for (int row = 0; row < 3; ++row)
                for (int k = 0; k < 4; ++k) {
                    const double x = r.x + lane * 4.2 - .9 + k * .58 + (row % 2) * .29;
                    bag({x, row * .13, r.z - .9}, .04 * std::sin(k * 7.1 + lane + row));
                }
        // 투척호 앞 흉벽 + 구덩이 둘레
        const auto& t = Layout::ThrowLine;
        for (int row = 0; row < 4; ++row)
            for (int k = 0; k < 20; ++k)
                bag({t.x - 5.6 + k * .58 + (row % 2) * .29, row * .13, t.z - 1.35},
                    .03 * std::sin(k * 3.3 + row));
        const Vec3 pit = PitWorld();
        for (int k = 0; k < 26; ++k) {
            const double a = 2 * Pi * k / 26;
            bag({pit.x + std::cos(a) * 3.3, 0, pit.z + std::sin(a) * 3.3}, -a + Pi / 2);
        }
        props_.Bake(gpu, "sandbag", bags);
        // 유격장 타이어 줄
        for (int lane = 0; lane < 4; ++lane)
            for (const double row : {15.5, 18.5, 21.5})
                for (const double dx : {-.75, 0., .75}) {
                    const Vec3 p = CoursePoint(row, lane);
                    tires.push_back(
                        Mat4::Translate({p.x + dx, TerrainHeight(p.x, p.z) + .02, p.z}) *
                        Mat4::RotateY(row + dx) * Mat4::Scale({.9, .9, .9}));
                }
        props_.Bake(gpu, "tire", tires);
    }

    Vec3 PitWorld() const {
        const auto& t = Layout::ThrowLine;
        return {t.x, TerrainHeight(t.x, t.z - Throwing::PitDistance), t.z - Throwing::PitDistance};
    }

    void MakeCapillaryNormal(GpuDevice& gpu) {
        constexpr uint32 Size = 128;
        constexpr std::array waves{Vec3{6, 17, .018}, Vec3{13, -11, .023}, Vec3{21, 8, .014},
                                   Vec3{-24, 16, .009}};
        std::vector<uint8> pixels(Size * Size * 4);
        const auto encode = [](double v) { return uint8(std::lround(127.5 * (v + 1))); };
        for (uint32 y = 0; y < Size; ++y)
            for (uint32 x = 0; x < Size; ++x) {
                Vec3 n{0, 0, 1};
                for (const auto& w : waves) {
                    const double phase = 2 * Pi * (w.x * x + w.y * y) / Size + w.z * 47;
                    n.x += w.z * w.x * std::cos(phase);
                    n.y += w.z * w.y * std::cos(phase);
                }
                n = n.Normalized();
                const size_t i = (y * Size + x) * 4;
                pixels[i] = encode(n.x), pixels[i + 1] = encode(n.y), pixels[i + 2] = encode(n.z);
                pixels[i + 3] = 255;
            }
        if (!capillary_.Initialize(&gpu, Size, Size, pixels.data(), TextureFilter::Linear,
                                   TextureColorSpace::Linear,
                                   {true, TextureAddressMode::Repeat, true, true}))
            throw std::runtime_error("물결 노멀 텍스처를 만들지 못했습니다.");
    }

    // ------------------------------------------------------------ 소리
    void Sound(std::string_view file, float volume) {
        if (!audio_ || muted_)
            return;
        AudioEngine::PlaySound(Utf8(root_ / "sfx" / FromUtf8(file)), volume);
    }

    void Music(std::string_view file, float volume) {
        if (!audio_ || music_ == file)
            return;
        music_ = std::string(file);
        AudioEngine::PlayMusic(Utf8(root_ / "sfx" / FromUtf8(file)), true, muted_ ? 0.f : volume);
    }

    void PlayCues() {
        int step = int(time_ * 7) % 3;
        for (const auto cue : game_.TakeCues()) {
            switch (cue) {
            case Cue::Whistle:
                Sound("whistle.wav", .6f);
                break;
            case Cue::Command:
                Sound("command.wav", .55f);
                break;
            case Cue::Good:
                Sound("good.wav", .5f);
                break;
            case Cue::Bad:
                Sound("bad.wav", .45f);
                break;
            case Cue::Step:
                Sound(std::format("step_dirt_{}.wav", step++ % 3), .35f);
                break;
            case Cue::Jump:
                Sound("whoosh.wav", .35f);
                break;
            case Cue::Land:
                Sound(std::format("step_dirt_{}.wav", step++ % 3), .55f);
                Dust(PlayerFeet(), .5);
                break;
            case Cue::Climb:
                Sound(std::format("hit_wood_{}.wav", step++ % 3), .4f);
                break;
            case Cue::Thud:
                Sound("thud.wav", .7f);
                shake_ = std::max(shake_, .25);
                Dust(PlayerFeet(), .8);
                break;
            case Cue::Crawl:
                Sound("crawl.wav", .4f);
                Mud(PlayerFeet());
                break;
            case Cue::Wobble:
                Sound("creak.wav", .35f);
                break;
            case Cue::Fall:
                Sound("thud.wav", .7f);
                shake_ = .4;
                break;
            case Cue::RopeGrab:
                Sound("rope.wav", .45f);
                break;
            case Cue::Bell:
                Sound("bell.wav", .55f);
                break;
            case Cue::Beat:
                Sound("drum.wav", .45f);
                break;
            case Cue::Stroke:
                Sound("stroke.wav", .45f);
                strokeSplash_ = true;
                break;
            case Cue::Perfect:
                Sound("perfect.wav", .4f);
                break;
            case Cue::Wave:
                Sound("wave.wav", .55f);
                break;
            case Cue::Broach:
                Sound("broach.wav", .75f);
                shake_ = .5;
                broachSplash_ = true;
                break;
            case Cue::Beach:
                Sound("surf.wav", .5f);
                Sound("cheer.wav", .55f);
                break;
            case Cue::Shot:
                Shot();
                break;
            case Cue::Hit:
                Sound(std::format("hit_soft_{}.wav", step++ % 3), .5f);
                break;
            case Cue::Bullseye:
                Sound("ding.wav", .45f);
                break;
            case Cue::Miss: {
                const Vec3 p = RangeWorld(game_.GetRange().LastImpact());
                Dust(p, .9);
                break;
            }
            case Cue::TargetUp:
                Sound("target_up.wav", .45f);
                break;
            case Cue::Pin:
                Sound("pin.wav", .55f);
                break;
            case Cue::Spoon:
                Sound("spoon.wav", .45f);
                break;
            case Cue::Throw:
                Sound("whoosh.wav", .5f);
                break;
            case Cue::Bounce:
                Sound("thud.wav", .25f);
                break;
            case Cue::Explosion:
                Explosion(ThrowWorld(game_.GetThrowing().BlastAt()));
                break;
            case Cue::Smoke:
                Sound("smoke.wav", .45f);
                break;
            case Cue::Cover:
                Sound("cover.wav", .55f);
                break;
            case Cue::Cheer:
                Sound(game_.GetStage() == Stage::Entry ? "shout.wav" : "cheer.wav", .6f);
                break;
            case Cue::Fanfare:
                Sound("fanfare.wav", .5f);
                break;
            case Cue::Click:
                Sound("ui_click.wav", .5f);
                break;
            }
        }
    }

    // ------------------------------------------------------------ 입력
    Controls ReadControls(double step) {
        Controls c;
        if (Input::WasActionPressed("quit"))
            Close();
        if (Input::WasActionPressed("perf"))
            showPerf_ = !showPerf_;
        if (Input::WasActionPressed("mute")) {
            muted_ = !muted_;
            if (audio_)
                muted_ ? AudioEngine::StopMusic() : (music_.clear(), void());
        }
        if (game_.GetStage() == Stage::Title)
            for (int i = 0; i < 6; ++i)
                if (Input::WasActionPressed(std::format("stage{}", i + 1))) {
                    constexpr std::array stages{Stage::Entry, Stage::Course,  Stage::Boat,
                                                Stage::Range, Stage::Grenade, Stage::Graduation};
                    game_.Begin(stages[size_t(i)]);
                }
        c.action = Input::WasActionPressed("action");
        c.actionDown = Input::IsActionDown("action");
        c.actionUp = Input::WasActionReleased("action");
        c.crouch = Input::WasActionPressed("crouch");
        c.pin = Input::WasActionPressed("pin");
        c.forward = Input::IsActionDown("forward");
        c.left = Input::WasActionPressed("left");
        c.right = Input::WasActionPressed("right");
        c.steer = double(Input::IsActionDown("right")) - double(Input::IsActionDown("left"));
        c.steady = Input::IsActionDown("steady");
        const auto [mx, my] = Input::ConsumeMouseDelta();
        if (game_.GetStage() == Stage::Range && !game_.Intermission()) {
            const double sense = sightZoom_ > .5 ? .00028 : .0006;
            c.lookX = mx * sense + c.steer * .25 * step;
            c.lookY = -my * sense + (double(Input::IsActionDown("aimup")) -
                                     double(Input::IsActionDown("aimdown"))) *
                                        .12 * step;
            c.steer = 0;
            c.forward = false;
        } else if (game_.GetStage() == Stage::Grenade) {
            c.lookX = mx * .0012;
        }
        return c;
    }

    // ------------------------------------------------------------ 자동 캡처
    void StartScene() {
        const auto& s = options_.scene;
        if (s == "entry")
            game_.Begin(Stage::Entry);
        else if (s == "course" || s == "wire" || s == "beam" || s == "rope")
            game_.Begin(Stage::Course);
        else if (s == "boat")
            game_.Begin(Stage::Boat);
        else if (s == "range" || s == "range-shot")
            game_.Begin(Stage::Range);
        else if (s == "grenade" || s == "smoke")
            game_.Begin(Stage::Grenade);
        else if (s == "graduation")
            game_.Begin(Stage::Graduation);
    }

    bool SceneReached() const {
        const auto& s = options_.scene;
        const auto stage = game_.GetStage();
        const double t = game_.StageTime();
        if (s == "title")
            return stage == Stage::Title && time_ > 2.5;
        if (s == "entry")
            return stage == Stage::Entry && game_.Entry().Index() >= 2 && game_.Entry().Waiting();
        if (s == "course")
            return game_.Player().S() > 16 && game_.Player().GetMode() == Runner::Mode::Air;
        if (s == "wire")
            return game_.Player().GetMode() == Runner::Mode::Crawl && game_.Player().S() > 54;
        if (s == "beam")
            return game_.Player().GetMode() == Runner::Mode::Beam && game_.Player().S() > 78;
        if (s == "rope")
            return game_.Player().GetMode() == Runner::Mode::Rope &&
                   game_.Player().RopeHeight() > 2;
        if (s == "boat")
            return stage == Stage::Boat && t > 14;
        if (s == "range")
            return stage == Stage::Range && game_.GetRange().ActiveTarget() >= 2 &&
                   game_.GetRange().SinceShot() > .4 && !game_.Intermission();
        if (s == "range-shot")
            return stage == Stage::Range && game_.GetRange().Hits() >= 3 &&
                   game_.GetRange().SinceShot() > .03 && game_.GetRange().SinceShot() < .07;
        if (s == "grenade")
            return stage == Stage::Grenade &&
                   game_.GetThrowing().GetPhase() == Throwing::Phase::Blast &&
                   game_.GetThrowing().PhaseTime() > .25;
        if (s == "smoke")
            return stage == Stage::Grenade &&
                   game_.GetThrowing().GetPhase() == Throwing::Phase::Smoke &&
                   game_.GetThrowing().PhaseTime() > 3.5;
        if (s == "graduation")
            return stage == Stage::Graduation && t > 4.5;
        return false;
    }

    // ------------------------------------------------------------ 프레임
    // ------------------------------------------------------------ 성능 측정
    struct Perf {
        // 0 로직 1 바다·깃발 2 동작 3 효과·카메라 4 장면 제출 5 HUD
        std::array<double, 6> ms{};
        double frame = 16, fps = 60;
        uint32 draws = 0;
        size_t hudDraws = 0;
        uint64 evaluations = 0;
    };

    struct BenchStage {
        Stage stage;
        std::vector<double> frames;
        std::array<double, 6> ms{};
        double draws = 0;
        uint64 evaluations = 0;
        int samples = 0;
    };

    using Clock = std::chrono::steady_clock;

    static double Ms(Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    }

    void BenchmarkStep(double frameMs) {
        constexpr double StageSeconds = 9, Warmup = 1.5;
        constexpr std::array order{Stage::Title, Stage::Entry,   Stage::Course,    Stage::Boat,
                                   Stage::Range, Stage::Grenade, Stage::Graduation};
        if (bench_.empty() || benchClock_ >= StageSeconds) {
            if (bench_.size() == order.size()) {
                WriteBenchmark();
                finished_ = true;
                Close();
                return;
            }
            bench_.push_back({order[bench_.size()], {}, {}, 0, recruit_.evaluations_, 0});
            game_.Begin(bench_.back().stage);
            benchClock_ = 0;
            return;
        }
        benchClock_ += frameMs / 1000;
        if (benchClock_ < Warmup)
            return;
        auto& b = bench_.back();
        b.frames.push_back(frameMs);
        for (size_t i = 0; i < b.ms.size(); ++i)
            b.ms[i] += perf_.ms[i];
        b.draws += perf_.draws;
        ++b.samples;
    }

    void WriteBenchmark() {
        std::ofstream out(options_.benchmark, std::ios::trunc);
        out << "HaerangBootCamp benchmark " << width_ << "x" << height_ << " (vsync off)\n";
        out << "stage            fps    avg_ms  p99_ms | logic  ocean  anim  fx  submit  hud | "
               "draws  pose_eval/s\n";
        for (auto& b : bench_) {
            if (b.frames.empty())
                continue;
            auto sorted = b.frames;
            std::ranges::sort(sorted);
            double sum = 0;
            for (const double f : sorted)
                sum += f;
            const double avg = sum / sorted.size();
            const double p99 = sorted[std::min(sorted.size() - 1, size_t(sorted.size() * .99))];
            const double n = std::max(1, b.samples);
            const uint64 evals =
                (&b == &bench_.back() ? recruit_.evaluations_ : (&b + 1)->evaluations) -
                b.evaluations;
            out << std::format("{:<14} {:6.1f} {:8.2f} {:7.2f} | {:5.2f} {:6.2f} {:5.2f} {:4.2f} "
                               "{:7.2f} {:4.2f} | {:5.0f} {:8.1f}\n",
                               std::string(StageName(b.stage)), 1000 / avg, avg, p99, b.ms[0] / n,
                               b.ms[1] / n, b.ms[2] / n, b.ms[3] / n, b.ms[4] / n, b.ms[5] / n,
                               b.draws / n, evals / 7.5);
        }
        std::cout << "HaerangBootCamp benchmark -> " << Utf8(options_.benchmark) << '\n';
    }

    // ------------------------------------------------------------ 프레임
    void OnRender(float) override {
        auto& gpu = GetGpuDevice();
        const auto now = Clock::now();
        const double frameMs = Ms(last_, now);
        double dt = std::clamp(frameMs / 1000, 0., .1);
        last_ = now;
        if (Automated() && !Benchmarking())
            dt = 1. / 30;
        dt_ = dt;
        time_ += dt;
        ++frames_;
        perf_.frame = Approach(perf_.frame, frameMs, 4, dt);
        perf_.fps = 1000 / std::max(.1, perf_.frame);
        if (Automated() && !Benchmarking() && now - start_ > std::chrono::seconds(300))
            throw std::runtime_error("자동 실행 시간 초과: " + options_.scene);

        auto t0 = Clock::now();
        if (Benchmarking())
            BenchmarkStep(frameMs);
        if (Automated())
            Tick(game_.Autopilot(dt), dt);
        const bool rangeView = game_.GetStage() == Stage::Range && !game_.Intermission();
        if (rangeView != relative_) {
            relative_ = rangeView;
            GetWindow().SetRelativeMouseMode(rangeView && !Automated());
        }
        auto t1 = Clock::now();

        // 바다는 보일 때만 계산한다. CPU 쪽 표본(보트 흔들림)은 보트 단계에서만
        const auto stage = game_.GetStage();
        waterVisible_ = stage == Stage::Boat || stage == Stage::Title || eye_.x > 55;
        if (stage == Stage::Boat && !ocean_.Update(time_))
            throw std::runtime_error("바다 물결 계산 실패");
        if (waterVisible_ && !water_.UpdateOcean(float(time_)))
            throw std::runtime_error("FFT 바다 GPU 계산 실패: " + gpu.GetLastError());
        const bool flags =
            stage == Stage::Title || stage == Stage::Entry || stage == Stage::Graduation;
        if (flags && frames_ % 3 == 0) {
            flagKorea_ = Flag(time_, 2.7, 1.8);
            flagMarine_ = Flag(time_ + 1.3, 2.7, 1.8);
            flagKoreaMesh_.UpdateVertices(flagKorea_.vertices);
            flagMarineMesh_.UpdateVertices(flagMarine_.vertices);
        }
        auto t2 = Clock::now();

        UpdateBoatWorld(dt);
        AnimateActors(dt);
        auto t3 = Clock::now();
        UpdateEffects(dt);
        UpdateCamera(dt);
        auto t4 = Clock::now();

        uint32 width = 0, height = 0;
        GetWindow().GetFramebufferSize(width, height);
        width_ = std::max(1u, width), height_ = std::max(1u, height);
        const double fov = rangeView ? Lerp(Vec3{55, 0, 0}, Vec3{22, 0, 0}, sightZoom_).x : fov_;
        PerspectiveCamera camera(ToRadians(fov), double(width_) / height_, rangeView ? .03 : .08,
                                 1400);
        Vec3 shake{};
        if (shake_ > 0)
            shake = Vec3{std::sin(time_ * 61), std::sin(time_ * 47 + 1), std::sin(time_ * 53 + 2)} *
                    (shake_ * .12);
        camera.SetPosition(eye_ + shake);
        camera.SetTarget(look_ + shake);
        if (!gpu.Clear(.62f, .7f, .8f, 1))
            throw std::runtime_error("화면을 지우지 못했습니다: " + gpu.GetLastError());

        std::vector<PointLight> lights;
        for (const auto& l : flashes_)
            lights.push_back(l.light);
        renderer_.BeginScene(camera, settings_, 1.f, lights);
        DrawWorld();
        DrawStageProps();
        DrawActors();
        if (waterVisible_)
            DrawWater();
        DrawEffects(camera);
        if (rangeView && sightZoom_ > .02)
            DrawSightRifle();
        renderer_.EndScene();
        perf_.draws = renderer_.GetStats().drawCalls;
        auto t5 = Clock::now();
        DrawHud();
        auto t6 = Clock::now();
        const std::array<double, 6> ms{Ms(t0, t1), Ms(t1, t2), Ms(t2, t3),
                                       Ms(t3, t4), Ms(t4, t5), Ms(t5, t6)};
        for (size_t i = 0; i < ms.size(); ++i)
            perf_.ms[i] = Benchmarking() ? ms[i] : Approach(perf_.ms[i], ms[i], 4, dt);
        perf_.hudDraws = hud_->DrawCalls();

        if (!options_.capture.empty() && !captureRequested_ && SceneReached()) {
            ++sceneFrames_;
            if (sceneFrames_ > (options_.scene == "range-shot" ? 0u : 6u) &&
                renderer_.IsEnvironmentReady()) {
                if (!gpu.RequestFrameCapture())
                    throw std::runtime_error("화면 캡처 요청 실패");
                captureRequested_ = true;
            }
        }
    }

    void OnFramePresented() override {
        if (!Automated())
            return;
        if (!renderer_.GetLastAssetError().empty())
            throw std::runtime_error("에셋 오류: " + renderer_.GetLastAssetError());
        if (captureRequested_ && ++afterCapture_ >= 1) {
            LuxSamples::WritePpmCapture(GetGpuDevice(), options_.capture);
            std::cout << "HaerangBootCamp capture " << options_.scene << " -> "
                      << Utf8(options_.capture) << " | " << StageName(game_.GetStage()) << '\n';
            finished_ = true;
            Close();
        } else if (options_.smoke && frames_ > 120 && renderer_.IsEnvironmentReady()) {
            std::cout << "HaerangBootCamp smoke ok | " << StageName(game_.GetStage()) << '\n';
            finished_ = true;
            Close();
        }
    }

    // 고정 업데이트: 키 입력은 여기서 읽어야 한다(엔진이 매 고정 단계 뒤 '눌림'을 지운다)
    void OnUpdate(double step) override {
        if (Automated() || !initialized_)
            return;
        Tick(ReadControls(step), step);
    }

    void Tick(const Controls& controls, double dt) {
        game_.Step(controls, dt);
        if (game_.GetStage() != lastStage_) {
            lastStage_ = game_.GetStage();
            OnStageChanged();
        }
        PlayCues();
        if (game_.Intermission() && game_.IntermissionTime() < dt * 1.5)
            Save();
    }

    void OnStageChanged() {
        particles_.clear();
        clods_.clear();
        smokeEmit_ = 0;
        boatLateral_ = 0;
        const auto stage = game_.GetStage();
        Music(stage == Stage::Title || stage == Stage::Graduation || stage == Stage::Entry
                  ? "march.wav"
                  : "ambience.wav",
              stage == Stage::Title || stage == Stage::Graduation ? .35f : .5f);
        cut_ = true; // 카메라를 새 자리로 바로 옮긴다
    }

    void Save() {
        if (savePath_.empty())
            return;
        std::ofstream out(savePath_, std::ios::trunc);
        out << game_.Best();
    }

    // ------------------------------------------------------------ 바다·보트
    double SurfaceHeight(Vec3 p) const {
        const auto wrap = [](double v) {
            return std::fmod(std::fmod(v + HalfPatch, Patch) + Patch, Patch);
        };
        const auto sample = ocean_.SampleAtSurface({wrap(p.x), wrap(p.z)});
        return sample ? sample->displacement.y : 0;
    }

    void UpdateBoatWorld(double dt) {
        const auto& boat = game_.GetBoat();
        if (game_.GetStage() != Stage::Boat)
            return;
        boatLateral_ += boat.Speed() * std::sin(boat.Heading()) * dt;
        boatLateral_ = std::clamp(boatLateral_, -30., 30.);
    }

    // 보트 중심(물 위)과 방향
    Mat4 BoatMatrix() const {
        const auto& boat = game_.GetBoat();
        const double x = Layout::Shore - 1.5 + boat.Distance();
        const double z = Layout::BoatLane + boatLateral_;
        const double ground = TerrainHeight(x, z);
        const double sea = SurfaceHeight({x, 0, z});
        const double y = std::max(sea - .05, ground + .02);
        const double pitch =
            (SurfaceHeight({x - 1.6, 0, z}) - SurfaceHeight({x + 1.6, 0, z})) * .25;
        const double yaw = -Pi / 2 + boat.Heading();
        return Mat4::Translate({x, y, z}) * Mat4::RotateY(Pi - yaw) * Mat4::RotateX(pitch) *
               Mat4::RotateZ(boat.Roll() * .35) * Mat4::Scale({.85, .85, .85});
    }

    // ------------------------------------------------------------ 좌표 변환
    Vec3 RangeWorld(Vec3 local) const {
        const auto& r = Layout::RangeLine;
        return {r.x + local.x, TerrainHeight(r.x, r.z) + local.y, r.z + local.z};
    }

    Vec3 ThrowWorld(Vec3 local) const {
        const auto& t = Layout::ThrowLine;
        const double x = t.x + local.x, z = t.z + local.z;
        // 참호 앞은 지면 높이 기준(규칙의 y=0이 땅)
        const double ground = local.z < -1.6 ? TerrainHeight(x, z) : 0;
        return {x, ground + local.y, z};
    }

    Vec3 PlayerFeet() const {
        return playerFeet_;
    }

    // ------------------------------------------------------------ 동작
    void AnimateActors(double dt) {
        for (auto& a : recruits_)
            a.Advance(dt);
        drill_->Advance(dt);
        const auto stage = game_.GetStage();
        const double t = time_;
        held_.clear();
        placements_.clear();
        const auto place = [&](size_t index, Anim anim, double clipTime, Vec3 at, double yaw,
                               double roll = 0, bool loop = true, bool mirror = false) {
            auto& a = recruits_[index];
            a.Play(anim, clipTime, loop);
            placements_.push_back({index, a.Placement(at, yaw, roll, mirror)});
            return placements_.back().second;
        };
        // 교관: 단상 위(기본)
        auto instructorAt = Vec3{Layout::Podium.x, 1.21, Layout::Podium.z - .2};
        double instructorYaw = Pi;
        Anim instructorAnim = Anim::ParadeRest;
        double instructorTime = t;
        bool instructorLoop = true;
        showInstructor_ = true;

        switch (stage) {
        case Stage::Title:
        case Stage::Entry:
        case Stage::Graduation: {
            const auto& entry = game_.Entry();
            int posture = stage == Stage::Entry ? entry.Posture() : 1;
            if (stage == Stage::Graduation)
                posture = game_.StageTime() < 3.5 ? 2 : 3;
            const Anim anim = posture == 0   ? Anim::ParadeRest
                              : posture == 1 ? Anim::Attention
                              : posture == 2 ? Anim::Salute
                                             : Anim::Cheer;
            const double since = stage == Stage::Entry ? entry.SinceCall() : game_.StageTime();
            for (size_t i = 0; i < 10; ++i) {
                const int row = int(i / 5), col = int(i % 5);
                const Vec3 at =
                    Layout::Formation + Vec3{(col - 2) * 1.55, 0, row * 1.9 - (i == 2 ? .6 : 0)};
                // 대열은 구령에 맞춰 함께 움직인다(동기는 한 박자 늦은 두 무리)
                const double delay = i == 2 ? 0 : (i % 2 ? .1 : .2);
                const double clip = anim == Anim::Salute && stage == Stage::Graduation
                                        ? game_.StageTime() - delay
                                    : anim == Anim::Cheer  ? t + (i % 2) * .25
                                    : anim == Anim::Salute ? since - delay
                                                           : t;
                const auto m = place(i, anim, clip, at, 0, 0, anim != Anim::Salute);
                if (i == 2)
                    playerFeet_ = at;
                (void)m;
            }
            if (stage == Stage::Entry && !entry.Waiting() && entry.SinceCall() < 1.2) {
                instructorAnim = Anim::Whistle;
                instructorTime = entry.SinceCall();
                instructorLoop = false;
            }
            if (stage == Stage::Graduation && game_.StageTime() < 3.5) {
                instructorAnim = Anim::Salute;
                instructorTime = game_.StageTime();
                instructorLoop = false;
            }
            break;
        }
        case Stage::Course: {
            const auto draw = [&](size_t index, const Runner& r, int lane) {
                Vec3 at = CoursePoint(r.S(), lane);
                at.y = TerrainHeight(at.x, at.z) + r.Height();
                Anim anim = Anim::Run;
                double clip = r.Elapsed() * (r.Speed() / 6.2 * 1.05 + .2);
                bool loop = true;
                double roll = 0;
                switch (r.GetMode()) {
                case Runner::Mode::Run:
                    anim = r.Speed() < .3 ? Anim::Attention : Anim::Run;
                    break;
                case Runner::Mode::Air:
                    anim = Anim::Jump, clip = .28 + r.ModeTime() * .9, loop = false;
                    break;
                case Runner::Mode::Climb:
                    anim = Anim::Climb, clip = r.ModeTime() * 1.6;
                    break;
                case Runner::Mode::Crawl:
                    anim = Anim::Crawl, clip = r.S() * .9;
                    break;
                case Runner::Mode::Beam:
                    anim = Anim::Balance, clip = r.S() * 1.1, roll = r.Lean();
                    break;
                case Runner::Mode::Fallen:
                    anim = Anim::Cover, roll = r.Lean() * .5;
                    break;
                case Runner::Mode::Rope:
                    anim = Anim::Climb, clip = r.RopeHeight() * 1.3;
                    at.z += .05;
                    break;
                case Runner::Mode::Stumble:
                    anim = Anim::Cover, clip = r.ModeTime(), loop = false;
                    break;
                case Runner::Mode::Done:
                    anim = index == 0 ? Anim::Cheer : Anim::Attention;
                    clip = r.ModeTime();
                    break;
                }
                place(index, anim, clip, at, 0, roll, loop);
                if (index == 0)
                    playerFeet_ = at;
            };
            draw(0, game_.Player(), 0);
            for (size_t i = 0; i < 3; ++i)
                draw(i + 1, game_.Rivals()[i], int(i + 1));
            // 교관: 출발선 옆에서 지켜본다
            const double s = std::clamp(game_.Player().S() - 6, 0., CourseLength);
            instructorAt = CoursePoint(s, 0) + Vec3{-5.5, 0, 0};
            instructorAt.y = TerrainHeight(instructorAt.x, instructorAt.z);
            instructorYaw = Pi / 2;
            instructorAnim = game_.Player().GetMode() == Runner::Mode::Stumble ? Anim::Whistle
                                                                               : Anim::ParadeRest;
            break;
        }
        case Stage::Boat: {
            const auto& boat = game_.GetBoat();
            const Mat4 bm = BoatMatrix();
            // 일곱 명: 오른쪽(-X) 셋 + 왼쪽(+X) 셋 + 키잡이(뒤). 해랑이는 오른쪽 맨 앞
            const std::array<Vec3, 7> seats{
                Vec3{-.62, .3, 1.2}, Vec3{-.62, .3, .15}, Vec3{-.62, .3, -.95}, Vec3{.62, .3, 1.2},
                Vec3{.62, .3, .15},  Vec3{.62, .3, -.95}, Vec3{0, .3, -1.75}};
            const double stroke = boat.Landed() ? 0 : boat.StrokePhase();
            for (size_t i = 0; i < seats.size(); ++i) {
                const Vec3 at = bm.TransformPoint(seats[i]);
                const Vec3 fwd = bm.TransformDirection({0, 0, 1}).Normalized();
                const double yaw = std::atan2(fwd.x, -fwd.z);
                const bool left = seats[i].x > 0;
                // 동기는 박자에 맞춰, 해랑이는 누른 순간부터 한 번 젓는다
                const double crew = std::fmod(boat.Elapsed() / Boat::Beat, 1.0) *
                                    recruits_[i].Duration(Anim::Paddle);
                double clip = i == 0 ? stroke * recruits_[0].Duration(Anim::Paddle) : crew;
                Anim anim = i == 6 ? Anim::Seat : Anim::Paddle;
                if (boat.Landed()) {
                    anim = i == 0 ? Anim::Cheer : Anim::Seat;
                    clip = boat.LandTime();
                }
                const auto m = place(i, anim, clip, at, yaw, 0, true, left);
                if (anim == Anim::Paddle)
                    held_.push_back({i, Held::Paddle, m});
                if (i == 0)
                    playerFeet_ = at;
            }
            showInstructor_ = false;
            break;
        }
        case Stage::Range: {
            const auto& range = game_.GetRange();
            const Vec3 base = RangeWorld({});
            const bool kick = range.SinceShot() < .12;
            const auto m = place(0, kick ? Anim::Shoot : Anim::Aim, kick ? range.SinceShot() : t,
                                 base + Vec3{0, 0, .35}, range.AimYaw(), 0, !kick);
            held_.push_back({0, Held::Rifle, m});
            playerFeet_ = base;
            // 옆 사로 동기들
            for (size_t i = 1; i < 5; ++i) {
                const double lane = i < 3 ? -double(i) : double(i - 2);
                const Vec3 at = base + Vec3{lane * 4.2, 0, .35};
                const double phase = std::fmod(t * (.55 + .1 * i) + i * .37, 1.0);
                const bool firing = phase < .08;
                const auto mm = place(i, firing ? Anim::Shoot : Anim::Aim, firing ? phase * 1.5 : t,
                                      at, .02 * std::sin(i * 3.1), 0, !firing);
                held_.push_back({i, Held::Rifle, mm});
            }
            instructorAt = base + Vec3{2.2, 0, 2.4};
            instructorYaw = -.4;
            instructorAnim = Anim::ParadeRest;
            break;
        }
        case Stage::Grenade: {
            const auto& th = game_.GetThrowing();
            const Vec3 base{Layout::ThrowLine.x, Layout::ThrowLine.y, Layout::ThrowLine.z};
            using P = Throwing::Phase;
            Anim anim = Anim::Attention;
            double clip = t;
            bool loop = true;
            const bool smoke = th.SmokeStage();
            switch (th.GetPhase()) {
            case P::Brief:
            case P::Pin:
            case P::SmokeBrief:
                anim = Anim::Attention;
                break;
            case P::Charge:
            case P::SmokeCharge:
                anim = smoke ? Anim::Toss : Anim::Throw;
                clip = std::min(.3, th.Power() * .3 + .05) * (smoke ? 1.2 : 2.2);
                loop = false;
                break;
            case P::Flight:
            case P::SmokeFlight:
                anim = smoke ? Anim::Toss : Anim::Throw;
                clip = (smoke ? .45 : .53) + th.SinceRelease();
                loop = false;
                if (!smoke && th.Covered())
                    anim = Anim::Cover, loop = true, clip = t;
                break;
            case P::Cover:
            case P::Blast:
                anim = th.Covered() ? Anim::Cover : Anim::Attention;
                break;
            default:
                anim = Anim::Attention;
                break;
            }
            const auto m = place(0, anim, clip, base, th.Aim(), 0, loop);
            if (!th.Released() || th.GetPhase() == P::Charge || th.GetPhase() == P::SmokeCharge ||
                th.GetPhase() == P::Pin || th.GetPhase() == P::SmokeBrief)
                held_.push_back({0, smoke ? Held::Smoke : Held::Grenade, m});
            playerFeet_ = base;
            instructorAt = base + Vec3{1.7, 0, .3};
            instructorYaw = -.25;
            instructorAnim = th.GetPhase() == P::Cover || th.GetPhase() == P::Blast
                                 ? (th.Covered() ? Anim::Cover : Anim::Whistle)
                                 : Anim::ParadeRest;
            break;
        }
        }
        if (showInstructor_) {
            drill_->Play(instructorAnim, instructorTime, instructorLoop);
            instructorPlacement_ = drill_->Placement(instructorAt, instructorYaw);
        }
    }

    // ------------------------------------------------------------ 카메라
    void UpdateCamera(double dt) {
        Vec3 eye = eye_, look = look_;
        double rate = 3;
        fov_ = 52;
        const auto stage = game_.GetStage();
        switch (stage) {
        case Stage::Title: {
            const double a = time_ * .05;
            eye = Vec3{std::sin(a) * 26, 8.5 + 1.5 * std::sin(time_ * .13), 22 + std::cos(a) * 10};
            look = Layout::Formation + Vec3{0, 1.2, -6};
            rate = 1.2;
            break;
        }
        case Stage::Entry: {
            const auto& e = game_.Entry();
            // 구령 직후엔 해랑이 얼굴 앞, 아니면 대열 옆에서 단상을 본다
            const bool close = !e.Waiting() || (e.Index() > 0 && e.SinceCall() < .0);
            const Vec3 p = playerFeet_;
            if (close || (e.Index() > 0 && e.Waiting() && game_.StageTime() > 0 &&
                          std::fmod(game_.StageTime(), 9) < 2)) {
                eye = p + Vec3{1.3, 1.25, -3.2};
                look = p + Vec3{0, .9, 0};
                fov_ = 42;
            } else {
                eye = p + Vec3{7.5, 3.2, 6.5};
                look = Layout::Podium + Vec3{0, 1.5, 6};
            }
            rate = 2.4;
            break;
        }
        case Stage::Course: {
            const auto& r = game_.Player();
            const Vec3 p = playerFeet_;
            const bool low = r.GetMode() == Runner::Mode::Crawl;
            const bool rope = r.GetMode() == Runner::Mode::Rope;
            eye = p + Vec3{2.6, low ? 1.4 : 2.3, low ? 3.4 : 5.4};
            look = p + Vec3{-.3, low ? .4 : 1.0, -6};
            if (rope) {
                eye = Vec3{p.x + 3.6, 2.4 + r.RopeHeight() * .5, p.z + 3.4};
                look = Vec3{p.x, 1.2 + r.RopeHeight(), p.z};
            }
            if (r.GetMode() == Runner::Mode::Beam || r.GetMode() == Runner::Mode::Fallen) {
                eye = p + Vec3{3.8, 1.6, 3.6};
                look = p + Vec3{0, .6, -2};
            }
            if (r.GetMode() == Runner::Mode::Done) {
                eye = p + Vec3{1.6, 1.4, -3.4};
                look = p + Vec3{0, .8, 0};
            }
            rate = 5;
            break;
        }
        case Stage::Boat: {
            const Mat4 bm = BoatMatrix();
            const Vec3 c = bm.TransformPoint({0, 0, 0});
            const Vec3 f = bm.TransformDirection({0, 0, 1}).Normalized();
            const Vec3 side{-f.z, 0, f.x};
            eye = c - f * 7.5 + side * 2.8 + Up * 3.6;
            look = c + f * 6 + Up * .6;
            if (game_.GetBoat().Landed()) {
                eye = c + f * 5 + side * 4 + Up * 2;
                look = c + Up * .6;
            }
            rate = 3.5;
            break;
        }
        case Stage::Range: {
            const auto& range = game_.GetRange();
            const Vec3 base = RangeWorld({});
            const bool intro = game_.StageTime() < 2.4 || game_.Intermission();
            sightZoom_ = Approach(sightZoom_, intro ? 0 : (range.Holding() ? 1 : .55), 8, dt);
            if (intro) {
                eye = base + Vec3{2.4, 1.7, 3.2};
                look = base + Vec3{-.4, 1.0, -12};
                rate = 3;
            } else {
                const double yaw = range.Yaw(), pitch = range.Pitch();
                const Vec3 dir{std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                               -std::cos(yaw) * std::cos(pitch)};
                eye = base + Vec3{0, Range::EyeHeight, 0};
                look = eye + dir * 10;
                eye_ = eye, look_ = look;
                return;
            }
            break;
        }
        case Stage::Grenade: {
            const auto& th = game_.GetThrowing();
            using P = Throwing::Phase;
            const Vec3 base{Layout::ThrowLine.x, Layout::ThrowLine.y, Layout::ThrowLine.z};
            const Vec3 aim = Forward(th.Aim());
            eye = base - aim * 3.4 + Vec3{1.3, 2.4, 0};
            look = base + aim * 10 + Up * .5;
            const auto phase = th.GetPhase();
            if (phase == P::Flight || phase == P::Cover || phase == P::SmokeFlight) {
                const Vec3 g = ThrowWorld(th.Position());
                look = Lerp(base + aim * 6, g, .7);
                eye = base - aim * 2.6 + Vec3{2.2, 2.6, 0};
            }
            if (phase == P::Blast) {
                const Vec3 g = ThrowWorld(th.BlastAt());
                look = g + Up * 2;
                eye = base + Vec3{3.5, 1.4, 1.5};
            }
            if (phase == P::Smoke || phase == P::Done) {
                const Vec3 g = ThrowWorld(th.SmokeAt());
                look = g + Up * 2.5;
                eye = base + Vec3{-4, 3.2, 4.5};
            }
            rate = 3;
            break;
        }
        case Stage::Graduation: {
            const double a = .6 + game_.StageTime() * .06;
            eye = Layout::Formation + Vec3{std::sin(a) * 9, 3.2, -6 - std::cos(a) * 4};
            look = Layout::Formation + Vec3{0, 1, 1};
            rate = 2;
            break;
        }
        }
        if (game_.Intermission()) {
            look = look + Up * .3;
            rate = 1.5;
        }
        if (cut_) {
            eye_ = eye, look_ = look;
            cut_ = false;
        }
        eye_ = Approach(eye_, eye, rate, dt);
        look_ = Approach(look_, look, rate * 1.3, dt);
        shake_ = std::max(0., shake_ - dt * 1.4);
    }

    // ------------------------------------------------------------ 그리기
    void DrawWorld() {
        renderer_.DrawMesh(terrain_, Mat4::Identity(), terrainMat_);
        renderer_.DrawMesh(parade_, Mat4::Identity(), paradeMat_);
        renderer_.DrawMesh(track_, Mat4::Identity(), trackMat_);
        renderer_.DrawMesh(walls_, Mat4::Identity(), wallMat_);
        renderer_.DrawMesh(roof_, Mat4::Identity(), roofMat_);
        renderer_.DrawMesh(glass_, Mat4::Identity(), glassMat_);
        renderer_.DrawMesh(trim_, Mat4::Identity(), trimMat_);
        renderer_.DrawMesh(gate_, Mat4::Identity(), gateMat_);
        renderer_.DrawMesh(gateSign_, Mat4::Identity(), signMat_);
        renderer_.DrawMesh(markers_, Mat4::Identity(), Solid(.6));
        props_.DrawBaked(renderer_);

        // 단상·국기
        const Vec3 podium = Layout::Podium;
        props_.Draw(renderer_, "podium",
                    Mat4::Translate({podium.x, TerrainHeight(podium.x, podium.z), podium.z}));
        for (const auto& [x, korea] : {std::pair{-5.5, true}, std::pair{5.5, false}}) {
            const Vec3 base{x, TerrainHeight(x, podium.z - 2), podium.z - 2};
            props_.Draw(renderer_, "flagpole", Mat4::Translate(base));
            renderer_.DrawMesh(korea ? flagKoreaMesh_ : flagMarineMesh_,
                               Mat4::Translate(base + Vec3{.05, 7.3, 0}) * Mat4::RotateY(-.35),
                               korea ? flagKoreaMat_ : flagMarineMat_);
        }
        // 유격장 장애물(레인마다)
        const auto& layout = CourseLayout();
        for (int lane = 0; lane < 4; ++lane) {
            const auto at = [&](double s) {
                const Vec3 p = CoursePoint(s, lane);
                return Vec3{p.x, TerrainHeight(p.x, p.z), p.z};
            };
            props_.Draw(renderer_, "wall",
                        Mat4::Translate(at(layout[1].start + .5)) * Mat4::Scale({1.05, 1, 1}));
            for (int k = 0; k < 3; ++k)
                props_.Draw(renderer_, "wire",
                            Mat4::Translate(at(layout[2].start + 2 + k * 4)) *
                                Mat4::RotateY(Pi / 2) * Mat4::Scale({1, 1, 1}) *
                                Mat4::RotateY(-Pi / 2) * Mat4::Scale({1.35, 1, 1}));
            props_.Draw(renderer_, "beam",
                        Mat4::Translate(at(layout[3].start + layout[3].length / 2)));
            props_.Draw(renderer_, "ropeframe",
                        Mat4::Translate(at(layout[4].start + .5) + Vec3{0, 0, -.05}) *
                            Mat4::Scale({.9, 1, 1}));
        }
        // 출발·결승선
        for (const double s : {0., CourseLength}) {
            const Vec3 a = CoursePoint(s, 1), b = CoursePoint(s, 3);
            renderer_.DrawCube({(a.x + b.x) / 2, TerrainHeight(a.x, a.z) + .04, a.z},
                               {b.x - a.x + 3.4, .05, .3}, Tinted({.9f, .9f, .86f, 1}, .6));
            for (const double x : {a.x - 2, b.x + 2}) {
                props_.Draw(renderer_, "flagpole",
                            Mat4::Translate({x, TerrainHeight(x, a.z), a.z}) *
                                Mat4::Scale({.5, .45, .5}));
            }
        }
        // 사격장: 표적 + 둔덕
        const auto& range = game_.GetRange();
        const bool rangeLive = game_.GetStage() == Stage::Range;
        const auto& targets = range.GetTargets();
        for (int lane = -3; lane <= 3; ++lane)
            for (const double d : {25., 50., 100.}) {
                double up = 0;
                if (rangeLive && lane == 0)
                    for (const auto& tg : targets)
                        if (tg.distance == d && tg.active)
                            up = std::max(up, tg.up);
                if (lane != 0 || !rangeLive)
                    up = .5 + .5 * std::sin(time_ * .4 + lane * 1.7 + d);
                up = std::clamp(up, 0., 1.);
                const auto& r = Layout::RangeLine;
                // 사로 0의 표적은 규칙 위치(x)를 따른다
                double x = r.x + lane * 4.2;
                if (rangeLive && lane == 0)
                    for (const auto& tg : targets)
                        if (tg.distance == d && (tg.active || tg.done))
                            x = r.x + tg.x;
                const Vec3 base{x, TerrainHeight(x, r.z - d), r.z - d};
                // 누우면 뒤로 젖혀진다(아래 축 기준)
                props_.Draw(renderer_, "target",
                            Mat4::Translate(base) * Mat4::RotateX(-(1 - up) * Pi / 2 * .95));
            }
        // 투척장 깃발(연막 표시)
        const Vec3 mark = ThrowWorld(Throwing::SmokeMark());
        renderer_.DrawMesh(cylinder_, Segment(mark, mark + Up * 1.8, .03),
                           Tinted({.8f, .8f, .8f, 1}, .4, .8));
        renderer_.DrawCube(mark + Vec3{.35, 1.55, 0}, {.7, .45, .02},
                           Tinted({.95f, .35f, .05f, 1}, .7));
        const Vec3 pit = PitWorld();
        renderer_.DrawMesh(ring_, Mat4::Translate(pit + Up * .05) * Mat4::Scale({2.4, 1, 2.4}),
                           Tinted({.62f, .1f, .07f, 1}, .9));
        // 상자·드럼통
        for (const auto& c : Crates())
            props_.Draw(renderer_, "wooden_crate_02",
                        Mat4::Translate(c.position) * Mat4::RotateY(c.yaw) *
                            Mat4::Scale({.9, .9, .9}));
        for (int i = 0; i < 3; ++i) {
            const Vec3 p{-32. + i * .8, 0, -26 + (i % 2) * .7};
            props_.Draw(renderer_, "barrel_03",
                        Mat4::Translate({p.x, TerrainHeight(p.x, p.z), p.z}) * Mat4::RotateY(i));
        }
        // 정박한 IBS(해변) — 보트 단계가 아니면 모래 위에
        if (game_.GetStage() != Stage::Boat)
            for (int i = 0; i < 3; ++i) {
                const Vec3 p{Layout::Shore - 14, 0, Layout::BoatLane - 8 + i * 5.5};
                props_.Draw(renderer_, "ibs",
                            Mat4::Translate({p.x, TerrainHeight(p.x, p.z) + .02, p.z}) *
                                Mat4::RotateY(Pi / 2 + .1 * i) * Mat4::Scale({.85, .85, .85}));
            }
    }

    void DrawStageProps() {
        const auto stage = game_.GetStage();
        if (stage == Stage::Boat)
            props_.Draw(renderer_, "ibs", BoatMatrix());
        if (stage == Stage::Grenade) {
            const auto& th = game_.GetThrowing();
            using P = Throwing::Phase;
            const auto phase = th.GetPhase();
            const bool flying =
                th.Released() && (phase == P::Flight || phase == P::Cover ||
                                  phase == P::SmokeFlight || phase == P::Smoke || phase == P::Done);
            if (flying) {
                const Vec3 p = ThrowWorld(th.Position());
                const double spin = th.SinceRelease() * 14;
                props_.Draw(renderer_, th.SmokeStage() ? "smoke" : "grenade",
                            Mat4::Translate(p) * Mat4::RotateX(spin) * Mat4::RotateZ(spin * .6) *
                                Mat4::Scale({1.4, 1.4, 1.4}) * Mat4::Translate({0, -.05, 0}));
            }
            // 날아간 안전손잡이(스푼)·뽑힌 핀은 참호 앞에 떨어진 채로
            if (th.PinOut() && !th.Released())
                props_.Draw(renderer_, "grenade_pin",
                            Mat4::Translate(ThrowWorld({-.35, .02, -.6})) * Mat4::RotateZ(Pi / 2) *
                                Mat4::Scale({1.4, 1.4, 1.4}));
        }
        for (const auto& h : held_) {
            const auto& actor = recruits_[h.index];
            const Vec3 gr = actor.GripR(h.placement), gl = actor.GripL(h.placement);
            const Vec3 body = h.placement.TransformDirection({0, 0, 1}).Normalized();
            switch (h.kind) {
            case Held::Rifle: {
                if (h.index == 0 && game_.GetStage() == Stage::Range && sightZoom_ > .02)
                    break; // 1인칭에서는 따로 그린다
                Vec3 z = (gl - gr).Normalized();
                if (Length(gl - gr) < .02)
                    z = body;
                const Vec3 x = Up.Cross(z).Normalized(), y = z.Cross(x);
                props_.Draw(renderer_, "k2", Basis(gr, x * .72, y * .72, z * .72));
                break;
            }
            case Held::Paddle: {
                Vec3 y = (gl - gr).Normalized();
                const Vec3 x = y.Cross(body).Normalized(), z = x.Cross(y);
                props_.Draw(renderer_, "paddle", Basis(gr, x * .7, y * .7, z * .7));
                break;
            }
            case Held::Grenade:
            case Held::Smoke: {
                const Vec3 z = body, x = Up.Cross(z).Normalized(), y = z.Cross(x);
                const bool smoke = h.kind == Held::Smoke;
                props_.Draw(renderer_, smoke ? "smoke" : "grenade",
                            Basis(gr - y * .06, x * 1.4, y * 1.4, z * 1.4));
                if (!game_.GetThrowing().PinOut())
                    props_.Draw(renderer_, "grenade_pin",
                                Basis(gr - y * .06, x * 1.4, y * 1.4, z * 1.4));
                break;
            }
            }
        }
    }

    // 1인칭 가늠쇠 시점: 가늠자→가늠쇠 선이 화면 가운데를 지나게 소총을 놓는다
    void DrawSightRifle() {
        const auto& range = game_.GetRange();
        const Vec3 f = (look_ - eye_).Normalized();
        const Vec3 r = f.Cross(Up).Normalized(), u = r.Cross(f);
        // 소총 좌표: 가늠자 위(0, .129, -.065), 가늠쇠 위(0, .173, .478) → 기울기 .081rad
        const double tilt = .081, kick = range.Kick();
        const Vec3 x = r * -1;
        const Vec3 z = (f * std::cos(tilt) - u * std::sin(tilt)).Normalized();
        const Vec3 y = z.Cross(x);
        const Vec3 rear{0, .129, -.065};
        const double back = .085 + kick * .05;
        const Vec3 origin = eye_ + f * back - (x * rear.x + y * rear.y + z * rear.z) -
                            u * (kick * .012) - u * (1 - sightZoom_) * .1 +
                            r * (1 - sightZoom_) * .08;
        props_.Draw(renderer_, "k2", Basis(origin, x, y, z));
    }

    void DrawActors() {
        const bool firstPerson = game_.GetStage() == Stage::Range && sightZoom_ > .02;
        for (const auto& [index, placement] : placements_)
            if (!(firstPerson && index == 0))
                recruits_[index].Draw(renderer_, placement);
        if (showInstructor_)
            drill_->Draw(renderer_, instructorPlacement_);
    }

    void DrawWater() {
        auto water = WaterSurface::MakeMaterial();
        water.water->absorption = {.42, .13, .085};
        water.roughness = .06f;
        water.normalScale = .3f;
        for (int row = -4; row <= 4; ++row)
            for (int column = 0; column <= 5; ++column)
                renderer_.DrawMeshWithTextures(
                    water_,
                    Mat4::Translate({160 + column * Patch, Layout::WaterLevel, row * Patch}), water,
                    {.normal = &capillary_});
    }

    // ------------------------------------------------------------ 효과
    struct Flash {
        PointLight light;
        double age = 0, life = .06;
    };

    void Shot() {
        Sound("shot.wav", .75f);
        shake_ = std::max(shake_, .06);
        // 총구: 사로 앞 눈높이
        const auto& range = game_.GetRange();
        const Vec3 dir = Forward(range.Yaw());
        const Vec3 muzzle = RangeWorld({0, Range::EyeHeight - .05, 0}) + dir * .75;
        Muzzle(muzzle, dir);
    }

    void Muzzle(Vec3 at, Vec3 dir) {
        Particle flash;
        flash.position = at;
        flash.life = .05;
        flash.size0 = flash.size1 = .42;
        flash.sprite = Sprite::Muzzle;
        flash.frame = int(Hash(time_ * 13) * 5) % 5;
        flash.rotation = Hash(time_) * 6;
        flash.color = {3, 2.4f, 1.6f, 1};
        flash.fadeIn = 0;
        particles_.push_back(flash);
        for (int i = 0; i < 3; ++i) {
            Particle p;
            p.position = at + dir * (.1 * i);
            p.velocity = dir * (1.5 + i) + Up * .3;
            p.life = 1.1 + .4 * i;
            p.size0 = .08;
            p.size1 = .55;
            p.drag = 2.5;
            p.sprite = Sprite::SmokeWhite;
            p.frame = i % 4;
            p.color = {.85f, .85f, .82f, .32f};
            p.spin = .6;
            particles_.push_back(p);
        }
        flashes_.push_back(
            {{{float(at.x), float(at.y), float(at.z)}, {1, .75f, .45f}, 6, 6}, 0, .06});
    }

    void Dust(Vec3 at, double strength) {
        for (int i = 0; i < int(5 * strength) + 2; ++i) {
            Particle p;
            const double a = Hash(time_ * 7 + i) * 2 * Pi;
            p.position = at + Up * .1;
            p.velocity =
                Vec3{std::cos(a) * .8, 1.2 + 1.5 * Hash(i + time_), std::sin(a) * .8} * strength;
            p.life = .9 + .5 * Hash(i * 3 + time_);
            p.size0 = .15 * strength;
            p.size1 = .9 * strength;
            p.drag = 2;
            p.gravity = .6;
            p.sprite = Sprite::SmokeBlack;
            p.frame = i % 4;
            p.color = {.62f, .52f, .4f, .55f};
            p.spin = (Hash(i) - .5) * 2;
            particles_.push_back(p);
        }
        Particle d;
        d.position = at + Up * .15;
        d.velocity = Up * 2;
        d.gravity = 6;
        d.life = .5;
        d.size0 = .3 * strength;
        d.size1 = .6 * strength;
        d.sprite = Sprite::Dirt;
        d.frame = int(Hash(time_) * 3) % 3;
        d.color = {.45f, .36f, .26f, .9f};
        particles_.push_back(d);
    }

    void Mud(Vec3 at) {
        for (int i = 0; i < 3; ++i) {
            Clod c;
            const double a = Hash(time_ * 3 + i) * 2 * Pi;
            c.position = at + Up * .1;
            c.velocity = {std::cos(a) * .9, 1.6 + Hash(i + time_), std::sin(a) * .9};
            c.size = .025 + .02 * Hash(i * 5 + time_);
            clods_.push_back(c);
        }
    }

    void Explosion(Vec3 at) {
        Sound("explosion.wav", .95f);
        shake_ = 1.1;
        Particle fire;
        fire.position = at + Up * .8;
        fire.life = .7;
        fire.size0 = 2.5;
        fire.size1 = 6;
        fire.sprite = Sprite::Explosion;
        fire.flipbook = true;
        fire.color = {2.4f, 2, 1.6f, 1};
        fire.fadeIn = 0;
        particles_.push_back(fire);
        for (int i = 0; i < 16; ++i) {
            Particle p;
            const double a = 2 * Pi * i / 16 + Hash(i);
            p.position = at + Up * .5;
            p.velocity = Vec3{std::cos(a) * (2 + 3 * Hash(i * 2)), 3 + 5 * Hash(i * 3),
                              std::sin(a) * (2 + 3 * Hash(i * 2))};
            p.life = 3 + 2 * Hash(i * 5);
            p.size0 = 1;
            p.size1 = 4.5;
            p.drag = 1.6;
            p.gravity = -.2;
            p.sprite = Sprite::SmokeBlack;
            p.frame = i % 4;
            p.color = {.4f, .35f, .3f, .75f};
            p.spin = (Hash(i * 9) - .5);
            particles_.push_back(p);
        }
        for (int i = 0; i < 40; ++i) {
            Clod c;
            const double a = Hash(i * 1.3) * 2 * Pi;
            const double s = 4 + 7 * Hash(i * 2.7);
            c.position = at + Up * .3;
            c.velocity = {std::cos(a) * s * .5, s, std::sin(a) * s * .5};
            c.size = .04 + .08 * Hash(i * 4.1);
            clods_.push_back(c);
        }
        for (int i = 0; i < 12; ++i) {
            Particle p;
            const double a = Hash(i * 7.7) * 2 * Pi;
            p.position = at + Up * .6;
            p.velocity = Vec3{std::cos(a) * 9, 4 + 6 * Hash(i), std::sin(a) * 9};
            p.gravity = 9.8;
            p.life = .5;
            p.size0 = p.size1 = .25;
            p.sprite = Sprite::Spark;
            p.frame = i % 7;
            p.color = {3, 2.2f, 1.2f, 1};
            particles_.push_back(p);
        }
        flashes_.push_back(
            {{{float(at.x), float(at.y + 1.5), float(at.z)}, {1, .7f, .4f}, 60, 30}, 0, .35});
    }

    void UpdateEffects(double dt) {
        const Vec3 wind{1.1, 0, -.3};
        for (auto& p : particles_) {
            p.age += dt;
            p.velocity = p.velocity * std::exp(-p.drag * dt);
            p.velocity.y -= p.gravity * dt;
            p.position += (p.velocity + wind * (p.sprite == Sprite::SmokeWhite ? .6 : .25)) * dt;
            p.rotation += p.spin * dt;
        }
        std::erase_if(particles_, [](const Particle& p) { return p.age >= p.life; });
        if (particles_.size() > 450) // 오래된 것부터 버린다
            particles_.erase(particles_.begin(),
                             particles_.begin() + ptrdiff_t(particles_.size() - 450));
        for (auto& c : clods_) {
            c.age += dt;
            c.velocity.y -= 9.8 * dt;
            c.position += c.velocity * dt;
            const double ground = TerrainHeight(c.position.x, c.position.z);
            if (c.position.y < ground + c.size) {
                c.position.y = ground + c.size;
                c.velocity = Vec3{c.velocity.x * .4, -c.velocity.y * .2, c.velocity.z * .4};
            }
        }
        std::erase_if(clods_, [](const Clod& c) { return c.age > 4; });
        for (auto& f : flashes_)
            f.age += dt;
        std::erase_if(flashes_, [](const Flash& f) { return f.age > f.life; });

        const auto stage = game_.GetStage();
        // 연막: 터진 뒤 계속 뿜는다
        if (stage == Stage::Grenade && game_.GetThrowing().SmokeAge() > 0 &&
            game_.GetThrowing().SmokeAge() < 14) {
            smokeEmit_ += dt * 16;
            const Vec3 at = ThrowWorld(game_.GetThrowing().SmokeAt());
            while (smokeEmit_ >= 1) {
                smokeEmit_ -= 1;
                Particle p;
                p.position = at + Up * .15;
                p.velocity = Vec3{(Hash(time_ * 31) - .5) * .8, 1.4 + Hash(time_ * 17),
                                  (Hash(time_ * 23) - .5) * .8};
                p.life = 7 + 2 * Hash(time_ * 5);
                p.size0 = .35;
                p.size1 = 5.5;
                p.drag = .7;
                p.gravity = -.08;
                p.sprite = Sprite::SmokeWhite;
                p.frame = int(Hash(time_ * 11) * 4) % 4;
                p.color = {.93f, .94f, .95f, .55f};
                p.spin = (Hash(time_ * 3) - .5) * .5;
                p.fadeIn = .4;
                particles_.push_back(p);
            }
        }
        // 사격장 옆 사로 총구 불꽃·먼 총성
        if (stage == Stage::Range && !game_.Intermission())
            for (int i = 1; i < 5; ++i) {
                const double rate = .55 + .1 * i;
                const double now = std::fmod(time_ * rate + i * .37, 1.0);
                const double prev = std::fmod((time_ - dt) * rate + i * .37, 1.0);
                if (now < prev) {
                    const double lane = i < 3 ? -double(i) : double(i - 2);
                    const Vec3 muzzle = RangeWorld({lane * 4.2, Range::EyeHeight - .1, -.4});
                    Muzzle(muzzle, {0, 0, -1});
                    Sound("shot_far.wav", .35f);
                    Dust(RangeWorld({lane * 4.2 + (Hash(time_) - .5) * 2, 0, -118}), 1.2);
                }
            }
        // 노 젓는 물보라
        if (stage == Stage::Boat) {
            const Mat4 bm = BoatMatrix();
            if (strokeSplash_) {
                for (const double z : {1.2, .15, -.95})
                    for (const double side : {-1.25, 1.25}) {
                        Particle p;
                        p.position = bm.TransformPoint({side, .1, z});
                        p.velocity = Up * 1.6 + bm.TransformDirection({0, 0, -1}) * 1.2;
                        p.life = .6;
                        p.size0 = .2;
                        p.size1 = .7;
                        p.gravity = 4;
                        p.sprite = Sprite::SmokeWhite;
                        p.frame = int(z * 3 + 3) % 4;
                        p.color = {.9f, .95f, 1, .6f};
                        particles_.push_back(p);
                    }
                strokeSplash_ = false;
            }
            if (broachSplash_) {
                for (int i = 0; i < 14; ++i) {
                    Particle p;
                    p.position =
                        bm.TransformPoint({(Hash(i) - .5) * 3, .3, (Hash(i * 3) - .5) * 4});
                    p.velocity =
                        Vec3{(Hash(i * 5) - .5) * 3, 3 + 3 * Hash(i * 7), (Hash(i * 9) - .5) * 3};
                    p.life = 1.1;
                    p.size0 = .5;
                    p.size1 = 1.8;
                    p.gravity = 7;
                    p.sprite = Sprite::SmokeWhite;
                    p.frame = i % 4;
                    p.color = {.9f, .95f, 1, .7f};
                    particles_.push_back(p);
                }
                broachSplash_ = false;
            }
            // 뱃머리 물살
            if (game_.GetBoat().Speed() > 1.5 && frames_ % 3 == 0) {
                Particle p;
                p.position = bm.TransformPoint({(Hash(time_) - .5) * 1.2, .05, 2.2});
                p.velocity = Up * .6;
                p.life = .8;
                p.size0 = .3;
                p.size1 = 1;
                p.gravity = 1.5;
                p.sprite = Sprite::SmokeWhite;
                p.frame = frames_ % 4;
                p.color = {.95f, .97f, 1, .45f};
                particles_.push_back(p);
            }
        }
        // 해변 바깥 공기: 갈매기 대신 흙바람(유격장)
        if (stage == Stage::Course && game_.Player().Speed() > 4 && frames_ % 6 == 0)
            Dust(PlayerFeet(), .25);
    }

    void DrawEffects(const PerspectiveCamera&) {
        const Vec3 view = (look_ - eye_).Normalized();
        const Vec3 right = view.Cross(Up).Normalized();
        const Vec3 up = right.Cross(view);
        // 뒤에서부터 그린다
        std::vector<const Particle*> order;
        order.reserve(particles_.size());
        for (const auto& p : particles_)
            order.push_back(&p);
        std::ranges::sort(order, [&](const Particle* a, const Particle* b) {
            return (a->position - eye_).Dot(view) > (b->position - eye_).Dot(view);
        });
        for (const auto* p : order) {
            const double t = p->age / p->life;
            const double size = p->size0 + (p->size1 - p->size0) * (1 - (1 - t) * (1 - t));
            const double fadeIn = p->fadeIn > 0 ? std::clamp(p->age / p->fadeIn, 0., 1.) : 1;
            const double alpha = p->color.w * fadeIn * (1 - t * t);
            const auto& list = sprites_[size_t(p->sprite)];
            const int frame = p->flipbook ? std::min(int(list.size()) - 1, int(t * list.size()))
                                          : p->frame % int(list.size());
            Material3D m;
            m.alphaMode = MaterialAlphaMode::Blend;
            m.baseColorTexture = list[size_t(frame)];
            m.albedoColor = {p->color.x, p->color.y, p->color.z, float(alpha)};
            m.roughness = 1;
            m.textureSampling.addressMode = TextureAddressMode::Clamp;
            const double c = std::cos(p->rotation), s = std::sin(p->rotation);
            const Vec3 rx = (right * c + up * s) * size, ry = (up * c - right * s) * size;
            renderer_.DrawMesh(quad_, Basis(p->position, rx, ry, view * -1), m);
        }
        const auto clod = Tinted({.17f, .13f, .09f, 1}, .95);
        for (const auto& c : clods_)
            renderer_.DrawMesh(
                sphere_, Mat4::Translate(c.position) * Mat4::Scale({c.size, c.size * .8, c.size}),
                clod);
    }

    // ------------------------------------------------------------ HUD
    // pixel: 예전 HUD 글자 크기 단위(글줄 높이 = pixel * 7). 한글 고딕은 같은 높이에서 더 작아
    // 보여 1.3배
    static double LineHeight(float pixel) {
        return pixel * 7 * 1.3;
    }

    double TextWidth(std::string_view text, float pixel) {
        return hud_->Measure(text, LineHeight(pixel));
    }

    void Write(std::string_view text, double x, double y, float pixel, Vec4 color,
               bool center = false) {
        hud_->Text(text, x, y + LineHeight(pixel) * .08, LineHeight(pixel), color, center ? .5 : 0);
    }

    void Tape(double cx, double cy, double w, double h, Vec4 fill, Vec4 edge, Vec4 stitch) {
        hud_->Quad({cx, cy}, {w, h}, edge);
        hud_->Quad({cx, cy}, {w - .1, h - .1}, fill);
        const double inset = .13;
        for (double x = cx - w / 2 + inset; x < cx + w / 2 - inset; x += .22) {
            hud_->Quad({x + .06, cy + h / 2 - inset}, {.12, .025}, stitch);
            hud_->Quad({x + .06, cy - h / 2 + inset}, {.12, .025}, stitch);
        }
        for (double y = cy - h / 2 + inset; y < cy + h / 2 - inset; y += .22) {
            hud_->Quad({cx - w / 2 + inset, y + .06}, {.025, .12}, stitch);
            hud_->Quad({cx + w / 2 - inset, y + .06}, {.025, .12}, stitch);
        }
    }

    void RedTape(double cx, double cy, double w, double h) {
        Tape(cx, cy, w, h, {.55f, .07f, .1f, .94f}, {.33f, .03f, .05f, .96f},
             {.86f, .45f, .35f, .9f});
    }

    void OliveTape(double cx, double cy, double w, double h) {
        Tape(cx, cy, w, h, {.22f, .25f, .17f, .9f}, {.12f, .14f, .09f, .94f},
             {.52f, .55f, .42f, .8f});
    }

    void Gauge(double cx, double cy, double w, double value, Vec4 fill,
               Vec4 back = {.2f, .2f, .18f, .9f}) {
        hud_->Quad({cx, cy}, {w + .16, .5}, {.06f, .07f, .05f, .9f});
        hud_->Quad({cx, cy}, {w, .34}, back);
        value = std::clamp(value, 0., 1.);
        hud_->Quad({cx - w / 2 + w * value / 2, cy}, {w * value, .34}, fill);
    }

    static constexpr Vec4 Gold{1, .82f, .36f, 1}, Paper{.95f, .93f, .86f, 1},
        Dim{.78f, .78f, .68f, 1}, Alarm{1, .3f, .22f, 1}, Green{.45f, .9f, .45f, 1};

    void DrawHud() {
        hud_->Begin(width_, height_);
        const double edge = hud_->Edge();
        const auto stage = game_.GetStage();
        if (stage == Stage::Title) {
            DrawTitle(edge);
        } else {
            RedTape(-edge + 2.7, 5.25, 5.0, 1.0);
            Write(StageName(stage), -edge + 2.7, 5.42, .05f, Gold, true);
            switch (stage) {
            case Stage::Entry:
                DrawEntryHud(edge);
                break;
            case Stage::Course:
                DrawCourseHud(edge);
                break;
            case Stage::Boat:
                DrawBoatHud(edge);
                break;
            case Stage::Range:
                DrawRangeHud(edge);
                break;
            case Stage::Grenade:
                DrawThrowHud(edge);
                break;
            case Stage::Graduation:
                DrawGraduation(edge);
                break;
            default:
                break;
            }
            if (stage != Stage::Graduation)
                DrawMessage();
        }
        if (game_.Intermission())
            DrawResultCard(edge);
        if (showPerf_)
            DrawPerf(edge);
        hud_->Flush();
    }

    void DrawPerf(double edge) {
        const double x = edge - 4.3, y = 4.5;
        hud_->Quad({x + 2, y - 1.55}, {4.3, 3.4}, {0, 0, 0, .62f});
        constexpr std::array names{"로직",        "바다·깃발", "해랑이 동작",
                                   "효과·카메라", "장면 제출", "HUD"};
        const Vec4 c = perf_.fps >= 55 ? Green : perf_.fps >= 30 ? Gold : Alarm;
        hud_->Text(std::format("{:.0f} FPS  {:.1f}ms", perf_.fps, perf_.frame), x, y, .36, c);
        for (size_t i = 0; i < names.size(); ++i)
            hud_->Text(std::format("{}  {:.2f}ms", names[i], perf_.ms[i]), x, y - .45 - i * .34,
                       .27, Paper);
        hud_->Text(std::format("그리기 {} · HUD {} · 자세 계산 {}", perf_.draws, perf_.hudDraws,
                               recruit_.evaluations_),
                   x, y - 2.6, .25, Dim);
    }

    void DrawMessage() {
        if (game_.Message().empty() || game_.MessageTime() > 3.2 || game_.Intermission())
            return;
        const float fade = float(std::clamp(3.2 - game_.MessageTime(), 0., 1.));
        const float pop = float(1 + .25 * std::max(0., 1 - game_.MessageTime() * 6));
        OliveTape(0, -3.7, std::max(6., TextWidth(game_.Message(), .05f * pop) + 1.4), 1.0);
        Write(game_.Message(), 0, -3.46, .05f * pop, {1, .95f, .8f, fade}, true);
    }

    void Controls_(double edge, std::string_view text) {
        OliveTape(edge - 3.2, 5.3, 6.1, .8);
        Write(text, edge - 3.2, 5.46, .031f, Paper, true);
    }

    void DrawTitle(double edge) {
        hud_->Quad({0, -4.9}, {edge * 2, 2.2}, {0, 0, 0, .3f});
        RedTape(-edge + 5.6, 3.6, 10, 3.2);
        Write("미니 해랑이의", -edge + 5.6, 4.75, .06f, {1, .9f, .7f, 1}, true);
        Write("해병대 훈련소", -edge + 5.6, 3.95, .15f, Gold, true);
        Write("누가 나를 해병이라 부르는가", -edge + 5.6, 2.55, .04f, {1, .88f, .7f, 1}, true);
        OliveTape(-edge + 5.6, .55, 10, 2.6);
        const std::array lines{"1 입소식   2 유격 장애물   3 IBS 상륙",
                               "4 K2 사격   5 수류탄·연막탄   6 수료식",
                               "숫자 키로 바로 가기 · M 소리 · Esc 종료"};
        for (size_t i = 0; i < lines.size(); ++i)
            Write(lines[i], -edge + 5.6, 1.3 - double(i) * .62, .038f, i == 2 ? Dim : Paper, true);
        if (game_.Best() > 0)
            Write(std::format("최고 기록 {}점", game_.Best()), -edge + 5.6, -1.25, .045f, Gold,
                  true);
        const float blink = float(.65 + .35 * std::sin(time_ * 4));
        Write("스페이스 또는 클릭으로 입소!", 0, -4.6, .065f, {1, .88f, .45f, blink}, true);
    }

    void DrawEntryHud(double edge) {
        const auto& e = game_.Entry();
        Controls_(edge, "구령이 떨어지면 즉시 스페이스!");
        if (!e.Waiting() && !e.Done()) {
            constexpr std::array orders{"차렷!", "경례!", "바로!", "함성!"};
            const float pulse = float(1 + .15 * std::sin(e.SinceCall() * 20));
            RedTape(0, 2.4, 6, 1.9);
            Write(orders[size_t(e.Index())], 0, 2.85, .13f * pulse, Gold, true);
            Gauge(0, 1.0, 5, 1 - e.SinceCall() / 2.5, e.SinceCall() < .5 ? Green : Alarm);
        } else if (!e.Done()) {
            Write("…교관의 구령을 기다린다", 0, 2.6, .045f, Dim, true);
        }
        for (int i = 0; i < EntryDrill::Orders; ++i) {
            const double x = -3 + i * 2;
            const bool done = i < e.Index();
            OliveTape(x, -5.1, 1.8, .7);
            Write(done ? std::format("{:.2f}초", e.Reactions()[size_t(i)]) : std::string("-"), x,
                  -4.98, .032f, done ? (e.Reactions()[size_t(i)] < .5 ? Green : Paper) : Dim, true);
        }
    }

    void DrawCourseHud(double edge) {
        const auto& r = game_.Player();
        Controls_(edge, "W 달리기 · 스페이스 점프/벽 · C 포복 · A/D 균형·밧줄");
        Write(std::format("{:.1f}초", r.Elapsed()), -edge + .5, 4.4, .07f, Paper);
        int place = 1;
        for (const auto& rival : game_.Rivals())
            place += rival.S() > r.S();
        Write(std::format("{}등", place), -edge + 3.5, 4.4, .07f, place == 1 ? Gold : Paper);
        // 진행 막대 + 장애물 표시
        const double w = 12, y = -5.3;
        hud_->Quad({0, y}, {w + .2, .42}, {.06f, .07f, .05f, .85f});
        for (const auto& s : CourseLayout()) {
            if (s.type == Obstacle::Finish)
                continue;
            const double a = -w / 2 + w * s.start / CourseLength;
            const double b = -w / 2 + w * (s.start + std::max(1., s.length)) / CourseLength;
            hud_->Quad({(a + b) / 2, y}, {b - a, .3}, {.62f, .45f, .2f, .9f});
        }
        for (const auto& rival : game_.Rivals())
            hud_->Quad({-w / 2 + w * rival.S() / CourseLength, y}, {.12, .55}, Dim);
        hud_->Quad({-w / 2 + w * r.S() / CourseLength, y}, {.18, .7}, Alarm);

        // 장애물별 안내
        const auto* next = r.Next();
        const double ahead = next ? next->start - r.S() : 99;
        std::string hint;
        if (r.GetMode() == Runner::Mode::Run && !r.Speed() && r.Elapsed() < 2)
            hint = "W를 눌러 출발!";
        else if (next && ahead < 5 && ahead > -1) {
            switch (next->type) {
            case Obstacle::Tires:
                hint = "타이어! 스페이스로 뛰어넘기";
                break;
            case Obstacle::Wall:
                hint = "벽! 바로 앞에서 스페이스";
                break;
            case Obstacle::Wire:
                hint = r.GetMode() == Runner::Mode::Crawl ? "" : "철조망! C로 엎드려";
                break;
            case Obstacle::Beam:
                hint = "평균대! A/D로 균형";
                break;
            case Obstacle::Rope:
                hint = "밧줄! A, D 번갈아";
                break;
            default:
                break;
            }
        }
        if (!hint.empty() && game_.MessageTime() > 1.5)
            Write(hint, 0, -2.6, .055f, {1, .9f, .45f, float(.7 + .3 * std::sin(time_ * 8))}, true);
        if (r.GetMode() == Runner::Mode::Beam) {
            const double b = std::clamp(r.Balance(), -1., 1.);
            hud_->Quad({0, -1.2}, {6.2, .5}, {.06f, .07f, .05f, .85f});
            hud_->Quad({0, -1.2}, {2.2, .34}, {.25f, .5f, .25f, .9f});
            hud_->Quad({b * 3, -1.2}, {.16, .8}, std::abs(b) > .7 ? Alarm : Paper);
            Write("균형", -3.9, -1.05, .04f, Paper);
        }
        if (r.GetMode() == Runner::Mode::Rope) {
            Gauge(edge - 1.2, 0, 4, r.RopeHeight() / 3.6, Gold);
            const float pulse = float(.6 + .4 * std::sin(time_ * 14));
            Write("A", -1.2, -1.1, .09f, {1, 1, 1, pulse}, true);
            Write("D", 1.2, -1.1, .09f, {1, 1, 1, 1 - pulse}, true);
        }
        if (r.GetMode() == Runner::Mode::Crawl)
            Write("W를 눌러 포복 전진", 0, -2.6, .045f, Dim, true);
    }

    void DrawBoatHud(double edge) {
        const auto& b = game_.GetBoat();
        Controls_(edge, "박자에 맞춰 스페이스 · A/D 뱃머리를 파도 쪽으로");
        Write(std::format("해안까지 {:.0f}m", b.Distance()), -edge + .5, 4.4, .06f, Paper);
        Write(std::format("{:.1f}초", b.Elapsed()), -edge + .5, 3.75, .045f, Dim);
        // 박자: 하나·둘
        const double phase = b.BeatPhase();
        for (int i = 0; i < 2; ++i) {
            const bool now = (b.Count() == 1) == (i == 0);
            const double glow = now ? std::max(0., 1 - phase * 3) : 0;
            const double x = -1.4 + i * 2.8;
            hud_->Quad({x, -1.6}, {1.9 + glow * .6, 1.1 + glow * .4},
                       {float(.3 + .6 * glow), float(.08 + .1 * glow), .07f, .9f});
            Write(i == 0 ? "하나!" : "둘!", x, -1.42, .05f, {1, .92f, .7f, float(.6 + .4 * glow)},
                  true);
        }
        // 박자 막대: 가운데 선에 원이 닿을 때 누르기
        const double w = 8;
        hud_->Quad({0, -2.75}, {w, .18}, {.1f, .1f, .08f, .8f});
        hud_->Quad({0, -2.75}, {.08, .6}, Gold);
        for (int k = -1; k <= 2; ++k) {
            const double x = (k - phase) * w / 3;
            if (std::abs(x) < w / 2)
                hud_->Quad({x, -2.75}, {.3, .3}, {1, 1, .9f, .9f});
        }
        if (b.GradeTime() < .7) {
            const auto grade = b.LastGrade();
            Write(grade, 0, -.6, .07f,
                  grade == "완벽!"  ? Gold
                  : grade == "좋아" ? Paper
                                    : Alarm,
                  true);
        }
        // 파도 경고 + 뱃머리 방향
        if (b.WaveEta() < 3.5) {
            const double diff = b.WaveAngle() - b.Heading();
            const float blink = float(.5 + .5 * std::sin(time_ * 12));
            RedTape(0, 3.3, 6.2, 1.1);
            Write(std::abs(diff) < .3 ? "큰 파도! 그대로 정면 돌파"
                  : diff > 0          ? "큰 파도! D(오른쪽)로 틀어라 ▶"
                                      : "◀ 큰 파도! A(왼쪽)로 틀어라",
                  0, 3.48, .045f, {1, .9f, .6f, blink}, true);
        }
        hud_->Quad({edge - 2, -4.6}, {3.2, .3}, {.1f, .1f, .08f, .8f});
        hud_->Quad({edge - 2 + b.WaveAngle() * 3, -4.6}, {.2, .55}, {.4f, .7f, 1, .9f});
        hud_->Quad({edge - 2 + b.Heading() * 3, -4.6}, {.14, .75}, Gold);
        Write("뱃머리/파도", edge - 3.3, -4.1, .03f, Dim);
    }

    void DrawRangeHud(double edge) {
        const auto& r = game_.GetRange();
        Controls_(edge, "마우스 조준 · 우클릭/Shift 숨 참기 · 클릭 사격");
        Write(std::format("탄 {} / {}", r.Ammo(), Range::Rounds), -edge + .5, 4.4, .055f, Paper);
        Write(std::format("명중 {}  {}점", r.Hits(), r.Points()), -edge + .5, 3.75, .05f, Gold);
        Gauge(-edge + 2.2, 3.1, 3.2, r.Breath(),
              r.Holding() ? Vec4{.5f, .8f, 1, 1} : Vec4{.6f, .7f, .8f, .8f});
        Write("숨", -edge + .4, 3.25, .03f, Dim);
        if (r.ActiveTarget() >= 0) {
            const auto& t = r.GetTargets()[size_t(r.ActiveTarget())];
            if (t.active && !t.hit)
                Write(std::format("{:.0f}m 표적!", t.distance), 0, 4.6, .06f,
                      {1, .9f, .5f, float(.6 + .4 * std::sin(time_ * 9))}, true);
        }
        // 표적지 미니 그림 + 마지막 탄착
        const double cx = edge - 1.6, cy = -3.3;
        hud_->Quad({cx, cy}, {2.2, 3.1}, {.92f, .9f, .82f, .92f});
        hud_->Quad({cx, cy - .35}, {1.4, 2.0}, {.2f, .27f, .17f, .95f});
        hud_->Quad({cx, cy + .95}, {.6, .6}, {.2f, .27f, .17f, .95f});
        if (r.ActiveTarget() >= 0 && r.SinceShot() < 3) {
            const auto& t = r.GetTargets()[size_t(r.ActiveTarget())];
            const Vec3 hit = r.LastImpact();
            if (r.LastWasHit()) {
                const double dx = (hit.x - t.x) / Range::BoardWidth * 2.2;
                const double dy = (hit.y - Range::BoardCenter) / Range::BoardHeight * 3.1;
                hud_->Quad({cx + dx, cy + dy}, {.16, .16}, Alarm);
            }
        }
        if (sightZoom_ < .3 && game_.StageTime() < 2.6)
            Write("사격 준비… 표적이 올라온다", 0, 1.8, .05f, Paper, true);
    }

    void DrawThrowHud(double edge) {
        const auto& th = game_.GetThrowing();
        using P = Throwing::Phase;
        Controls_(edge, "E 안전핀 · 꾹 눌러 힘(왕복) 떼서 투척 · A/D 방향 · C 엎드려");
        const auto phase = th.GetPhase();
        if (phase == P::Pin || phase == P::SmokeBrief)
            Write("E : 안전핀 뽑기", 0, -2.4, .07f,
                  {1, .9f, .45f, float(.7 + .3 * std::sin(time_ * 8))}, true);
        if (phase == P::Charge || phase == P::SmokeCharge) {
            const double p = th.Power();
            Gauge(0, -4.6, 8, p, p > .45 && p < .7 ? Gold : Vec4{.95f, .4f, .25f, 1});
            Write(th.SmokeStage() ? "목표: 주황 깃발" : "목표: 빨간 원(22m)", 0, -3.85, .045f,
                  Paper, true);
            Write(std::format("방향 {:+.0f}°", th.Aim() * 180 / Pi), 0, -5.3, .035f, Dim, true);
        }
        if ((phase == P::Flight || phase == P::Cover) && !th.Covered()) {
            const float blink = float(.5 + .5 * std::sin(time_ * 16));
            RedTape(0, 1.6, 6, 1.6);
            Write("엎드려!! (C)", 0, 1.95, .1f, {1, .9f, .4f, blink}, true);
        }
        if (phase == P::Flight || phase == P::Cover)
            Write(std::format("폭발까지 {:.1f}", std::max(0., th.FuseLeft())), 0, 4.5, .05f, Alarm,
                  true);
    }

    void DrawGraduation(double edge) {
        const double t = game_.StageTime();
        const float in = float(std::clamp((t - 1) * 1.5, 0., 1.));
        RedTape(0, 3.6, 9.5, 2.4);
        Write("해 랑 이", 0, 4.25, .16f, {1, .86f, .4f, in}, true);
        Write("빨간 명찰 수여!", 0, 3.0, .05f, {1, .95f, .85f, in}, true);
        OliveTape(0, -.6, 11, 5.0);
        constexpr std::array names{"입소식", "유격 장애물", "IBS 상륙", "K2 사격", "수류탄·연막"};
        for (int i = 0; i < ScoredStages; ++i) {
            const auto& res = game_.Results()[size_t(i)];
            const double y = 1.25 - i * .72;
            Write(names[size_t(i)], -4.9, y, .042f, Paper);
            Write(std::format("{}점", res.score), 4.8, y, .042f, res.score >= 80 ? Gold : Paper);
            hud_->Quad({.6, y - .12}, {4.6 * res.score / 100., .22}, {.6f, .12f, .1f, .85f});
        }
        Write(std::format("총점 {}점 · {}", game_.Total(), game_.Grade()), 0, -2.65, .065f, Gold,
              true);
        if (t > 6)
            Write("스페이스: 처음으로", 0, -5.2, .045f,
                  {1, 1, .9f, float(.6 + .4 * std::sin(time_ * 4))}, true);
        (void)edge;
    }

    void DrawResultCard(double edge) {
        const double t = game_.IntermissionTime();
        const float in = float(std::clamp(t * 3, 0., 1.));
        hud_->Quad({0, 0}, {edge * 2, 12}, {0, 0, 0, .35f * in});
        const auto stage = game_.GetStage();
        const int index = stage == Stage::Entry    ? 0
                          : stage == Stage::Course ? 1
                          : stage == Stage::Boat   ? 2
                          : stage == Stage::Range  ? 3
                                                   : 4;
        const auto& r = game_.Results()[size_t(index)];
        RedTape(0, 2.2, 9, 1.6);
        Write(std::string(StageName(stage)) + " 완료", 0, 2.55, .07f, {1, .9f, .6f, in}, true);
        OliveTape(0, -.3, 9, 3.2);
        const int shown = int(std::min(1., t * 1.2) * r.score);
        Write(std::format("{}점", shown), 0, .55, .14f, {1, .85f, .35f, in}, true);
        Write(r.detail, 0, -.95, .042f, {.95f, .93f, .86f, in}, true);
        if (t > .9) {
            const std::string_view stamp = r.score >= 90   ? "특급"
                                           : r.score >= 75 ? "우수"
                                           : r.score >= 60 ? "합격"
                                                           : "재교육";
            hud_->Quad({3.6, 1.0}, {2.2, 1.0}, {.7f, .1f, .08f, .85f}, -.2f);
            Write(stamp, 3.6, 1.18, .055f, {1, .9f, .8f, 1}, true);
        }
        if (t > 1.2)
            Write("스페이스: 다음 훈련", 0, -2.6, .045f,
                  {1, 1, .9f, float(.6 + .4 * std::sin(time_ * 4))}, true);
    }

    void OnShutdown() override {
        Save();
        renderer_.Shutdown();
        for (auto* mesh : {&terrain_, &parade_, &track_, &walls_, &roof_, &glass_, &trim_, &gate_,
                           &gateSign_, &quad_, &cylinder_, &sphere_, &disc_, &ring_, &markers_,
                           &flagKoreaMesh_, &flagMarineMesh_, &water_})
            mesh->Release();
        props_.Release();
        capillary_.Release();
        hud_.reset();
        if (audio_)
            AudioEngine::Shutdown();
    }

    struct Held {
        enum Kind { Rifle, Paddle, Grenade, Smoke };

        size_t index;
        Kind kind;
        Mat4 placement;
    };

    Options options_;
    Game game_;
    fs::path assets_, root_, savePath_;
    std::unique_ptr<Hud> hud_;
    Renderer3D::Context renderer_;
    Render3DSettings settings_;
    CharacterModel recruit_, instructor_;
    std::vector<Actor> recruits_;
    std::unique_ptr<Actor> drill_;
    Props props_;
    OceanSpectrum ocean_;
    Mesh3D water_, terrain_, parade_, track_, walls_, roof_, glass_, trim_, gate_, gateSign_, quad_,
        cylinder_, sphere_, disc_, ring_, markers_, flagKoreaMesh_, flagMarineMesh_;
    MeshData flagKorea_, flagMarine_;
    GpuTexture capillary_;
    Material3D terrainMat_, paradeMat_, trackMat_, wallMat_, roofMat_, glassMat_, trimMat_,
        gateMat_, signMat_, flagKoreaMat_, flagMarineMat_, bermMat_;
    std::array<std::vector<std::string>, 8> sprites_;
    std::vector<Particle> particles_;
    std::vector<Clod> clods_;
    std::vector<Flash> flashes_;
    std::vector<Held> held_;
    std::vector<std::pair<size_t, Mat4>> placements_;
    Mat4 instructorPlacement_;
    bool showInstructor_ = true;
    Stage lastStage_ = Stage::Title;
    Perf perf_;
    std::vector<BenchStage> bench_;
    double benchClock_ = 0;
    bool showPerf_ = false, waterVisible_ = true;
    Vec3 eye_, look_, playerFeet_;
    double time_ = 0, dt_ = 0, shake_ = 0, fov_ = 52, sightZoom_ = 0, boatLateral_ = 0,
           smokeEmit_ = 0;
    std::string music_;
    uint32 width_ = 1, height_ = 1;
    Clock::time_point start_, last_;
    unsigned frames_ = 0, sceneFrames_ = 0, afterCapture_ = 0;
    bool audio_ = false, muted_ = false, captureRequested_ = false, finished_ = false,
         relative_ = false, cut_ = true, initialized_ = false, strokeSplash_ = false,
         broachSplash_ = false;
};

int Run(int argc, char** argv) {
    constexpr auto usage =
        "SampleHaerangBootCamp [--check-assets | --smoke-test | --benchmark REPORT.txt | --capture "
        "PATH.ppm [--scene "
        "title|entry|course|wire|beam|rope|boat|range|range-shot|grenade|smoke|graduation]]\n";
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            std::cout << usage;
            return 0;
        }
        if (arg == "--check-assets") {
            const char* base = SDL_GetBasePath();
            const auto root = FromUtf8(base ? base : "") / "assets" / "haerang-bootcamp";
            int missing = 0;
            for (const char* file : {"haerang_recruit.fbx", "haerang_instructor.fbx"}) {
                CharacterModel model;
                model.Load(root / "haerang", file);
                missing += model.Report(std::cout);
            }
            Props props;
            props.Load(nullptr, root);
            missing += props.Report(std::cout);
            for (const char* need :
                 {"textures/dirt_floor_albedo.jpg", "textures/coast_sand_04_normal.png",
                  "textures/sand_03_rough.png", "textures/aerial_mud_1_albedo.jpg",
                  "textures/brown_mud_leaves_01_albedo.jpg", "textures/concrete_layers_albedo.jpg",
                  "textures/rusty_metal_03_albedo.jpg", "textures/rocks_ground_02_albedo.jpg",
                  "gen/gate_sign.png", "gen/flag_korea.png", "gen/flag_marine.png",
                  "sky/kloofendal_48d_partly_cloudy_4k.hdr", "sfx/shot.wav", "sfx/explosion.wav",
                  "sfx/march.wav", "sfx/ambience.wav", "vfx/explosion_8.png", "font/HudFont.otf",
                  "font/HudChars.txt"})
                if (!fs::is_regular_file(root / need)) {
                    std::cout << "  MISS " << need << '\n';
                    ++missing;
                }
            std::cout << (missing ? "누락 " + std::to_string(missing) + "개\n"
                                  : std::string("모든 에셋 연결 OK\n"));
            return missing ? 1 : 0;
        }
        if (arg == "--smoke-test")
            options.smoke = true;
        else if (arg == "--capture" && i + 1 < argc)
            options.capture = FromUtf8(argv[++i]);
        else if (arg == "--benchmark" && i + 1 < argc)
            options.benchmark = FromUtf8(argv[++i]);
        else if (arg == "--scene" && i + 1 < argc)
            options.scene = argv[++i];
        else {
            std::cerr << usage;
            return 2;
        }
    }
    const std::array scenes{"title", "entry", "course",     "wire",    "beam",  "rope",
                            "boat",  "range", "range-shot", "grenade", "smoke", "graduation"};
    if (std::ranges::find(scenes, options.scene) == scenes.end() ||
        (!options.capture.empty() && options.capture.extension() != ".ppm")) {
        std::cerr << usage;
        return 2;
    }
    BootCampApp app(std::move(options));
    return app.Initialize() ? app.Run() : 1;
}
} // namespace

LUX_ENGINE_MAIN(Run)
