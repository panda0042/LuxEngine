#include "EngineTestSupport.hpp"

namespace EngineTests {

std::string Sha256Hex(const std::string& input) {
    static constexpr uint32_t k[64] = {0x428a2f98u,
                                       0x71374491u,
                                       0xb5c0fbcfu,
                                       0xe9b5dba5u,
                                       0x3956c25bu,
                                       0x59f111f1u,
                                       0x923f82a4u,
                                       0xab1c5ed5u,
                                       0xd807aa98u,
                                       0x12835b01u,
                                       0x243185beu,
                                       0x550c7dc3u,
                                       0x72be5d74u,
                                       0x80deb1feu,
                                       0x9bdc06a7u,
                                       0xc19bf174u,
                                       0xe49b69c1u,
                                       0xefbe4786u,
                                       0x0fc19dc6u,
                                       0x240ca1ccu,
                                       0x2de92c6fu,
                                       0x4a7484aau,
                                       0x5cb0a9dcu,
                                       0x76f988dau,
                                       0x983e5152u,
                                       0xa831c66du,
                                       0xb00327c8u,
                                       0xbf597fc7u,
                                       0xc6e00bf3u,
                                       0xd5a79147u,
                                       0x06ca6351u,
                                       0x14292967u,
                                       0x27b70a85u,
                                       0x2e1b2138u,
                                       0x4d2c6dfcu,
                                       0x53380d13u,
                                       0x650a7354u,
                                       0x766a0abbu,
                                       0x81c2c92eu,
                                       0x92722c85u,
                                       0xa2bfe8a1u,
                                       0xa81a664bu,
                                       0xc24b8b70u,
                                       0xc76c51a3u,
                                       0xd192e819u,
                                       0xd6990624u,
                                       0xf40e3585u,
                                       0x106aa070u,
                                       0x19a4c116u,
                                       0x1e376c08u,
                                       0x2748774cu,
                                       0x34b0bcb5u,
                                       0x391c0cb3u,
                                       0x4ed8aa4au,
                                       0x5b9cca4fu,
                                       0x682e6ff3u,
                                       0x748f82eeu,
                                       0x78a5636fu,
                                       0x84c87814u,
                                       0x8cc70208u,
                                       0x90befffa4u & 0xffffffffu,
                                       0xa4506cebu,
                                       0xbef9a3f7u,
                                       0xc67178f2u};
    // Fix k[60] exact constant 0x90befffa
    uint32_t kFixed[64];
    std::memcpy(kFixed, k, sizeof(k));
    kFixed[60] = 0x90befffau;

    uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                     0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

    std::vector<uint8_t> msg(input.begin(), input.end());
    const uint64_t bitLen = static_cast<uint64_t>(msg.size()) * 8ull;
    msg.push_back(0x80u);
    while ((msg.size() % 64) != 56)
        msg.push_back(0x00u);
    for (int i = 7; i >= 0; --i)
        msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xffu));

    auto rotr = [](uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); };
    for (size_t offset = 0; offset < msg.size(); offset += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[offset + i * 4]) << 24) |
                   (static_cast<uint32_t>(msg[offset + i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(msg[offset + i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(msg[offset + i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + kFixed[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }
    static constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (int i = 0; i < 8; ++i) {
        for (int shift = 28; shift >= 0; shift -= 4)
            out.push_back(hex[(h[i] >> shift) & 0xfu]);
    }
    return out;
}

void Core() {
    {
        Renderer2D::Context context;
        OrthographicCamera camera(-1, 1, -1, 1);
        context.BeginScene(camera);
        for (int index = 0; index < 1001; ++index)
            context.DrawQuad(Vec2{}, {1, 1}, {1, 1, 1, 1});
        context.EndScene();
        const auto stats = context.GetStats();
        Check(stats.quadCount == 1001 && stats.skippedBatches == 2 && !stats.drawCalls &&
                  !stats.failedBatches,
              "2D staging splits at 6000 vertices and tracks skipped batches");
        context.BeginScene(camera);
        context.DrawQuad(Vec2{}, {1, 1}, {1, 1, 1, 1});
        context.EndScene();
        Check(context.GetStats().quadCount == 1 && context.GetStats().skippedBatches == 1,
              "next scene resets shared vertices and batch counters");
    }
    std::vector<PointLight> candidates(19);
    for (size_t i = 0; i < candidates.size(); ++i)
        candidates[i].position.x = double(100 - i);
    candidates[0].intensity = std::numeric_limits<float>::quiet_NaN();
    candidates[1].radius = 0;
    const auto lights = Renderer3D::SelectPointLights(candidates, {});
    Check(lights.size() == 16 && lights.front().position.x == 82 &&
              lights.back().position.x == 97 && candidates.back().position.x == 82,
          "contribution ordering rejects invalid lights and keeps its input untouched");
    const CameraComponent legacyCamera{true, true, 60.0f, 10.0f};
    Check(Near(legacyCamera.nearClip, .1f) && Near(legacyCamera.farClip, 1000000.0),
          "public CameraComponent preserves four-field aggregate initialization and clip defaults");
    Random first(42), second(42);
    for (int index = 0; index < 32; ++index) {
        const float value = first.Range(-2.0f, 3.0f);
        Check(value >= -2.0f && value < 3.0f && Near(value, second.Range(-2.0f, 3.0f)),
              "deterministic random range");
    }
    Throws([&] { first.Range(2.0f, 1.0f); }, "reversed random range rejected");
    Throws([&] { first.Range(0.0f, std::numeric_limits<float>::infinity()); },
           "non-finite random range rejected");
    Throws(
        [&] { first.Range(-std::numeric_limits<float>::max(), std::numeric_limits<float>::max()); },
        "overflowing random range rejected");
    auto project = [](const Mat4& m, const Vec3& p) {
        const auto& e = m.elements;
        const float z = e[2] * p.x + e[6] * p.y + e[10] * p.z + e[14];
        const float w = e[3] * p.x + e[7] * p.y + e[11] * p.z + e[15];
        return z / w;
    };
    const Mat4 perspective = Mat4::Perspective(ToRadians(60), 1.0f, 0.5f, 50.0f);
    Check(Near(project(perspective, {0, 0, -0.5f}), 0.0f) &&
              Near(project(perspective, {0, 0, -50.0f}), 1.0f),
          "perspective depth maps near/far to Vulkan's 0..1 range");
    const auto largePerspective = Mat4::Perspective(ToRadians(60), 1, 1e20f, 1e21f);
    Check(std::all_of(std::begin(largePerspective.elements), std::end(largePerspective.elements),
                      [](float value) { return std::isfinite(value); }) &&
              Near(project(largePerspective, {0, 0, -1e20f}), 0) &&
              Near(project(largePerspective, {0, 0, -1e21f}), 1),
          "perspective computes large representable clip ranges without overflowing intermediates");
    PerspectiveCamera stablePerspective(ToRadians(60), 1, .1f, 100);
    stablePerspective.SetPosition({2, 3, 4});
    const auto previousProjection = stablePerspective.GetProjectionMatrix();
    const auto previousViewProjection = stablePerspective.GetViewProjectionMatrix();
    const float extremeFar = std::numeric_limits<float>::max();
    const float extremeNear = std::nextafter(extremeFar, 0.0f);
    bool rejectedPerspective = false;
    try {
        stablePerspective.SetPerspective(ToRadians(60), 1, extremeNear, extremeFar);
    } catch (const std::invalid_argument&) {
        rejectedPerspective = true;
    }
    Check(rejectedPerspective, "unrepresentable perspective matrix throws invalid_argument");
    for (size_t index = 0; index < 16; ++index)
        Check(stablePerspective.GetProjectionMatrix().elements[index] ==
                      previousProjection.elements[index] &&
                  stablePerspective.GetViewProjectionMatrix().elements[index] ==
                      previousViewProjection.elements[index],
              "rejected perspective settings preserve the previous projection and camera state");

    const auto unitBasis = [](const Mat4& view) {
        const auto* m = view.elements;
        const Vec3 x{m[0], m[4], m[8]}, y{m[1], m[5], m[9]}, z{m[2], m[6], m[10]};
        return std::abs(x.Dot(x) - 1) < 1e-12 && std::abs(y.Dot(y) - 1) < 1e-12 &&
               std::abs(z.Dot(z) - 1) < 1e-12 && x.Cross(y).Dot(z) > 1 - 1e-12;
    };
    const auto tinyLook = Mat4::LookAt({}, {1e-9, 0, 0}, {0, 1, 0});
    Check(unitBasis(tinyLook) && tinyLook.elements[2] == -1,
          "a nearby target keeps its look direction and an orthonormal view basis");
    Check(unitBasis(Mat4::LookAt({}, {0, 1, 0}, {0, 1, 1e-9})) &&
              unitBasis(Mat4::LookAt({}, {0, 1, 0}, {0, 1, 0})) &&
              unitBasis(Mat4::LookAt({}, {}, {})),
          "nearly parallel, parallel, and degenerate up vectors produce valid view bases");
    constexpr double maxCoordinate = std::numeric_limits<double>::max();
    const auto hugeLook = Mat4::LookAt({}, {maxCoordinate, maxCoordinate, 0}, {0, 0, 1});
    const auto overflowingDelta =
        Mat4::LookAt({-maxCoordinate, 0, 0}, {maxCoordinate, 0, 0}, {0, 1, 0});
    Check(unitBasis(hugeLook) && std::abs(hugeLook.elements[2] + std::sqrt(.5)) < 1e-12 &&
              unitBasis(overflowingDelta) && overflowingDelta.elements[2] == -1 &&
              overflowingDelta.elements[14] == -maxCoordinate,
          "view orientation avoids length and subtraction overflow for finite positions");

    PerspectiveCamera defaultCamera;
    Check(
        defaultCamera.GetViewMatrix().TransformPoint(defaultCamera.GetPosition()).Dot({0, 0, 1}) ==
                0 &&
            defaultCamera.GetViewMatrix().elements[14] == -5,
        "default camera view matches its initial eye position");
    stablePerspective.SetTarget({4, 5, 1});
    const auto savedView = stablePerspective.GetViewMatrix();
    const auto savedViewProjection = stablePerspective.GetViewProjectionMatrix();
    const auto savedPosition = stablePerspective.GetPosition();
    const auto savedTarget = stablePerspective.GetTarget();
    constexpr double nanCoordinate = std::numeric_limits<double>::quiet_NaN();
    Throws([&] { stablePerspective.SetPosition({nanCoordinate, 0, 0}); }, "invalid eye rejected");
    Throws([&] { stablePerspective.SetTarget({0, nanCoordinate, 0}); }, "invalid target rejected");
    Throws([&] { stablePerspective.SetUp({0, 1, nanCoordinate}); }, "invalid camera up rejected");
    const auto sameMatrix = [](const Mat4& a, const Mat4& b) {
        return std::equal(std::begin(a.elements), std::end(a.elements), std::begin(b.elements));
    };
    const auto positionChange = savedPosition - stablePerspective.GetPosition();
    const auto targetChange = savedTarget - stablePerspective.GetTarget();
    Check(sameMatrix(savedView, stablePerspective.GetViewMatrix()) &&
              sameMatrix(savedViewProjection, stablePerspective.GetViewProjectionMatrix()) &&
              positionChange.Dot(positionChange) == 0 && targetChange.Dot(targetChange) == 0,
          "rejected camera poses leave valid view state intact");
    defaultCamera.SetPosition({maxCoordinate * .25, 0, 5});
    defaultCamera.SetTarget({maxCoordinate * .25, 0, 0});
    const auto savedLargeViewProjection = defaultCamera.GetViewProjectionMatrix();
    Throws([&] { defaultCamera.SetPerspective(ToRadians(60), 1e-10, .1, 100); },
           "unrepresentable combined view-projection rejected");
    Check(sameMatrix(defaultCamera.GetProjectionMatrix(), Mat4::Identity()) &&
              sameMatrix(defaultCamera.GetViewProjectionMatrix(), savedLargeViewProjection),
          "unrepresentable combined projection leaves the prior projection intact");

    const Mat4 ortho = Mat4::Orthographic(-1, 1, -1, 1, -1, 1);
    Check(Near(project(ortho, {0, 0, 1}), 0.0f) && Near(project(ortho, {0, 0, -1}), 1.0f),
          "orthographic depth maps into Vulkan's 0..1 range");
    static_assert(!std::is_move_constructible_v<Window>);
    static_assert(!std::is_move_constructible_v<GpuDevice>);
    GpuDevice uninitializedGpu;
    Check(uninitializedGpu.BeginFrame() == GpuDevice::FrameStart::Error,
          "uninitialized GPU frame rejected");
    Check(!uninitializedGpu.Clear(0, 0, 0, 1), "uninitialized GPU clear rejected");
    Check(!uninitializedGpu.EndFrame(), "uninitialized GPU submission rejected");
    Timer timer;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    Check(timer.ElapsedSeconds() > 0, "timer");
    SDL_Delay(20);
    timer.Reset();
    const auto beforeQuit = timer.ElapsedMilliseconds();
    SDL_Quit();
    const auto afterQuit = timer.ElapsedMilliseconds();
    Check(afterQuit >= beforeQuit && afterQuit < beforeQuit + 5000,
          "timer continues across an SDL shutdown without wrapping");
    Check(Near(Vec3(1, 0, 0).Cross({0, 1, 0}).z, 1), "cross product");
    WindowCloseEvent event;
    EventDispatcher dispatcher(event);
    dispatcher.Dispatch<WindowCloseEvent>([](auto&) { return true; });
    dispatcher.Dispatch<WindowCloseEvent>([](auto&) { return false; });
    Check(event.Handled, "handled event cannot be cleared");
    OrthographicCamera camera(-1, 1, -1, 1);
    camera.SetPosition({2, 3, 0});
    camera.SetRotation(0.7f);
    auto identity = camera.GetViewMatrix() * (Mat4::Translate({2, 3, 0}) * Mat4::RotateZ(0.7f));
    for (int i = 0; i < 16; ++i)
        Check(Near(identity.elements[i], i % 5 == 0 ? 1.0f : 0.0f), "camera inverse");
    TransformComponent transform;
    transform.rotation.x = ToRadians(90);
    Check(Near(transform.GetTransform().elements[6], 1), "X rotation");
    transform.rotation = {0, ToRadians(90), 0};
    Check(Near(transform.GetTransform().elements[2], -1), "Y rotation");
    const auto orientation = [](Vec3 rotation) {
        return Mat4::RotateZ(rotation.z) * Mat4::RotateY(rotation.y) * Mat4::RotateX(rotation.x);
    };
    const auto sameRotation = [](const Mat4& a, const Mat4& b) {
        return std::equal(std::begin(a.elements), std::end(a.elements), std::begin(b.elements),
                          [](double x, double y) { return std::abs(x - y) < 5e-8; });
    };
    constexpr double pi = std::numbers::pi;
    const Vec3 base{.23, -.015, -.4}, reference{0, 0, .25};
    const auto compositionBase = orientation(base);
    for (const double sign : {-1., 1.}) {
        for (const double offset : {-1e-7, -1e-9, 0., 1e-9, 1e-7}) {
            const Vec3 pose{.4, sign * pi / 2 + offset, .9};
            const auto expected = orientation(pose);
            Check(
                sameRotation(orientation(SlerpRotation(pose, pose, .5)), expected),
                "identical tilted orientations are unchanged around both 90-degree singularities");
            Check(sameRotation(orientation(AdditiveRotation(base, {}, pose, 1)),
                               compositionBase * expected),
                  "full-weight additive rotation preserves tilted orientations at 90 degrees");
            Check(sameRotation(orientation(SlerpRotation({}, pose, 1)), expected) &&
                      sameRotation(orientation(SlerpRotation(pose, {}, 0)), expected),
                  "rotation interpolation preserves both singular endpoints");
        }
        const Vec3 before{.4, sign * pi / 2 - .02, .9};
        const Vec3 after{.4, sign * pi / 2 + .02, .9};
        Check(sameRotation(orientation(SlerpRotation(before, after, .5)),
                           orientation({.4, sign * pi / 2, .9})),
              "interpolation crosses a tilted 90-degree orientation continuously");
    }
    Check(sameRotation(orientation(SlerpRotation({0, 0, pi - .1}, {0, 0, -pi + .1}, .5)),
                       Mat4::RotateZ(pi)),
          "rotation interpolation takes the shortest path across the 180-degree wrap");
    Check(sameRotation(orientation(SlerpRotation(base, {base.x, base.y, base.z + 2 * pi}, .5)),
                       compositionBase),
          "opposite quaternion signs for the same orientation interpolate without cancellation");
    const Vec3 additiveValue{0, 0, reference.z + 1.2};
    Check(sameRotation(orientation(AdditiveRotation(base, reference, additiveValue, .5)),
                       compositionBase * Mat4::RotateZ(.6)) &&
              sameRotation(orientation(AdditiveRotation(base, reference, additiveValue, 0)),
                           compositionBase),
          "additive rotation preserves the base and scales the difference from its reference");
    AnimationClip clip;
    clip.duration = 2;
    clip.loop = false;
    clip.AddKeyframe({1, {10, 0, 0}});
    clip.AddKeyframe({0, {0, 0, 0}});
    Check(Near(clip.Sample(0.5f).position.x, 5), "animation sorted interpolation");
    Check(Near(clip.Sample(1.5f).position.x, 10), "animation last frame held");
    clip.AddKeyframe({1, {20, 0, 0}});
    Check(clip.keyframes.size() == 2 && Near(clip.Sample(1).position.x, 20),
          "duplicate animation time");
    clip.loop = true;
    Check(Near(clip.Sample(-0.5f).position.x, 20), "negative animation time");
    // Bug 3 Regression Test: NaN & Inf safety, factor clamping, and looping precision
    const auto nanSample = clip.Sample(std::numeric_limits<float>::quiet_NaN());
    Check(std::isfinite(nanSample.position.x), "animation sample with NaN returns finite position");
    const auto infSample = clip.Sample(std::numeric_limits<float>::infinity());
    Check(std::isfinite(infSample.position.x),
          "animation sample with infinity returns finite position");
    clip.loop = false;
    const auto clampedSample = clip.Sample(100.0f);
    Check(Near(clampedSample.position.x, 20.0f),
          "animation factor clamped at end without extrapolation");
    clip.loop = true;
    double animTime = 0.0;
    TransformComponent animTransform;
    for (int step = 0; step < 1000; ++step) {
        AnimationEngine::UpdateClip(clip, animTime, 0.016f, animTransform);
    }
    Check(animTime >= 0.0f && animTime <= clip.duration,
          "animation update loop keeps time wrapped and bounded");
    Throws([&] { clip.AddKeyframe({-1}); }, "invalid keyframe rejected");
    PhysicsEngine::Init();
    PhysicsEngine::SetGravity2D({2, -3});
    PhysicsEngine::SetGravity2D({std::numeric_limits<float>::quiet_NaN(), 0});
    Check(Near(PhysicsEngine::GetGravity2D().x, 2) && Near(PhysicsEngine::GetGravity2D().y, -3),
          "invalid 2D gravity preserves the configured Jolt gravity");
    PhysicsEngine::SetGravity3D({1, -2, 3});
    PhysicsEngine::SetGravity3D({0, std::numeric_limits<float>::infinity(), 0});
    Check(Near(PhysicsEngine::GetGravity3D().y, -2),
          "invalid 3D gravity preserves the configured Jolt gravity");
    PhysicsEngine::Shutdown();
    Check(!Input::IsMouseButtonPressed(0) && !Input::IsMouseButtonPressed(33),
          "invalid mouse buttons");
    Check(!Input::IsGamepadButtonPressed(static_cast<LuxGamepadButton>(-1)),
          "invalid gamepad button");
}

void Physics2D() {
    PhysicsEngine::Init();
    PhysicsEngine::SetGravity2D({0, -9.81f});
    Files files;
    {
        Scene scene;
        auto floor = scene.CreateEntity("floor");
        floor.GetComponent<TransformComponent>().position = {0, -0.5f, 0};
        floor.AddComponent<BoxCollider2DComponent>().size = {20, 1};
        auto falling = scene.CreateEntity("falling");
        falling.GetComponent<TransformComponent>().position = {0, 2.5f, 7};
        falling.AddComponent<Rigidbody2DComponent>();
        falling.AddComponent<BoxCollider2DComponent>();
        const auto initial = falling.GetComponent<TransformComponent>().position;
        scene.OnUpdate(-1);
        Check(Near(falling.GetComponent<TransformComponent>().position.y, initial.y),
              "invalid scene timestep ignored");
        bool contact = false;
        for (int i = 0; i < 180; ++i) {
            scene.OnUpdate(1.0 / 60.0);
            for (const auto& event : scene.GetCollisionEvents2D()) {
                if ((event.entityA == floor.GetId() && event.entityB == falling.GetId()) ||
                    (event.entityB == floor.GetId() && event.entityA == falling.GetId())) {
                    Check(!event.isTrigger, "solid contact is not a trigger");
                    contact = true;
                }
            }
        }
        const auto& transform = falling.GetComponent<TransformComponent>();
        const auto& body = falling.GetComponent<Rigidbody2DComponent>();
        Check(contact, "static collider receives falling body contact");
        Check(transform.position.y > 0.4f && transform.position.y < 0.65f,
              "Jolt body rests on static floor");
        Check(Near(transform.position.z, 7), "2D physics preserves Z position");
        Check(body.isGrounded && std::abs(body.velocity.y) < 0.2f,
              "resting body reports grounded state");
        falling.GetComponent<TransformComponent>().position.y = 3;
        for (int i = 0; i < 30; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(falling.GetComponent<TransformComponent>().position.y < 2.5f,
              "teleported sleeping body falls again");

        Scene replacement;
        Check(replacement.Serialize(files.Path("empty-physics.lux")),
              "empty replacement scene saved");
        Check(scene.Deserialize(files.Path("empty-physics.lux")), "active physics scene reloads");
        Check(!floor.IsValid() && !falling.IsValid() && scene.GetEntityCount() == 0,
              "reload removes old physics entities");
        Check(scene.GetCollisionEvents2D().empty(), "reload clears contact events");
        auto afterReload = scene.CreateEntity("after reload");
        afterReload.GetComponent<TransformComponent>().position = {0, 1, 0};
        afterReload.AddComponent<Rigidbody2DComponent>();
        afterReload.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 90; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(afterReload.GetComponent<TransformComponent>().position.y < -2,
              "reloaded scene has no old floor body");
    }
    {
        Scene scene;
        auto floor = scene.CreateEntity("removable floor");
        floor.GetComponent<TransformComponent>().position = {0, -0.5f, 0};
        floor.AddComponent<BoxCollider2DComponent>().size = {20, 1};
        scene.OnUpdate(1.0 / 60.0);
        scene.DestroyEntity(floor);
        auto faller = scene.CreateEntity("after deletion");
        faller.GetComponent<TransformComponent>().position = {0, 1, 0};
        faller.AddComponent<Rigidbody2DComponent>();
        faller.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 90; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(faller.GetComponent<TransformComponent>().position.y < -2,
              "deleted collider no longer blocks bodies");
    }
    {
        Scene scene;
        auto floor = scene.CreateEntity("floor with removable collider");
        floor.GetComponent<TransformComponent>().position = {0, -0.5f, 0};
        floor.AddComponent<BoxCollider2DComponent>().size = {20, 1};
        auto faller = scene.CreateEntity("body above removable collider");
        faller.GetComponent<TransformComponent>().position = {0, 1, 0};
        faller.AddComponent<Rigidbody2DComponent>();
        faller.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 90; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(faller.GetComponent<Rigidbody2DComponent>().isGrounded,
              "body rests before collider removal");
        floor.RemoveComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 90; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(faller.GetComponent<TransformComponent>().position.y < -2,
              "removed collider no longer blocks bodies");
    }
    {
        Scene scene;
        auto floor = scene.CreateEntity("movable floor");
        floor.GetComponent<TransformComponent>().position = {0, -0.5f, 0};
        floor.AddComponent<BoxCollider2DComponent>().size = {20, 1};
        auto sleeper = scene.CreateEntity("body on movable floor");
        sleeper.GetComponent<TransformComponent>().position = {0, 1, 0};
        sleeper.AddComponent<Rigidbody2DComponent>();
        sleeper.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 180; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(sleeper.GetComponent<Rigidbody2DComponent>().isGrounded,
              "body rests before floor moves");
        floor.GetComponent<TransformComponent>().position.y = -10.5f;
        for (int i = 0; i < 60; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(sleeper.GetComponent<TransformComponent>().position.y < -2,
              "moving a static floor wakes its resting body");
    }
    {
        Scene scene;
        auto body = scene.CreateEntity("invalid mass and size");
        body.GetComponent<TransformComponent>().position = {0, 3, 0};
        auto& rigidbody = body.AddComponent<Rigidbody2DComponent>();
        auto& collider = body.AddComponent<BoxCollider2DComponent>();
        rigidbody.mass = std::numeric_limits<float>::denorm_min();
        scene.OnUpdate(1.0 / 60.0);
        Check(Near(body.GetComponent<TransformComponent>().position.y, 3),
              "subnormal mass is ignored safely");
        rigidbody.mass = std::numeric_limits<float>::max();
        scene.OnUpdate(1.0 / 60.0);
        Check(Near(body.GetComponent<TransformComponent>().position.y, 3),
              "overflowing density is ignored safely");
        rigidbody.mass = 1;
        const double invalidSize = PhysicsWorld::MinBodyExtent * .5;
        collider.size = {invalidSize, invalidSize};
        scene.OnUpdate(1.0 / 60.0);
        Check(Near(body.GetComponent<TransformComponent>().position.y, 3),
              "collider below the minimum world extent is ignored safely");
        for (const double size : {PhysicsWorld::MinBodyExtent, .001, 1.}) {
            collider.size = {size, size};
            const double previousY = body.GetComponent<TransformComponent>().position.y;
            scene.OnUpdate(1.0 / 60.0);
            Check(body.GetComponent<TransformComponent>().position.y < previousY,
                  "valid collider at or above the minimum extent resumes simulation");
        }
    }
    {
        PhysicsEngine::SetGravity2D({0, 0});
        Scene scene;
        auto entity = scene.CreateEntity("small body with distant collider center");
        auto& transform = entity.GetComponent<TransformComponent>();
        transform.position = {10, -5, 7};
        transform.rotation.z = ToRadians(45);
        entity.AddComponent<Rigidbody2DComponent>().mass = 0.001f;
        auto& collider = entity.AddComponent<BoxCollider2DComponent>();
        collider.size = {0.02f, 0.02f};
        collider.offset = {10'000, 10'000};
        scene.OnUpdate(1.0 / 60.0);
        Check(std::abs(transform.position.x - 10) < 0.02f &&
                  std::abs(transform.position.y + 5) < 0.02f,
              "large rotated collider offset preserves entity origin");
        Check(Near(transform.position.z, 7), "offset body preserves Z position");
        transform.rotation.z = ToRadians(20);
        scene.OnUpdate(1.0 / 60.0);
        Check(std::abs(transform.position.x - 10) < 0.02f &&
                  std::abs(transform.position.y + 5) < 0.02f,
              "changing rotation recomputes collider center without moving entity origin");
        entity.GetComponent<Rigidbody2DComponent>().velocity = {2, 0};
        for (int i = 0; i < 60; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(std::abs(transform.position.x - 12) < 0.05f &&
                  std::abs(transform.position.y + 5) < 0.02f,
              "offset body motion synchronizes back to entity position");
        PhysicsEngine::SetGravity2D({0, -9.81f});
    }
    {
        Scene groundedScene;
        auto floor = groundedScene.CreateEntity("scene A floor");
        floor.GetComponent<TransformComponent>().position = {0, -0.5f, 0};
        floor.AddComponent<BoxCollider2DComponent>().size = {20, 1};
        auto grounded = groundedScene.CreateEntity("scene A body");
        grounded.GetComponent<TransformComponent>().position = {0, 1, 0};
        grounded.AddComponent<Rigidbody2DComponent>();
        grounded.AddComponent<BoxCollider2DComponent>();
        Scene fallingScene;
        auto independent = fallingScene.CreateEntity("scene B body");
        independent.GetComponent<TransformComponent>().position = {0, 1, 0};
        independent.AddComponent<Rigidbody2DComponent>();
        independent.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 90; ++i) {
            groundedScene.OnUpdate(1.0 / 60.0);
            fallingScene.OnUpdate(1.0 / 60.0);
            Check(fallingScene.GetCollisionEvents2D().empty(),
                  "independent scene has no foreign contacts");
        }
        Check(grounded.GetComponent<TransformComponent>().position.y > 0.4f,
              "scene A body rests on its floor");
        Check(independent.GetComponent<TransformComponent>().position.y < -2,
              "scene B body has no scene A floor");
    }
    {
        Scene scene;
        auto suspended = scene.CreateEntity("sleeping body with gravity scale");
        suspended.GetComponent<TransformComponent>().position = {0, 3, 0};
        suspended.AddComponent<Rigidbody2DComponent>().gravityScale = 0;
        suspended.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 120; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(Near(suspended.GetComponent<TransformComponent>().position.y, 3),
              "zero gravity scale keeps body suspended");
        suspended.GetComponent<Rigidbody2DComponent>().gravityScale = 1;
        for (int i = 0; i < 30; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(suspended.GetComponent<TransformComponent>().position.y < 2.5f,
              "gravity scale change wakes sleeping body");
    }
    {
        Scene scene;
        auto mover = scene.CreateEntity("kinematic");
        mover.GetComponent<TransformComponent>().position = {0, 3, 0};
        auto& body = mover.AddComponent<Rigidbody2DComponent>();
        body.type = BodyType::Kinematic;
        body.velocity = {3, 0};
        mover.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 60; ++i)
            scene.OnUpdate(1.0 / 60.0);
        const auto position = mover.GetComponent<TransformComponent>().position;
        Check(std::abs(position.x - 3.0f) < 0.1f && Near(position.y, 3),
              "kinematic body ignores gravity");
    }
    {
        Scene scene;
        auto entity = scene.CreateEntity("3D body with 2D collider");
        entity.GetComponent<TransformComponent>().position = {0, 3, 0};
        entity.AddComponent<BoxCollider2DComponent>();
        entity.AddComponent<BoxCollider3DComponent>();
        entity.AddComponent<Rigidbody3DComponent>().velocity = {1, 0, 2};
        scene.OnUpdate(0.1);
        const auto position = entity.GetComponent<TransformComponent>().position;
        Check(Near(position.x, 0.1f) && position.y < 3 && Near(position.z, 0.2f),
              "3D physics updates body with 2D collider but no 2D rigidbody");
    }
    PhysicsEngine::SetGravity2D({0, 0});
    {
        Scene scene;
        auto mover = scene.CreateEntity("velocity edited at runtime");
        mover.AddComponent<Rigidbody2DComponent>();
        mover.AddComponent<BoxCollider2DComponent>();
        scene.OnUpdate(1.0 / 60.0);
        mover.GetComponent<Rigidbody2DComponent>().velocity = {2, 0};
        for (int i = 0; i < 60; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(std::abs(mover.GetComponent<TransformComponent>().position.x - 2.0f) < 0.1f,
              "runtime velocity change reaches Jolt body");
        const float positionBeforeRemoval = mover.GetComponent<TransformComponent>().position.x;
        mover.RemoveComponent<Rigidbody2DComponent>();
        for (int i = 0; i < 60; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(Near(mover.GetComponent<TransformComponent>().position.x, positionBeforeRemoval),
              "removing rigidbody leaves a static collider");
    }
    {
        Scene scene;
        auto trigger = scene.CreateEntity("trigger");
        trigger.AddComponent<BoxCollider2DComponent>().isTrigger = true;
        auto mover = scene.CreateEntity("passing body");
        mover.GetComponent<TransformComponent>().position = {-3, 0, 0};
        mover.AddComponent<Rigidbody2DComponent>().velocity = {4, 0};
        mover.AddComponent<BoxCollider2DComponent>().size = {0.5f, 0.5f};
        int triggerBegins = 0;
        for (int i = 0; i < 90; ++i) {
            scene.OnUpdate(1.0 / 60.0);
            for (const auto& event : scene.GetCollisionEvents2D()) {
                if ((event.entityA == trigger.GetId() && event.entityB == mover.GetId()) ||
                    (event.entityB == trigger.GetId() && event.entityA == mover.GetId())) {
                    Check(event.isTrigger, "sensor contact is marked as trigger");
                    ++triggerBegins;
                }
            }
        }
        Check(triggerBegins == 1, "sensor reports one begin contact");
        Check(mover.GetComponent<TransformComponent>().position.x > 1,
              "trigger does not block movement");
        Check(scene.GetCollisionEvents2D().empty(), "begin contacts clear on later steps");
    }
    {
        Scene scene;
        auto suspended = scene.CreateEntity("sleeping body before world gravity change");
        suspended.GetComponent<TransformComponent>().position = {0, 3, 0};
        suspended.AddComponent<Rigidbody2DComponent>();
        suspended.AddComponent<BoxCollider2DComponent>();
        for (int i = 0; i < 120; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(Near(suspended.GetComponent<TransformComponent>().position.y, 3),
              "zero world gravity keeps body suspended");
        PhysicsEngine::SetGravity2D({0, -9.81f});
        for (int i = 0; i < 30; ++i)
            scene.OnUpdate(1.0 / 60.0);
        Check(suspended.GetComponent<TransformComponent>().position.y < 2.5f,
              "world gravity change wakes sleeping body");
    }
    {
        // Bug 1 Regression Test: Destroying an entity involved in collision A must NOT drop
        // collision events for pair B
        Scene scene;
        auto a1 = scene.CreateEntity("pairA_1");
        a1.GetComponent<TransformComponent>().position = {0, 0, 0};
        a1.AddComponent<Rigidbody2DComponent>();
        a1.AddComponent<BoxCollider2DComponent>().isTrigger = true;

        auto a2 = scene.CreateEntity("pairA_2");
        a2.GetComponent<TransformComponent>().position = {0, 0, 0};
        a2.AddComponent<Rigidbody2DComponent>();
        a2.AddComponent<BoxCollider2DComponent>().isTrigger = true;

        auto b1 = scene.CreateEntity("pairB_1");
        b1.GetComponent<TransformComponent>().position = {10, 0, 0};
        b1.AddComponent<Rigidbody2DComponent>();
        b1.AddComponent<BoxCollider2DComponent>().isTrigger = true;

        auto b2 = scene.CreateEntity("pairB_2");
        b2.GetComponent<TransformComponent>().position = {10, 0, 0};
        b2.AddComponent<Rigidbody2DComponent>();
        b2.AddComponent<BoxCollider2DComponent>().isTrigger = true;

        scene.OnUpdate(1.0 / 60.0);
        Check(scene.GetCollisionEvents2D().size() == 2,
              "both simultaneous collision pairs registered");

        // Destroy entity a1 from pair A; pair B's event must remain completely intact!
        scene.DestroyEntity(a1);
        const auto& remaining = scene.GetCollisionEvents2D();
        Check(remaining.size() == 1, "destroying entity A removes only pair A event");
        Check((remaining[0].entityA == b1.GetId() && remaining[0].entityB == b2.GetId()) ||
                  (remaining[0].entityA == b2.GetId() && remaining[0].entityB == b1.GetId()),
              "pair B collision event strictly preserved");
    }
    PhysicsEngine::Shutdown();
}

void Scenes() {
    Scene scene;
    auto a = scene.CreateEntity("a"), b = scene.CreateEntity("b");

    struct Custom {
        int value = 7;
    };

    a.AddComponent<Custom>();
    a.AddComponent<Rigidbody2DComponent>();
    scene.DestroyEntity(a);
    Check(!a.IsValid() && !a.HasComponent<Custom>() && !a.HasComponent<Rigidbody2DComponent>(),
          "destroy all components");
    Check(a.TryGetComponent<Custom>() == nullptr, "stale entity lookup is safe");
    scene.DestroyEntity(a);
    Check(scene.GetEntityCount() == 1 && b.IsValid(), "double destruction");
    Scene foreign;
    auto wrong = foreign.CreateEntity();
    scene.DestroyEntity(wrong);
    Check(b.HasComponent<TagComponent>() && scene.GetEntityCount() == 1, "foreign scene protected");
    const Scene& view = scene;
    Throws([&] { view.GetComponent<SpriteRendererComponent>(b.GetId()); },
           "const missing component throws");
    Check(!b.HasComponent<SpriteRendererComponent>(), "query never inserts");
    Check(b.TryGetComponent<SpriteRendererComponent>() == nullptr &&
              view.TryGetComponent<SpriteRendererComponent>(b.GetId()) == nullptr,
          "missing component lookup is safe");
    Check(b.TryGetComponent<TagComponent>() != nullptr &&
              view.TryGetComponent<TagComponent>(b.GetId()) != nullptr,
          "present component lookup returns value");
    Throws([&] { scene.RemoveComponent<TagComponent>(a.GetId()); },
           "stale direct component removal rejected");
    Throws([&] { a.GetComponent<TagComponent>(); }, "stale entity throws");
    Throws([&] { b.AddComponent<TagComponent>(); }, "duplicate component throws");
    Entity orphan;
    {
        Scene shortLived;
        orphan = shortLived.CreateEntity();
    }
    Check(!orphan.IsValid() && !orphan.HasComponent<TagComponent>(), "scene lifetime tracked");
    {
        // Bug 2 Regression Test: Oversized or malformed TilemapComponent must not cause DoS loop in
        // OnRender
        Scene tileScene;
        auto tileEntity = tileScene.CreateEntity("hugeTilemap");
        auto& tm = tileEntity.AddComponent<TilemapComponent>();
        tm.width = 100000;
        tm.height = 100000;
        tm.tileSize = 1.0f;
        // OnRender should immediately reject this tilemap safely without running 10 billion loop
        // iterations
        tileScene.OnRender();
        Check(tileEntity.IsValid(), "oversized tilemap handled safely in OnRender");
    }
    Files files;
    auto persistent = scene.CreateEntity("spaces and \"quotes\"");
    persistent.GetComponent<TransformComponent>().position = {1.25f, 2, 3};
    persistent.AddComponent<Rigidbody2DComponent>().velocity = {4, 5};
    persistent.AddComponent<BoxCollider3DComponent>();
    persistent.AddComponent<SpriteRendererComponent>().color = {0.2f, 0.4f, 0.6f, 1};
    Check(scene.Serialize(files.Path("scene.lux")), "serialize");
    Check(scene.Deserialize(files.Path("scene.lux")), "deserialize");
    Check(!persistent.IsValid() && !b.IsValid() && scene.GetEntityCount() == 2,
          "load invalidates old handles");
    auto restored = scene.GetEntities();
    Check(restored[1].GetComponent<TagComponent>().tag == "spaces and \"quotes\"", "loaded name");
    Check(Near(restored[1].GetComponent<TransformComponent>().position.x, 1.25f),
          "loaded transform");
    Check(Near(restored[1].GetComponent<Rigidbody2DComponent>().velocity.x, 4), "loaded physics");
    Check(scene.Serialize(files.Path("roundtrip.lux")), "reserialize");
    auto bytes = [](const std::string& path) {
        std::ifstream in(path);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    Check(bytes(files.Path("scene.lux")) == bytes(files.Path("roundtrip.lux")),
          "component roundtrip");
    files.Text("bad.lux", "LuxEngineScene 1 1\n1 \"partial\"\n");
    Check(!scene.Deserialize(files.Path("bad.lux")) && scene.GetEntityCount() == 2,
          "failed load is transactional");
    auto custom = scene.CreateEntity();
    custom.AddComponent<Custom>();
    Check(!scene.Serialize(files.Path("unsupported.lux")),
          "custom components never silently discarded");

    // --- Data Safety & Serialization Reliability Verification ---
    {
        scene.DestroyEntity(custom);

        // 1. Normal save to new file
        const std::string newScenePath = files.Path("safe_new.lux");
        Check(scene.Serialize(newScenePath), "normal save to new file");
        Check(std::filesystem::exists(newScenePath), "new scene file created on disk");

        // 2. Overwrite existing file
        const std::string originalContent = bytes(newScenePath);
        Check(!originalContent.empty(), "original scene content non-empty");
        auto added = scene.CreateEntity("added_entity");
        Check(scene.Serialize(newScenePath), "overwrite existing scene file");
        const std::string updatedContent = bytes(newScenePath);
        Check(updatedContent != originalContent, "content updated after overwrite");
        scene.DestroyEntity(added);

        // 3. Invalid directory / empty path failure
        const std::string nonExistentDirPath = files.Path("non_existent_folder/sub/scene.lux");
        Check(!scene.Serialize(nonExistentDirPath), "save to non-existent directory fails safely");
        Check(!scene.Serialize(""), "empty path fails safely");

        auto invalidSprite = scene.CreateEntity("invalid sprite atlas");
        invalidSprite.AddComponent<SpriteRendererComponent>().columns = 0;
        Scene retainedScene;
        Check(!scene.Serialize(newScenePath) && bytes(newScenePath) == updatedContent &&
                  retainedScene.Deserialize(newScenePath),
              "invalid sprite grid cannot overwrite a readable scene file");
        scene.DestroyEntity(invalidSprite);

        auto invalidAnimator = scene.CreateEntity("invalid animator parameter");
        auto& animator = invalidAnimator.AddComponent<AnimatorComponent>();
        animator.parameters = {
            {"Speed", AnimationParameterType::Float, std::numeric_limits<double>::quiet_NaN()}};
        Check(!scene.Serialize(newScenePath) && bytes(newScenePath) == updatedContent &&
                  retainedScene.Deserialize(newScenePath),
              "non-finite animator parameters cannot overwrite a readable scene file");
        scene.DestroyEntity(invalidAnimator);

        // 4. Failed save with unsupported component leaves original completely untouched
        {
            auto invalidEnt = scene.CreateEntity("temp_unsupported");
            invalidEnt.AddComponent<Custom>();
            const std::string beforeAttempt = bytes(newScenePath);
            Check(!scene.Serialize(newScenePath), "unsupported component save fails");
            Check(Scene::GetLastSaveError().find("Custom") != std::string::npos,
                  "save diagnostic identifies the unsupported component");
            const auto originalError = Scene::GetLastSaveError();
            std::thread other([] {
                Scene another;
                another.Serialize("");
            });
            other.join();
            Check(Scene::GetLastSaveError() == originalError,
                  "save errors are local to the caller");
            const std::string afterAttempt = bytes(newScenePath);
            Check(beforeAttempt == afterAttempt,
                  "original scene file preserved 100% on failed save");
            scene.DestroyEntity(invalidEnt);
        }

#ifdef _WIN32
        // 5. Target file locked exclusively (Windows Win32 file lock / sharing violation 32)
        {
            const std::string lockedPath = files.Path("locked_scene.lux");
            Check(scene.Serialize(lockedPath), "initial save before lock");
            const std::string beforeLockSha = Sha256Hex(bytes(lockedPath));

            HANDLE hFile = CreateFileA(lockedPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            Check(hFile != INVALID_HANDLE_VALUE, "lock handle opened");
            auto lockMod = scene.CreateEntity("modified_while_locked");
            Check(!scene.Serialize(lockedPath), "save to exclusively locked file fails safely");
            Check(Scene::GetLastSaveError().find("Win32 error 32") != std::string::npos,
                  "locked file reports Win32 error 32 (ERROR_SHARING_VIOLATION)");
            CloseHandle(hFile);
            scene.DestroyEntity(lockMod);

            Check(Sha256Hex(bytes(lockedPath)) == beforeLockSha,
                  "original scene SHA256 preserved when target is locked");
        }
#endif

        // 6. Normal save 100 iterations with SHA-256 verification
        {
            const std::string rapidPath = files.Path("rapid_save_100.lux");
            std::string expectedMem;
            Check(scene.SerializeToString(expectedMem), "expected serialized string");
            const std::string expectedSha = Sha256Hex(expectedMem);
            for (int i = 0; i < 100; ++i) {
                Check(scene.Serialize(rapidPath), "100x consecutive atomic save");
            }
            Check(Sha256Hex(bytes(rapidPath)) == expectedSha,
                  "100x consecutive save SHA256 matches exactly");
        }

        // 7. Concurrent multi-threaded saves to the same target and separate targets
        {
            const std::string concurrentPath = files.Path("concurrent_save.lux");
            Check(scene.Serialize(concurrentPath), "initial concurrent target");
            std::vector<std::thread> workers;
            std::atomic<int> successes{0};
            for (int t = 0; t < 8; ++t) {
                workers.emplace_back([&, t] {
                    Scene localScene;
                    auto ent = localScene.CreateEntity("worker_" + std::to_string(t));
                    ent.GetComponent<TransformComponent>().position = {static_cast<float>(t), 1.0f,
                                                                       2.0f};
                    for (int iter = 0; iter < 10; ++iter) {
                        if (localScene.Serialize(concurrentPath))
                            ++successes;
                    }
                });
            }
            for (auto& w : workers)
                w.join();
            Check(successes.load() > 0, "concurrent saves completed");
            Scene verifyConcurrent;
            Check(verifyConcurrent.Deserialize(concurrentPath) &&
                      verifyConcurrent.GetEntityCount() == 1,
                  "concurrently saved file is never torn or corrupted");
        }

        // 8. Fault Injection: TempWriteFailure, DiskFull, ReplaceAccessDenied,
        // ReplaceFailedAfterBackup
        {
            const std::string faultPath = files.Path("fault_atomic.lux");
            Check(scene.Serialize(faultPath), "baseline save before fault injection");
            const std::string baselineSha = Sha256Hex(bytes(faultPath));

            auto dirtyEnt = scene.CreateEntity("uncommitted_dirty_entity");
            dirtyEnt.GetComponent<TransformComponent>().position = {99.0f, 88.0f, 77.0f};

            LuxEngine::Testing::InjectSaveFault(LuxEngine::Testing::SaveFault::TempWriteFailure);
            Check(!scene.Serialize(faultPath), "TempWriteFailure fault rejected");
            Check(Scene::GetLastSaveError().find("Win32 error 5") != std::string::npos,
                  "TempWriteFailure reports error code");
            Check(Sha256Hex(bytes(faultPath)) == baselineSha,
                  "original SHA256 preserved on TempWriteFailure");

            LuxEngine::Testing::InjectSaveFault(LuxEngine::Testing::SaveFault::DiskFull);
            Check(!scene.Serialize(faultPath), "DiskFull fault rejected");
            Check(Scene::GetLastSaveError().find("disk full") != std::string::npos,
                  "DiskFull reports the write failure");
#ifdef _WIN32
            Check(Scene::GetLastSaveError().find("112") != std::string::npos,
                  "DiskFull reports ERROR_DISK_FULL (112)");
#endif
            Check(Sha256Hex(bytes(faultPath)) == baselineSha,
                  "original SHA256 preserved on DiskFull");

            LuxEngine::Testing::InjectSaveFault(LuxEngine::Testing::SaveFault::ReplaceAccessDenied);
            Check(!scene.Serialize(faultPath), "ReplaceAccessDenied fault rejected");
#ifdef _WIN32
            Check(Scene::GetLastSaveError().find("Win32 error 5") != std::string::npos,
                  "ReplaceAccessDenied reports ERROR_ACCESS_DENIED (5)");
#else
            Check(Scene::GetLastSaveError().find("access denied") != std::string::npos,
                  "ReplaceAccessDenied reports the replacement failure");
#endif
            Check(Sha256Hex(bytes(faultPath)) == baselineSha,
                  "original SHA256 preserved on ReplaceAccessDenied");

#ifdef _WIN32
            // Backup staging and its failure modes belong to the ReplaceFileW implementation.
            LuxEngine::Testing::InjectSaveFault(
                LuxEngine::Testing::SaveFault::ReplaceFailedAfterBackup);
            Check(!scene.Serialize(faultPath), "ReplaceFailedAfterBackup fault rejected");
            Check(Scene::GetLastSaveError().find("1177") != std::string::npos &&
                      Scene::GetLastSaveError().find("restored from backup") != std::string::npos,
                  "ReplaceFailedAfterBackup reports 1177 and restores backup");
            Check(Sha256Hex(bytes(faultPath)) == baselineSha,
                  "original SHA256 restored and verified after ReplaceFailedAfterBackup");
#endif

            scene.DestroyEntity(dirtyEnt);
            LuxEngine::Testing::ClearSaveFaults();
        }

        // 9. Verify zero leftover .saving- or .lux-bak- files after all recoverable operations
        {
            size_t leftoverTempFiles = 0;
            for (const auto& entry : std::filesystem::directory_iterator(files.root)) {
                const auto name = entry.path().string();
                if (name.find(".saving-") != std::string::npos ||
                    name.find(".lux-bak-") != std::string::npos) {
                    ++leftoverTempFiles;
                }
            }
            Check(leftoverTempFiles == 0,
                  "zero temporary or backup files leaked after recoverable operations");
        }

#ifdef _WIN32
        // 10. ReplaceFileW backup restoration failure preserves the original backup.
        {
            const std::string unrecoverablePath = files.Path("backup_preserved.lux");
            Check(scene.Serialize(unrecoverablePath), "initial save for BackupRestoreFailure test");
            const std::string originalSha = Sha256Hex(bytes(unrecoverablePath));

            auto dirtyEnt = scene.CreateEntity("dirty_uncommitted");
            LuxEngine::Testing::InjectSaveFault(
                LuxEngine::Testing::SaveFault::BackupRestoreFailure);
            Check(!scene.Serialize(unrecoverablePath), "BackupRestoreFailure returns false");
            const std::string errLog = Scene::GetLastSaveError();
            Check(errLog.find("1177") != std::string::npos &&
                      errLog.find("Original scene preserved at backup path:") != std::string::npos,
                  "BackupRestoreFailure logs preserved backup path and error code");

            std::filesystem::path foundBackup;
            size_t leftoverSaving = 0;
            for (const auto& entry : std::filesystem::directory_iterator(files.root)) {
                const auto name = entry.path().filename().string();
                if (name.find("backup_preserved.lux.lux-bak-") == 0)
                    foundBackup = entry.path();
                if (name.find(".saving-") != std::string::npos)
                    ++leftoverSaving;
            }
            Check(!foundBackup.empty() && std::filesystem::exists(foundBackup),
                  "backup file is preserved on disk when backup restoration fails");
            Check(leftoverSaving == 0,
                  "temporary .saving- file cleaned up even when restore fails");
            Check(Sha256Hex(bytes(foundBackup.string())) == originalSha,
                  "preserved backup file SHA256 matches original scene 100%");

            std::error_code removeEc;
            std::filesystem::remove(foundBackup, removeEc);
            scene.DestroyEntity(dirtyEnt);
            LuxEngine::Testing::ClearSaveFaults();
        }

#endif
        // 11. Korean and whitespace directory/file paths
        {
            const std::filesystem::path koreanDir =
                files.root / std::filesystem::path(u8"한글 공백 디렉터리 테스트");
            std::filesystem::create_directories(koreanDir);
            const std::filesystem::path koreanFile =
                koreanDir / std::filesystem::path(u8"장면 저장 테스트 01.lux");
            const auto u8Str = koreanFile.u8string();
            const std::string koreanPathUtf8(reinterpret_cast<const char*>(u8Str.data()),
                                             u8Str.size());
            Check(scene.Serialize(koreanPathUtf8), "save to Korean + whitespace path succeeds");
            Check(scene.Serialize(koreanPathUtf8), "overwrite Korean + whitespace path succeeds");
            Scene koreanLoaded;
            Check(koreanLoaded.Deserialize(koreanPathUtf8) &&
                      koreanLoaded.GetEntityCount() == scene.GetEntityCount(),
                  "load from Korean + whitespace path succeeds");
        }

        // 12. In-memory SerializeToString / DeserializeFromString roundtrip & NaN/Inf validation
        std::string memSnapshot;
        Check(scene.SerializeToString(memSnapshot) && !memSnapshot.empty(),
              "in-memory SerializeToString succeeds");
        Scene memRestored;
        Check(memRestored.DeserializeFromString(memSnapshot) &&
                  memRestored.GetEntityCount() == scene.GetEntityCount(),
              "in-memory DeserializeFromString restores scene");

        auto nanEnt = scene.CreateEntity("nan_entity");
        nanEnt.GetComponent<TransformComponent>().position.x =
            std::numeric_limits<float>::quiet_NaN();
        Check(!scene.Serialize(newScenePath) && !scene.SerializeToString(memSnapshot),
              "NaN transform rejected before corrupting scene file");
        nanEnt.GetComponent<TransformComponent>().position.x = 0.0f;
        nanEnt.AddComponent<CameraComponent>().fov = -10.0f;
        Check(!scene.SerializeToString(memSnapshot), "invalid negative camera FOV rejected");
        nanEnt.GetComponent<CameraComponent>().fov = 60.0f;
        nanEnt.AddComponent<BoxCollider2DComponent>().size = {-1.0f, 1.0f};
        Check(!scene.SerializeToString(memSnapshot), "negative collider size rejected");
        scene.DestroyEntity(nanEnt);

        // 13. Phase 2 Scene Parser Security & Boundary Enforcement
        {
            Scene safeScene;
            safeScene.CreateEntity("BaselineEntity");
            const uint32 baselineCount = safeScene.GetEntityCount();

            // 13a. 0-byte / empty string rejected without modifying scene
            Check(!safeScene.DeserializeFromString(""), "0-byte string rejected");
            Check(safeScene.GetEntityCount() == baselineCount, "0-byte preserves scene");

            // 13b. Corrupted headers / versions
            Check(!safeScene.DeserializeFromString("BadHeader 2 0\n"), "bad header rejected");
            Check(!safeScene.DeserializeFromString("LuxEngineScene 99 0\n"),
                  "unsupported version rejected");
            Check(!safeScene.DeserializeFromString("LuxEngineScene 2 100001\n"),
                  "entity count > 100,000 rejected");

            // 13c. Invalid UTF-8 tag string rejected
            const std::string badUtf8Tag =
                "LuxEngineScene 2 1\n1\n1 \"\xFF\xFE\xFD\"\n0\n0\n0\n0\n0\n0\n0\n0\n0\n0\n";
            Check(!safeScene.DeserializeFromString(badUtf8Tag), "invalid UTF-8 in tag rejected");

            // 13d. Tag string exceeding 256 bytes rejected
            const std::string longTag(300, 'A');
            const std::string oversizedTag =
                "LuxEngineScene 2 1\n1\n1 \"" + longTag + "\"\n0\n0\n0\n0\n0\n0\n0\n0\n0\n0\n";
            Check(!safeScene.DeserializeFromString(oversizedTag), "tag > 256 bytes rejected");

            // 13e. Oversized tilemap (> 256x256) rejected
            const std::string hugeTilemap =
                "LuxEngineScene 2 1\n1\n0\n0\n0\n0\n0\n0\n0\n0\n0\n1 300 300 1 \"\"\n0\n";
            Check(!safeScene.DeserializeFromString(hugeTilemap), "tilemap > 256x256 rejected");

            // 13f. Animation clip name > 256 bytes or invalid UTF-8 rejected
            const std::string oversizedClip =
                "LuxEngineScene 2 1\n1\n0\n0\n0\n0\n0\n0\n0\n0\n0\n0\n1 \"" + longTag +
                "\" 1.0 1 0 0\n";
            Check(!safeScene.DeserializeFromString(oversizedClip),
                  "animation clip > 256 bytes rejected");

            Check(safeScene.GetEntityCount() == baselineCount,
                  "all parser failures strictly preserve original scene state");
        }
    }
}

} // namespace EngineTests
