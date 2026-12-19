#include <LuxEngine/Physics/PhysicsWorld.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace LuxEngine;

namespace {
void Check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void Queries() {
    PhysicsWorld world;
    PhysicsBodyDescription near, far, sensor;
    near.entity = 1;
    near.position = {3, 0, 0};
    near.size = {2, 2, 2};
    far = near;
    far.entity = 2;
    far.position.x = 8;
    sensor.entity = 3;
    sensor.position.x = 1;
    sensor.size = {.5f, .5f, .5f};
    sensor.trigger = true;
    Check(world.Synchronize(std::array{near, far, sensor}), "ray fixtures synchronize");
    RaycastHit3D hit;
    Check(world.Raycast({}, {10, 0, 0}, 10, hit) && hit.entityId == 1 &&
              std::abs(hit.distance - 2) < .01f && hit.normal.x < -.99f,
          "nearest solid ray hit uses normalized world distance and surface normal");
    Check(world.Raycast({}, {1, 0, 0}, 10, hit, 0, true) && hit.entityId == 3 &&
              std::abs(hit.distance - .75f) < .01f,
          "rays optionally include sensors");
    Check(world.Raycast({}, {1, 0, 0}, 10, hit, 3, true) && hit.entityId == 1,
          "rays ignore the selected entity");
    Check(world.Raycast({3, 0, 0}, {0, 2, 0}, 5, hit) && hit.distance == 0 && hit.normal.y == -1 &&
              hit.point.x == 3,
          "inside rays use origin and opposite ray normal");
    Check(!world.Raycast({}, {1, 0, 0}, 1.5f, hit) && hit.entityId == 0 && hit.distance == 0 &&
              hit.normal.x == 0,
          "ray misses reset all hit data");
    for (float distance : {0.f, -1.f, std::numeric_limits<float>::infinity(), 100001.f})
        Check(!world.Raycast({}, {1, 0, 0}, distance, hit), "invalid ray lengths are rejected");
    Check(!world.Raycast({}, {}, 10, hit) &&
              !world.Raycast({}, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, 10, hit),
          "invalid directions are rejected");
    near.rotation.z = ToRadians(45);
    Check(world.Synchronize(std::array{near, far, sensor}) &&
              world.Raycast({3, 4, 0}, {0, -1, 0}, 5, hit) && hit.entityId == 1 &&
              hit.distance > 2.5f && hit.distance < 2.7f && hit.normal.y > .6f,
          "queries follow runtime shape rotations");
    world.Remove(1);
    Check(world.Raycast({}, {1, 0, 0}, 10, hit) && hit.entityId == 2,
          "removed bodies immediately disappear from ray queries");
}

void CapsuleQueries() {
    PhysicsWorld world;
    PhysicsBodyDescription body;
    body.entity = 1;
    body.position = {3, 0, 0};
    body.shape = ColliderShape3D::Capsule;
    body.radius = .5;
    body.halfHeight = 1;
    RaycastHit3D hit;
    Check(world.Synchronize(std::array{body}) && world.Raycast({}, {1, 0, 0}, 10, hit) &&
              std::abs(hit.distance - 2.5f) < .01f,
          "capsule side is one radius from its axis");
    Check(world.Raycast({3, 4, 0}, {0, -1, 0}, 10, hit) && std::abs(hit.distance - 2.5f) < .01f,
          "capsule top includes the cylinder and rounded cap");

    body.radius = .75;
    body.offset.x = .25;
    body.trigger = true;
    Check(world.Synchronize(std::array{body}) && !world.Raycast({}, {1, 0, 0}, 10, hit) &&
              world.Raycast({3.25, 4, 0}, {0, -1, 0}, 10, hit, 0, true) &&
              std::abs(hit.distance - 2.25f) < .01f,
          "capsule shape edits and trigger filtering take effect on synchronization");
    body.shape = ColliderShape3D::Box;
    body.offset = {};
    body.trigger = false;
    Check(world.Synchronize(std::array{body}) && world.Raycast({3, 4, 0}, {0, -1, 0}, 10, hit) &&
              std::abs(hit.distance - 3.5f) < .01f,
          "switching shape rebuilds the old native body");

    body.shape = ColliderShape3D::Capsule;
    body.halfHeight = 0;
    Check(!world.Synchronize(std::array{body}) && world.BodyCount() == 0,
          "invalid capsule dimensions remove the old native body");
    body.halfHeight = 1;
    PhysicsWorld planar(true);
    Check(!planar.Synchronize(std::array{body}) && planar.BodyCount() == 0,
          "a planar physics world rejects a 3D capsule");
}

void CapsuleSceneRoundTrip() {
    Scene authored;
    auto floor = authored.CreateEntity("Floor");
    floor.AddComponent<BoxCollider3DComponent>().size = {10, 1, 10};
    auto capsule = authored.CreateEntity("Capsule");
    capsule.GetComponent<TransformComponent>().position.y = 5;
    auto& shape = capsule.AddComponent<CapsuleCollider3DComponent>();
    shape.radius = .4;
    shape.halfHeight = .6;
    capsule.AddComponent<Rigidbody3DComponent>();
    const auto capsuleId = capsule.GetId();

    std::string saved;
    Scene scene;
    Check(authored.SerializeToString(saved) && scene.DeserializeFromString(saved),
          "capsule scene saves and reloads");
    const auto& loaded = scene.GetComponent<CapsuleCollider3DComponent>(capsuleId);
    Check(loaded.radius == .4 && loaded.halfHeight == .6 && !loaded.isTrigger,
          "capsule parameters round trip");
    for (int step = 0; step < 120; ++step)
        scene.OnUpdate(scene.GetSettings().fixedStep);
    Check(scene.GetLastPhysicsError3D().empty() && scene.IsGrounded3D(capsuleId) &&
              std::abs(scene.GetWorldTransform(capsuleId).position.y - 1.5) < .04,
          "reloaded capsule rests on a box floor at the expected height");
    RaycastHit3D hit;
    Check(scene.Raycast3D({0, 5, 0}, {0, -1, 0}, 6, hit) && hit.entityId == capsuleId,
          "reloaded capsule can be queried");
    scene.RemoveComponent<CapsuleCollider3DComponent>(capsuleId);
    Check(scene.Raycast3D({0, 5, 0}, {0, -1, 0}, 6, hit) && hit.entityId == floor.GetId(),
          "removing the capsule component immediately removes the native body");
}

void CharacterRayQueries() {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity3D = {};
    Check(scene.SetSettings(settings), "zero gravity query scene");
    const auto actor = scene.CreateEntity("Actor").GetId();
    auto& shape = scene.AddComponent<CharacterController3DComponent>(actor);
    const auto wall = scene.CreateEntity("Wall").GetId();
    scene.GetComponent<TransformComponent>(wall).position.z = -2;
    scene.AddComponent<BoxCollider3DComponent>(wall);
    const auto sensor = scene.CreateEntity("Trigger").GetId();
    scene.GetComponent<TransformComponent>(sensor).position.z = 2;
    scene.AddComponent<BoxCollider3DComponent>(sensor).isTrigger = true;
    const auto tick = [&] { scene.OnUpdate(settings.fixedStep); };
    RaycastHit3D hit;
    const auto ray = [&](uint32 ignore = 0, bool triggers = false) {
        return scene.Raycast3D({0, 0, 4}, {0, 0, -2}, 8, hit, ignore, triggers);
    };
    Check(!ray(), "queries are empty before the first step");
    tick();
    Check(ray() && hit.entityId == actor && std::abs(hit.distance - 3.65) < .001 &&
              hit.normal.z > .99 && std::abs(hit.point.z - .35) < .001,
          "a virtual character must be selectable in front of a wall");
    Check(ray(actor) && hit.entityId == wall && ray(0, true) && hit.entityId == sensor,
          "character picking respects self exclusion and trigger filters");
    Check(scene.Raycast3D({}, {1, 0, 0}, 1, hit) && hit.entityId == actor && hit.distance == 0 &&
              hit.normal.x == -1,
          "ray starts inside a character");
    Check(!scene.Raycast3D({0, 0, 4}, {0, 0, -1}, 3, hit) && hit.entityId == 0,
          "a short ray clears the previous result");
    shape.radius = .65;
    tick();
    Check(ray() && hit.entityId == actor && std::abs(hit.distance - 3.35) < .001,
          "changing the capsule replaces its query shape");
    auto& transform = scene.GetComponent<TransformComponent>(actor);
    transform.scale.y = 2;
    tick();
    Check(ray() && hit.entityId == wall && !scene.GetLastPhysicsError3D().empty(),
          "rejected character does not leave a query shape behind");
    transform.scale = {1, 1, 1};
    tick();
    Check(ray() && hit.entityId == actor && scene.GetLastPhysicsError3D().empty(),
          "correcting the scale restores character picking");
    scene.RemoveComponent<CharacterController3DComponent>(actor);
    Check(ray() && hit.entityId == wall, "removing a character immediately clears its query shape");
}

void FirstStepCharacterBlocking() {
    for (const bool reverse : {false, true}) {
        Scene scene;
        const auto a = scene.CreateEntity("First").GetId();
        const auto b = scene.CreateEntity("Second").GetId();
        const auto walker = reverse ? b : a;
        const auto other = reverse ? a : b;
        scene.GetComponent<TransformComponent>(other).position.x = 1;
        for (auto id : {a, b})
            scene.AddComponent<CharacterController3DComponent>(id).collideWithCharacters = true;
        Check(scene.SetCharacterMotion3D(walker, {120, 0, 0}), "start fast character");
        scene.OnUpdate(scene.GetSettings().fixedStep);
        Check(scene.GetWorldTransform(walker).position.x < .35,
              "both controllers must exist before the first movement regardless of creation order");
        scene.GetComponent<TransformComponent>(other).position.x = 10;
        scene.OnUpdate(scene.GetSettings().fixedStep);
        Check(scene.GetWorldTransform(walker).position.x > 1.5,
              "teleporting a blocker releases its old position in the same step");
    }
}

void CharacterBlocking() {
    for (bool enabled : {false, true}) {
        Scene scene;
        auto settings = scene.GetSettings();
        settings.overrideGravity = true;
        settings.gravity3D = {};
        Check(scene.SetSettings(settings), "character blocking test setup");
        auto walker = scene.CreateEntity("Walker");
        auto other = scene.CreateEntity("Other");
        other.GetComponent<TransformComponent>().position.x = 2;
        for (auto id : {walker.GetId(), other.GetId()})
            scene.AddComponent<CharacterController3DComponent>(id).collideWithCharacters = enabled;
        std::string data;
        Scene loaded;
        Check(scene.SerializeToString(data) && loaded.DeserializeFromString(data) &&
                  loaded.GetComponent<CharacterController3DComponent>(walker.GetId())
                          .collideWithCharacters == enabled,
              "character blocking round trips with the controller");
        Check(loaded.SetCharacterMotion3D(walker.GetId(), {3, 0, 0}), "start walking");
        for (int i = 0; i < 60; ++i)
            loaded.OnUpdate(settings.fixedStep);
        const auto x = loaded.GetWorldTransform(walker.GetId()).position.x;
        Check(enabled ? x > 1.2 && x < 1.34 : x > 2.9,
              "only opted-in controllers block one another");
        Check(loaded.GetCollisionEvents3D().empty(), "query shapes do not generate rigid contacts");
        if (enabled) {
            loaded.GetComponent<CharacterController3DComponent>(other.GetId())
                .collideWithCharacters = false;
            for (int i = 0; i < 30; ++i)
                loaded.OnUpdate(settings.fixedStep);
            Check(loaded.GetWorldTransform(walker.GetId()).position.x > 2.5,
                  "disabling either side restores passage");
        }
    }
}

void OverlapQueries() {
    for (double x : {0., 1e12}) {
        Scene scene;
        auto settings = scene.GetSettings();
        settings.overrideGravity = true;
        settings.gravity3D = {};
        Check(scene.SetSettings(settings), "overlap test setup");
        const Vec3 center{x, 0, 0};
        auto actor = scene.CreateEntity("Actor");
        actor.GetComponent<TransformComponent>().position = center + Vec3{1, 0, 0};
        actor.AddComponent<CharacterController3DComponent>();
        auto box = scene.CreateEntity("Box");
        box.GetComponent<TransformComponent>().position = center + Vec3{0, 0, 1.25};
        box.AddComponent<BoxCollider3DComponent>();
        auto sensor = scene.CreateEntity("Sensor");
        sensor.GetComponent<TransformComponent>().position = center;
        sensor.AddComponent<BoxCollider3DComponent>().isTrigger = true;
        std::vector<uint32> ids{91};
        const auto sphere = OverlapShape3D::Sphere(.9);
        Check(scene.Overlap3D(center, sphere, ids) && ids.empty(), "unsynchronized scene is empty");
        scene.OnUpdate(settings.fixedStep);
        const std::vector<uint32> expected{actor.GetId(), box.GetId()};
        Check(scene.Overlap3D(center, sphere, ids) && ids == expected,
              "overlap tests the surface of each collider and returns stable IDs");
        Check(scene.Overlap3D(center, sphere, ids, actor.GetId(), true) &&
                  ids == std::vector<uint32>{box.GetId(), sensor.GetId()},
              "self and trigger filters work together");
        Check(scene.Overlap3D(center, OverlapShape3D::Box({2.4, .3, .3}), ids) &&
                  ids == std::vector<uint32>{actor.GetId()},
              "thin horizontal box selects actor");
        Check(scene.Overlap3D(center, OverlapShape3D::Box({2.4, .3, .3}, {0, ToRadians(90), 0}),
                              ids) &&
                  ids == std::vector<uint32>{box.GetId()},
              "rotated box selects the other axis");
        Check(scene.Overlap3D(center, OverlapShape3D::Capsule(.2, 1, {0, 0, ToRadians(90)}), ids) &&
                  ids == std::vector<uint32>{actor.GetId()},
              "capsule uses the requested rotation");
        Check(scene.Overlap3D(center, sphere, ids, 0, true, PhysicsQueryTargets::Characters) &&
                  ids == std::vector<uint32>{actor.GetId()},
              "character-only query excludes triggers and rigid bodies");
        const auto previous = ids;
        ids.reserve(128);
        const auto* storage = ids.data();
        Check(scene.Overlap3D(center, sphere, ids, 0, true, PhysicsQueryTargets::Characters) &&
                  ids.data() == storage && ids == previous,
              "repeated range queries reuse the caller's reserved storage");
        Check(!scene.Overlap3D(center, OverlapShape3D::Sphere(-1), ids) &&
                  !scene.Overlap3D(center, OverlapShape3D::Box({1, 0, 1}), ids) &&
                  !scene.Overlap3D(center, OverlapShape3D::Capsule(.2, -1), ids) &&
                  !scene.Overlap3D({x, NAN, 0}, sphere, ids) && ids == previous,
              "invalid overlap inputs preserve prior output");
        Check(scene.Overlap3D(center, sphere, ids) && ids == expected,
              "valid retry replaces prior results without duplication");
        scene.DestroyEntity(actor);
        Check(scene.Overlap3D(center, sphere, ids) && ids == std::vector<uint32>{box.GetId()},
              "deletion immediately invalidates character overlap");
    }
}

void CharacterMovement() {
    Scene authored;
    const auto box = [&](Vec3 position, Vec3 size) {
        auto entity = authored.CreateEntity("Obstacle");
        entity.GetComponent<TransformComponent>().position = position;
        entity.AddComponent<BoxCollider3DComponent>().size = size;
    };
    box({0, -.5, 0}, {18, 1, 18});
    box({-.75, .11, 0}, {1.5, .22, 4});
    box({2.3, 1, 0}, {.3, 2, 8});
    auto character = authored.CreateEntity("Walker");
    character.GetComponent<TransformComponent>().position = {-3, 1, 0};
    character.AddComponent<CharacterController3DComponent>();
    const auto id = character.GetId();
    std::string saved;
    Scene scene;
    Check(authored.SerializeToString(saved) && scene.DeserializeFromString(saved),
          "a playable character scene can be saved and loaded");
    const auto tick = [&] { scene.OnUpdate(scene.GetSettings().fixedStep); };
    CharacterController3DState state;
    for (int step = 0; step < 12; ++step)
        tick();
    Check(scene.GetCharacterState3D(id, state) && state.grounded,
          "a character finds the floor while idle");
    Check(scene.IsGrounded3D(id), "C++ ground query agrees with the grounded controller state");
    Check(scene.SetCharacterMotion3D(id, {3, 0, 0}), "a character accepts horizontal input");
    double stepHeight = state.position.y;
    for (int step = 0; step < 120; ++step) {
        tick();
        Check(scene.GetCharacterState3D(id, state), "character state remains available");
        stepHeight = std::max(stepHeight, state.position.y);
    }
    Check(stepHeight > 1.07 && state.position.x > 1.5 && state.position.x < 1.95,
          "the character climbs the low step and stops at the wall");
    Check(scene.SetCharacterMotion3D(id, {2, 0, 2}), "a character accepts diagonal input");
    for (int step = 0; step < 20; ++step)
        tick();
    Check(scene.GetCharacterState3D(id, state) && state.position.x < 1.95 && state.position.z > .4,
          "the character slides along a wall on diagonal input");
    Check(scene.SetCharacterMotion3D(id, {}, 5), "a grounded character accepts a jump");
    for (int step = 0; step < 10; ++step)
        tick();
    Check(scene.GetCharacterState3D(id, state) && !state.grounded && state.position.y > 1.35 &&
              scene.GetLastPhysicsError3D().empty(),
          "the character rises and leaves contact on a jump");
    Check(!scene.IsGrounded3D(id), "an airborne character is not grounded");
    Check(scene.SetCharacterMotion3D(id, {}, 5), "an airborne jump request is queued");
    double peak = state.position.y;
    for (int step = 0; step < 70; ++step) {
        tick();
        Check(scene.GetCharacterState3D(id, state), "jump test character state remains available");
        peak = std::max(peak, state.position.y);
    }
    Check(state.grounded && peak < 2.3,
          "airborne jump requests neither extend the jump nor replay on landing");
    scene.RemoveComponent<CharacterController3DComponent>(id);
    Check(!scene.IsGrounded3D(id) && !scene.GetCharacterState3D(id, state) &&
              !scene.SetCharacterMotion3D(id, {}),
          "removing the controller invalidates its gameplay controls");
}

void CharacterSlopeLimits() {
    const auto onSlope = [](double angle) {
        Scene scene;
        auto floor = scene.CreateEntity("Floor");
        floor.GetComponent<TransformComponent>().position.y = -.5;
        floor.AddComponent<BoxCollider3DComponent>().size = {18, 1, 18};
        auto ramp = scene.CreateEntity("Ramp");
        ramp.GetComponent<TransformComponent>().rotation.z = angle;
        ramp.AddComponent<BoxCollider3DComponent>().size = {8, .25, 4};
        auto walker = scene.CreateEntity("Walker");
        walker.GetComponent<TransformComponent>().position = {-1.5, 1, 0};
        walker.AddComponent<CharacterController3DComponent>().stepHeight = 0;
        Check(scene.SetCharacterMotion3D(walker.GetId(), {2, 0, 0}), "set slope test motion");
        for (int step = 0; step < 93; ++step)
            scene.OnUpdate(scene.GetSettings().fixedStep);
        CharacterController3DState state;
        Check(scene.GetCharacterState3D(walker.GetId(), state) &&
                  scene.GetLastPhysicsError3D().empty(),
              "slope test character has a valid state");
        return state;
    };
    const auto shallow = onSlope(ToRadians(20));
    const auto steep = onSlope(ToRadians(60));
    Check(shallow.position.x > 1 && shallow.position.y > 1.25 && shallow.grounded &&
              steep.position.x < .3 && steep.position.y < 1.15,
          "walkable slopes climb and slopes beyond the limit block ascent");
}

void CharacterLosesRemovedSupport() {
    PhysicsWorld world;
    PhysicsBodyDescription platform;
    platform.entity = 1;
    platform.type = BodyType::Kinematic;
    platform.position.y = -.5;
    platform.size = {5, 1, 5};
    platform.velocity.x = 2;
    Check(world.Synchronize(std::array{platform}), "create moving character support");
    constexpr double step = 1.0 / 60;
    const Vec3 gravity{0, -9.81, 0};
    CharacterController3DState state;
    state.position = {0, .92, 0};
    for (int tick = 0; tick < 20; ++tick) {
        world.Step(step, gravity);
        const auto start = state.position;
        Check(world.MoveCharacter(2, {}, start, {}, 0, step, gravity, state),
              "move a character above an active platform");
    }
    Check(state.grounded && state.velocity.x > 1,
          "the character inherits the moving floor velocity");
    const auto lastPosition = state.position;
    world.Remove(1);
    Check(world.MoveCharacter(2, {}, lastPosition, {}, 0, step, gravity, state) &&
              !state.grounded && std::abs(state.position.x - lastPosition.x) < .001,
          "removing the floor clears the cached support on the next move");
}

void CharacterKeepsLargeWorldVerticalVelocity() {
    for (double origin : {-1e12, 1e12}) {
        Scene scene;
        auto settings = scene.GetSettings();
        settings.overrideGravity = true;
        settings.gravity3D = {0, -9.81, 0};
        Check(scene.SetSettings(settings), "apply large-world character gravity");
        auto parent = scene.CreateEntity("Distant rotated parent");
        auto& transform = parent.GetComponent<TransformComponent>();
        transform.position = {origin, 0, -origin};
        transform.rotation.y = .3;
        auto character = scene.CreateEntity("Character");
        auto& position = character.GetComponent<TransformComponent>().position;
        position = {2.1, 5, 3.2};
        character.AddComponent<CharacterController3DComponent>();
        const auto characterId = character.GetId();
        Check(scene.SetParent(characterId, parent.GetId(), false) &&
                  scene.SetCharacterMotion3D(characterId, {.92, 0, .37}),
              "move under a distant rotated parent");
        constexpr int steps = 30;
        const double dt = settings.fixedStep;
        for (int i = 0; i < steps; ++i)
            scene.OnUpdate(dt);
        CharacterController3DState state;
        const double expectedVelocity = settings.gravity3D.y * dt * steps;
        const double expectedHeight = 5 + expectedVelocity * dt * (steps + 1) / 2;
        Check(scene.GetCharacterState3D(characterId, state) && !state.grounded &&
                  std::abs(state.velocity.y - expectedVelocity) < .1 &&
                  std::abs(state.position.y - expectedHeight) < .03 &&
                  scene.GetLastPhysicsError3D().empty(),
              "large-world pose round trips preserve character acceleration");
        position.y += 3;
        scene.OnUpdate(dt);
        Check(scene.GetCharacterState3D(characterId, state) &&
                  std::abs(state.velocity.y - settings.gravity3D.y * dt) < .05 &&
                  state.position.y > expectedHeight + 2.9,
              "an authored teleport still resets character falling velocity");
    }
}

void StreamingTerrainCollision() {
    Scene authored;
    const auto chunk = [&](double x, double farHeight) {
        auto tile = authored.CreateEntity("Terrain");
        tile.GetComponent<TransformComponent>().position.x = x;
        auto geometry = std::make_shared<TriangleMeshCollider3DData>();
        geometry->vertices = {{0, 0, 0}, {0, 0, 2}, {2, farHeight, 0}, {2, farHeight, 2}};
        geometry->indices = {0, 1, 2, 2, 1, 3};
        tile.AddComponent<TriangleMeshCollider3DComponent>(std::move(geometry));
        return tile.GetId();
    };
    const auto left = chunk(0, 0);
    const auto right = chunk(2, .8);
    auto character = authored.CreateEntity("Terrain walker");
    character.GetComponent<TransformComponent>().position = {.5, 1, 1};
    character.AddComponent<CharacterController3DComponent>();
    const auto actor = character.GetId();
    Scene scene;
    std::string saved;
    Check(authored.SerializeToString(saved) && scene.DeserializeFromString(saved),
          "terrain collision survives scene storage");
    const auto tick = [&] { scene.OnUpdate(scene.GetSettings().fixedStep); };
    tick();
    RaycastHit3D hit;
    Check(scene.Raycast3D({1.99, 3, 1}, {0, -1, 0}, 6, hit) && hit.entityId == left &&
              std::abs(hit.point.y) < .01 && scene.Raycast3D({3, 3, 1}, {0, -1, 0}, 6, hit) &&
              hit.entityId == right && std::abs(hit.point.y - .4) < .01,
          "render-style triangles are queryable on either side of a chunk boundary");
    std::vector<uint32> terrainHits;
    Check(scene.Overlap3D({1, .05, 1}, OverlapShape3D::Sphere(.3), terrainHits, 0, false,
                          PhysicsQueryTargets::Bodies) &&
              terrainHits == std::vector<uint32>{left},
          "overlap on two triangles of one terrain mesh returns its entity only once");
    Check(scene.SetCharacterMotion3D(actor, {2, 0, 0}), "set terrain walking input");
    for (int step = 0; step < 77; ++step)
        tick();
    CharacterController3DState state;
    Check(scene.GetCharacterState3D(actor, state) && state.grounded && state.position.x > 2.65 &&
              state.position.y > 1.17 && scene.GetLastPhysicsError3D().empty(),
          "the character walks from a flat tile to an uphill neighboring tile");
    scene.RemoveComponent<TriangleMeshCollider3DComponent>(right);
    Check(scene.Raycast3D({3, 3, 1}, {0, -1, 0}, 6, hit) && hit.entityId == actor,
          "the walker remains selectable when its supporting terrain is unloaded");
    Check(!scene.Raycast3D({3, 3, 1}, {0, -1, 0}, 6, hit, 0, false, PhysicsQueryTargets::Bodies) &&
              scene.Raycast3D({1, 3, 1}, {0, -1, 0}, 6, hit) && hit.entityId == left,
          "evicting one terrain chunk removes its collider and keeps its neighbor queryable");
}

void LargeWorldQueries() {
    for (double base : {-1e12, 1e12}) {
        PhysicsWorld world;
        PhysicsBodyDescription body;
        body.entity = 1;
        body.position = {base + 3.125, base, base};
        body.size = {2, 2, 2};
        Check(world.Synchronize(std::array{body}), "distant bodies synchronize");
        RaycastHit3D hit;
        Check(world.Raycast({base, base, base}, {1, 0, 0}, 10, hit) && hit.entityId == 1 &&
                  std::abs(hit.distance - 2.125) < .001 &&
                  std::abs(hit.point.x - (base + 2.125)) < .001,
              "distant ray queries preserve sub-unit world positions");
        body.type = BodyType::Dynamic;
        body.velocity = {3, 0, 0};
        Check(world.Synchronize(std::array{body}), "distant dynamic body synchronizes");
        world.Step(1.0 / 60, {});
        const auto state = world.GetState(1);
        Check(state && std::abs(state->position.x - (base + 3.175)) < .001,
              "distant simulation preserves sub-unit displacement");
        body.position.x = 2e15;
        Check(!world.Synchronize(std::array{body}) && !world.GetState(1) &&
                  !world.GetLastError().empty(),
              "out-of-range world positions retain local diagnostics");
    }
}

void Diagnostics() {
    PhysicsWorld world;
    PhysicsBodyDescription first, second;
    first.entity = 1;
    first.velocity = {3, 0, 0};
    second.entity = 2;
    second.position.x = 4;
    Check(world.Synchronize(std::array{first, second}), "diagnostic fixtures synchronize");
    Check(world.GetState(1)->velocity.x == 0, "static body state never reports authored motion");
    Check(!world.Synchronize(std::array{first, first, second}) && !world.GetState(1) &&
              world.GetState(2) && world.GetLastError().find("duplicate") != std::string::npos,
          "duplicate IDs remove the ambiguous body while keeping valid bodies and reporting why");
    first.mass = std::numeric_limits<float>::quiet_NaN();
    Check(!world.Synchronize(std::array{first, second}) && !world.GetState(1) &&
              world.GetLastError().find("#1") != std::string::npos,
          "invalid input identifies its entity");
    first.mass = 1;
    Check(world.Synchronize(std::array{first, second}) && world.GetLastError().empty(),
          "valid synchronization recovers and clears diagnostics");
    second.type = BodyType::Dynamic;
    second.velocity.x = 3;
    Check(world.Synchronize(std::array{first, second}), "moving diagnostic fixture synchronizes");
    const auto beforeStep = world.GetState(2).value();
    for (double invalid :
         {-1., 0., .251, std::numeric_limits<double>::quiet_NaN(),
          std::numeric_limits<double>::infinity(), std::numeric_limits<double>::min(),
          .5 * std::numeric_limits<float>::min()}) {
        world.Step(invalid, {});
        const auto state = world.GetState(2);
        Check(!world.GetLastError().empty() && state && state->position == beforeStep.position &&
                  state->velocity == beforeStep.velocity,
              "invalid or underflowing Jolt steps are diagnosed without moving the body");
    }
    world.Step(1.0 / 60, {});
    Check(world.GetLastError().empty() && std::abs(world.GetState(2)->position.x - 4.05) < .001,
          "valid retry advances the body exactly once and clears old errors");
    Scene scene;
    auto body = scene.CreateEntity("Invalid scene body");
    body.AddComponent<BoxCollider3DComponent>();
    body.AddComponent<Rigidbody3DComponent>().mass = -1;
    scene.OnUpdate(1.0 / 60);
    Check(scene.GetLastPhysicsError3D().find("#1") != std::string::npos,
          "scene exposes invalid body diagnostics");
    body.GetComponent<Rigidbody3DComponent>().mass = 1;
    scene.OnUpdate(1.0 / 60);
    RaycastHit3D hit;
    Check(scene.GetLastPhysicsError3D().empty() &&
              scene.Raycast3D({0, 3, 0}, {0, -1, 0}, 10, hit) && hit.entityId == body.GetId(),
          "scene recovers its body and provides world queries");
    scene.DestroyEntity(body);
    Check(!scene.Raycast3D({0, 3, 0}, {0, -1, 0}, 10, hit),
          "scene entity destruction also removes its query target");
    auto parent = scene.CreateEntity("Scaled parent");
    parent.GetComponent<TransformComponent>().scale = {2, 1, 1};
    auto child = scene.CreateEntity("Sheared collider");
    child.GetComponent<TransformComponent>().rotation.z = ToRadians(45);
    child.AddComponent<BoxCollider3DComponent>();
    Check(scene.SetParent(child.GetId(), parent.GetId(), false),
          "sheared collider fixture parents");
    scene.OnUpdate(1.0 / 60);
    Check(scene.GetLastPhysicsError3D().find("sheared") != std::string::npos &&
              !scene.Raycast3D({0, 3, 0}, {0, -1, 0}, 10, hit),
          "unrepresentable sheared boxes are diagnosed instead of using an incorrect collider");
    parent.GetComponent<TransformComponent>().scale = {1, 1, 1};
    scene.OnUpdate(1.0 / 60);
    Check(scene.GetLastPhysicsError3D().empty() &&
              scene.Raycast3D({0, 3, 0}, {0, -1, 0}, 10, hit) && hit.entityId == child.GetId(),
          "fixing a sheared transform restores its collider");
    child.GetComponent<BoxCollider3DComponent>().size.x = -1;
    scene.OnUpdate(1.0 / 60);
    Check(!scene.GetLastPhysicsError3D().empty() &&
              !scene.Raycast3D({0, 3, 0}, {0, -1, 0}, 10, hit),
          "negative collider dimensions are rejected instead of being silently made positive");
    child.GetComponent<BoxCollider3DComponent>().size.x = 1;
    parent.GetComponent<TransformComponent>().scale.x = -1;
    scene.OnUpdate(1.0 / 60);
    Check(scene.GetLastPhysicsError3D().empty() && scene.Raycast3D({0, 3, 0}, {0, -1, 0}, 10, hit),
          "valid negative transform scales still support mirrored colliders");
    Scene planar;
    auto flat = planar.CreateEntity("Planar invalid collider");
    flat.AddComponent<BoxCollider2DComponent>().size.x = -1;
    flat.AddComponent<Rigidbody2DComponent>();
    planar.OnUpdate(1.0 / 60);
    Check(!planar.GetLastPhysicsError2D().empty(), "2D negative dimensions are diagnosed too");
    flat.GetComponent<BoxCollider2DComponent>().size.x = 1;
    flat.GetComponent<TransformComponent>().scale.x = -1;
    planar.OnUpdate(1.0 / 60);
    Check(planar.GetLastPhysicsError2D().empty() &&
              flat.GetComponent<Rigidbody2DComponent>().velocity.y < 0,
          "fixing a mirrored 2D collider restores simulation");

    Scene narrow;
    auto scaledParent = narrow.CreateEntity("Small scale parent");
    scaledParent.GetComponent<TransformComponent>().scale = {1e-9, 1, 1};
    auto narrowBox = narrow.CreateEntity("Narrow world collider");
    auto& narrowCollider = narrowBox.AddComponent<BoxCollider3DComponent>();
    narrowCollider.size = {2000, 1, 1};
    Check(narrow.SetParent(narrowBox.GetId(), scaledParent.GetId(), false),
          "narrow collider inherits its parent scale");
    narrow.OnUpdate(narrow.GetSettings().fixedStep);
    Check(narrow.GetLastPhysicsError3D().empty() &&
              narrow.Raycast3D({0, 0, 1}, {0, 0, -1}, 3, hit) && hit.entityId == narrowBox.GetId(),
          "a small scale and a valid resulting world extent produce a collider");
    narrowCollider.size.x = 500;
    narrow.OnUpdate(narrow.GetSettings().fixedStep);
    Check(!narrow.GetLastPhysicsError3D().empty() &&
              !narrow.Raycast3D({0, 0, 1}, {0, 0, -1}, 3, hit),
          "resulting world extents below the Jolt minimum still fail");
}

void MotionAndEdits() {
    {
        PhysicsWorld world;
        PhysicsBodyDescription body;
        body.entity = 1;
        body.type = BodyType::Dynamic;
        body.velocity = {100000, 100000, 100000};
        Check(world.Synchronize(std::array{body}), "bounded diagonal velocity is accepted");
        world.Step(1.0 / 60, {});
        const auto velocity = world.GetState(1)->velocity;
        Check(
            std::abs(velocity.x - 100000) < 1 && std::abs(velocity.y - 100000) < 1 &&
                std::abs(velocity.z - 100000) < 1,
            "accepted per-axis velocities must not be silently clamped by Jolt's magnitude limit");
    }
    for (bool planar : {false, true}) {
        PhysicsWorld world(planar);
        PhysicsBodyDescription wall, body;
        wall.entity = 1;
        wall.size = {.05f, 10, 10};
        body.entity = 2;
        body.type = BodyType::Dynamic;
        body.size = {.2f, .2f, .2f};
        body.position.x = -2;
        body.velocity.x = 600;
        Check(world.Synchronize(std::array{wall, body}), "CCD fixtures synchronize");
        world.Step(1.0 / 60, {});
        Check(world.GetState(2)->position.x < .1f, "CCD prevents a fast body crossing a thin wall");
        wall.trigger = true;
        body.type = BodyType::Kinematic;
        body.position.x = -.2f;
        body.velocity.x = 3;
        Check(world.Synchronize(std::array{wall, body}), "kinematic trigger fixture synchronizes");
        bool triggered = false;
        for (int i = 0; i < 12; ++i) {
            world.Step(1.0 / 60, {});
            for (const auto& contact : world.BeganContacts())
                triggered = triggered || contact.isTrigger;
        }
        Check(triggered, "kinematic actors activate authored static trigger volumes");
        body.type = BodyType::Dynamic;
        body.position = {-2, 0, 0};
        body.velocity = {};
        body.mass = 3;
        body.offset = {.3f, 0, 0};
        body.size = {2, 1, 1};
        Check(world.Synchronize(std::array{body}),
              "runtime type, mass, offset and size edits synchronize");
        RaycastHit3D hit;
        Check(world.Raycast({-5, 0, 0}, {1, 0, 0}, 5, hit) && std::abs(hit.distance - 2.3f) < .02f,
              "edited collider offsets and extents reach the physical query shape");
        world.Step(1.0 / 60, {0, -9.81f, 0});
        Check(world.GetState(2)->position.y < 0, "edited dynamic bodies continue simulating");
    }
}

void GameplayControl() {
    Scene scene;
    auto floor = scene.CreateEntity("Ground");
    floor.GetComponent<TransformComponent>().position.y = -.5f;
    floor.AddComponent<BoxCollider3DComponent>().size = {10, 1, 10};
    auto actor = scene.CreateEntity("Controlled body");
    actor.GetComponent<TransformComponent>().position.y = 2;
    actor.AddComponent<BoxCollider3DComponent>();
    actor.AddComponent<Rigidbody3DComponent>().mass = 2;
    for (int i = 0; i < 240; ++i)
        scene.OnUpdate(1.0 / 60);
    Check(scene.IsGrounded3D(actor.GetId()), "gameplay API reads physical support");
    Check(scene.SetVelocity3D(actor.GetId(), {}) && scene.AddImpulse3D(actor.GetId(), {0, 4, 0}),
          "dynamic body accepts velocity control and a central impulse");
    Vec3 velocity;
    Check(scene.GetVelocity3D(actor.GetId(), velocity) && std::abs(velocity.y - 2) < .0001f,
          "impulses respect authored body mass");
    const double before = scene.GetWorldTransform(actor.GetId()).position.y;
    scene.OnUpdate(1.0 / 60);
    Check(scene.GetWorldTransform(actor.GetId()).position.y > before,
          "the impulse survives scene synchronization and moves the physical body");
    const Vec3 initial{65536, -65536, 100000};
    const auto id = actor.GetId();
    Check(scene.SetVelocity3D(id, initial), "scene accepts the per-axis velocity boundary");
    for (double invalid : {std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity(), .002}) {
        Check(!scene.AddImpulse3D(id, {1, -1, invalid}) && scene.GetVelocity3D(id, velocity) &&
                  velocity == initial,
              "rejected impulses preserve all velocity components");
    }
    Check(scene.AddImpulse3D(id, {.002, -.002, -.002}) && scene.GetVelocity3D(id, velocity) &&
              velocity == Vec3{65536.001, -65536.001, 99999.999},
          "a corrected sub-float impulse is applied once at scene precision before stepping");
    actor.GetComponent<Rigidbody3DComponent>().type = BodyType::Static;
    Check(!scene.IsGrounded3D(actor.GetId()) && !scene.SetVelocity3D(actor.GetId(), {1, 0, 0}) &&
              !scene.AddImpulse3D(actor.GetId(), {1, 0, 0}),
          "static bodies reject movement and dynamic impulses");
    actor.GetComponent<Rigidbody3DComponent>().type = BodyType::Kinematic;
    Check(scene.SetVelocity3D(actor.GetId(), {2, 0, 0}) &&
              !scene.AddImpulse3D(actor.GetId(), {1, 0, 0}),
          "kinematic bodies accept velocity but reject dynamic impulses");
    Check(!scene.SetVelocity3D(actor.GetId(), {std::numeric_limits<float>::quiet_NaN(), 0, 0}),
          "invalid gameplay values do not corrupt body velocity");
    scene.DestroyEntity(actor);
    Check(!scene.GetVelocity3D(actor.GetId(), velocity) && velocity.x == 0 &&
              !scene.IsGrounded3D(actor.GetId()),
          "destroyed entities return empty gameplay state");
}

void KinematicTransformCarriesBox(uint32 substeps) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.physicsSubsteps = substeps;
    Check(scene.SetSettings(settings), "apply kinematic test substeps");
    auto platform = scene.CreateEntity("Kinematic platform");
    platform.AddComponent<BoxCollider3DComponent>().size = {12, 1, 12};
    platform.AddComponent<Rigidbody3DComponent>().type = BodyType::Kinematic;
    auto box = scene.CreateEntity("Box");
    box.AddComponent<BoxCollider3DComponent>();
    box.AddComponent<Rigidbody3DComponent>();
    box.GetComponent<TransformComponent>().position.y = 1.05;

    constexpr double dt = 1.0 / 60;
    for (int i = 0; i < 120; ++i)
        scene.OnUpdate(dt);
    Check(scene.IsGrounded3D(box.GetId()), "box is resting on the platform");
    auto& position = platform.GetComponent<TransformComponent>().position;
    for (int i = 0; i < 180; ++i) {
        position.x += dt;
        scene.OnUpdate(dt);
    }
    Check(std::abs(position.x - 3) < .01 && box.GetComponent<TransformComponent>().position.x > 1.5,
          "a transform-driven kinematic platform imparts motion to a contacting box");
    for (int i = 0; i < 60; ++i)
        scene.OnUpdate(dt);
    Check(std::abs(position.x - 3) < .01,
          "a served kinematic target does not leave residual velocity");
}

void KinematicTransformCarriesCharacter(uint32 substeps, bool parented) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.physicsSubsteps = substeps;
    Check(scene.SetSettings(settings), "apply kinematic character test substeps");
    auto platform = scene.CreateEntity("Kinematic platform");
    platform.AddComponent<BoxCollider3DComponent>().size = {12, 1, 12};
    platform.AddComponent<Rigidbody3DComponent>().type = BodyType::Kinematic;
    auto character = scene.CreateEntity("Character");
    character.AddComponent<CharacterController3DComponent>();
    character.GetComponent<TransformComponent>().position.y = 1.45;
    if (parented)
        Check(scene.SetParent(character.GetId(), platform.GetId(), false),
              "parent the character to its supporting platform");

    const double dt = settings.fixedStep;
    for (int i = 0; i < 60; ++i)
        scene.OnUpdate(dt);
    CharacterController3DState state;
    Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded,
          "character is resting on the kinematic platform");
    auto& position = platform.GetComponent<TransformComponent>().position;
    for (int i = 0; i < 90; ++i) {
        position.x += dt;
        scene.OnUpdate(dt);
    }
    Vec3 velocity;
    Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
              std::abs(state.position.x - position.x) < .1 &&
              scene.GetVelocity3D(platform.GetId(), velocity) && std::abs(velocity.x) < .001,
          "a transform-driven platform carries the character exactly once");
    const double characterX = state.position.x;
    for (int i = 0; i < 30; ++i)
        scene.OnUpdate(dt);
    Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
              std::abs(state.position.x - characterX) < .01 && std::abs(position.x - 1.5) < .01,
          "the platform and character stop when the position target stops moving");
    if (parented) {
        Check(scene.SetVelocity3D(platform.GetId(), {1, 0, 0}), "drive the platform by velocity");
        for (int i = 0; i < 30; ++i)
            scene.OnUpdate(dt);
        Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
                  std::abs(state.position.x - position.x) < .1 && std::abs(position.x - 2) < .01,
              "a velocity-driven platform still transfers motion to its parented character");
    }
}

void SharedGroupCarriesCharacter(uint32 substeps) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.physicsSubsteps = substeps;
    Check(scene.SetSettings(settings), "apply moving group substeps");
    auto group = scene.CreateEntity("Moving group");
    auto platform = scene.CreateEntity("Kinematic platform");
    platform.AddComponent<BoxCollider3DComponent>().size = {12, 1, 12};
    platform.AddComponent<Rigidbody3DComponent>().type = BodyType::Kinematic;
    auto character = scene.CreateEntity("Character");
    character.AddComponent<CharacterController3DComponent>();
    character.GetComponent<TransformComponent>().position.y = 1.45;
    Check(scene.SetParent(platform.GetId(), group.GetId(), false) &&
              scene.SetParent(character.GetId(), group.GetId(), false),
          "the platform and character are siblings in a moving group");

    const double dt = settings.fixedStep;
    for (int i = 0; i < 60; ++i)
        scene.OnUpdate(dt);
    const auto characterFollows = [&] {
        CharacterController3DState state;
        const double platformX = scene.GetWorldTransform(platform.GetId()).position.x;
        return scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
               std::abs(state.position.x - platformX) < .1;
    };
    auto& groupPosition = group.GetComponent<TransformComponent>().position;
    auto& platformPosition = platform.GetComponent<TransformComponent>().position;
    for (int i = 0; i < 90; ++i) {
        groupPosition.x += dt;
        scene.OnUpdate(dt);
    }
    Check(characterFollows(), "siblings inherit the common group motion exactly once");
    for (int i = 0; i < 30; ++i) {
        platformPosition.x += dt;
        scene.OnUpdate(dt);
    }
    Check(characterFollows(), "platform-local motion still carries a sibling character");
    for (int i = 0; i < 30; ++i) {
        groupPosition.x += dt;
        platformPosition.x += 2 * dt;
        scene.OnUpdate(dt);
    }
    Check(characterFollows(), "shared translation and platform-local motion contribute once each");
}

void RotatingGroupCarriesJumpingCharacter(uint32 substeps) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity3D = {0, -9.81, 0};
    settings.physicsSubsteps = substeps;
    Check(scene.SetSettings(settings), "apply rotating group substeps");

    auto group = scene.CreateEntity("Rotating group");
    auto platform = scene.CreateEntity("Kinematic platform");
    platform.AddComponent<BoxCollider3DComponent>().size = {12, 1, 12};
    platform.AddComponent<Rigidbody3DComponent>().type = BodyType::Kinematic;
    auto& platformLocal = platform.GetComponent<TransformComponent>();
    platformLocal.position.x = 4;
    auto character = scene.CreateEntity("Character");
    character.AddComponent<CharacterController3DComponent>();
    auto& characterLocal = character.GetComponent<TransformComponent>();
    constexpr Vec3 riderOffset{1.25, 1.45, .75};
    characterLocal.position = platformLocal.position + riderOffset;
    Check(scene.SetParent(platform.GetId(), group.GetId(), false) &&
              scene.SetParent(character.GetId(), group.GetId(), false),
          "the rider and platform share the rotating group");

    const double dt = settings.fixedStep;
    for (int i = 0; i < 60; ++i)
        scene.OnUpdate(dt);
    const auto riderFollows = [&] {
        CharacterController3DState state;
        const auto expected = scene.GetWorldMatrix(platform.GetId()).TransformPoint(riderOffset);
        return scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
               std::hypot(state.position.x - expected.x, state.position.z - expected.z) < .06;
    };
    Check(riderFollows(), "the rider settles at the offset from the platform center");

    auto& groupPose = group.GetComponent<TransformComponent>();
    const auto step = [&](bool rotate, bool movePlatform) {
        if (rotate)
            groupPose.rotation.y += .8 * dt;
        if (movePlatform)
            platformLocal.position.z += .7 * dt;
        scene.OnUpdate(dt);
    };
    for (int i = 0; i < 30; ++i)
        step(true, false);
    Check(riderFollows(), "the common rotation moves the grounded rider once");
    for (int i = 0; i < 30; ++i)
        step(false, true);
    Check(riderFollows(), "platform-only motion moves the grounded rider once");
    for (int i = 0; i < 120; ++i)
        step(true, true);
    Check(riderFollows(),
          "common rotation and platform-local translation both move the rider once");

    CharacterController3DState state;
    Check(scene.GetCharacterState3D(character.GetId(), state), "read the grounded rider state");
    const auto startingHeight = state.position.y;
    const auto beforeJump = characterLocal.position;
    constexpr double jumpSpeed = 5;
    constexpr int jumpSteps = 10;
    Check(scene.SetCharacterMotion3D(character.GetId(), {}, jumpSpeed), "queue the rotating jump");
    step(true, true);
    const auto atTakeoff = characterLocal.position;
    Check(std::abs(atTakeoff.x - beforeJump.x) < .005 &&
              std::abs(atTakeoff.z - (beforeJump.z + .7 * dt / substeps)) < .005,
          "the rotating rider receives one substep of platform motion at takeoff");
    for (int i = 1; i < jumpSteps; ++i)
        step(true, true);
    const auto expectedVerticalVelocity = jumpSpeed + settings.gravity3D.y * dt * jumpSteps;
    Check(scene.GetCharacterState3D(character.GetId(), state) && !state.grounded &&
              state.position.y - startingHeight > .58 &&
              std::abs(state.velocity.y - expectedVerticalVelocity) < .1 &&
              std::abs(characterLocal.position.x - atTakeoff.x) < .005 &&
              std::abs(characterLocal.position.z - atTakeoff.z) < .005,
          "the rotating rider keeps jump momentum without airborne platform-local motion");
    for (int i = 0; i < 70; ++i)
        step(true, true);
    Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
              scene.GetLastPhysicsError3D().empty(),
          "the rider lands on the moving platform after the jump");
    const auto landingOffset =
        scene.GetWorldMatrix(platform.GetId()).InverseAffine().TransformPoint(state.position);
    for (int i = 0; i < 60; ++i) {
        platformLocal.rotation.y += .3 * dt;
        step(true, true);
    }
    const auto expected = scene.GetWorldMatrix(platform.GetId()).TransformPoint(landingOffset);
    Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded &&
              std::hypot(state.position.x - expected.x, state.position.z - expected.z) < .06,
          "local platform rotation carries the off-center rider within the rotating group");
}

void ParentedCharacterKeepsJumpVelocity(uint32 substeps) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity3D = {0, -9.81, 0};
    settings.physicsSubsteps = substeps;
    Check(scene.SetSettings(settings), "apply parented jump settings");
    auto platform = scene.CreateEntity("Kinematic platform");
    platform.AddComponent<BoxCollider3DComponent>().size = {12, 1, 12};
    platform.AddComponent<Rigidbody3DComponent>().type = BodyType::Kinematic;
    auto character = scene.CreateEntity("Character");
    character.AddComponent<CharacterController3DComponent>();
    auto& local = character.GetComponent<TransformComponent>().position;
    local.y = 1.45;
    Check(scene.SetParent(character.GetId(), platform.GetId(), false),
          "parent the jumping character to the platform");

    const double dt = settings.fixedStep;
    for (int i = 0; i < 60; ++i)
        scene.OnUpdate(dt);
    CharacterController3DState state;
    Check(scene.GetCharacterState3D(character.GetId(), state) && state.grounded,
          "parented character rests before jumping");
    constexpr double jumpSpeed = 5;
    constexpr int steps = 10;
    const double startingHeight = state.position.y;
    Check(scene.SetCharacterMotion3D(character.GetId(), {}, jumpSpeed), "queue parented jump");
    auto& platformPosition = platform.GetComponent<TransformComponent>().position;
    for (int i = 0; i < steps; ++i) {
        platformPosition.x += dt;
        scene.OnUpdate(dt);
    }
    Check(scene.GetCharacterState3D(character.GetId(), state) && !state.grounded &&
              state.position.y - startingHeight > .58 &&
              std::abs(state.velocity.y - (jumpSpeed + settings.gravity3D.y * dt * steps)) < .1 &&
              std::abs(state.position.x - platformPosition.x) < .02,
          "moving parents preserve the airborne character's vertical momentum");
    const double heightBeforeTeleport = state.position.y;
    local.y += 3;
    platformPosition.x += dt;
    scene.OnUpdate(dt);
    Check(scene.GetCharacterState3D(character.GetId(), state) &&
              state.position.y > heightBeforeTeleport + 2.9 &&
              std::abs(state.velocity.y - settings.gravity3D.y * dt) < .05,
          "editing position within a moving parent is still a teleport");
}

void CapacityAndReplacement() {
    PhysicsWorld world;
    PhysicsBodyDescription bad[2];
    bad[0].entity = 1;
    bad[1].entity = 2;
    bad[0].mass = bad[1].mass = -1;
    Check(!world.Synchronize(bad) && world.GetLastError().find("#1") != std::string::npos &&
              world.GetLastError().find("#2") != std::string::npos,
          "synchronization reports more than the first invalid entity");
    std::vector<PhysicsBodyDescription> bodies(16384);
    for (size_t i = 0; i < bodies.size(); ++i) {
        bodies[i].entity = static_cast<uint32>(i + 1);
        bodies[i].position = {static_cast<float>(i % 128) * 2, static_cast<float>(i / 128) * 2, 0};
    }
    Check(world.Synchronize(bodies) && world.BodyCount() == bodies.size(),
          "the documented body capacity is available");
    CharacterController3DState character;
    RaycastHit3D hit;
    Check(world.MoveCharacter(123456, {}, {0, 5, 0}, {}, 0, .016, {}, character) &&
              world.BodyCount() == bodies.size() &&
              world.Raycast({0, 5, 2}, {0, 0, -1}, 4, hit, 0, false,
                            PhysicsQueryTargets::Characters) &&
              hit.entityId == 123456,
          "character queries do not consume the documented rigid body capacity");
    world.RemoveCharacter(123456);
    for (auto& body : bodies)
        body.entity += 16384;
    Check(world.Synchronize(bodies) && world.BodyCount() == bodies.size(),
          "a full-capacity snapshot replacement releases old bodies before allocating new ones");
    auto extra = bodies.back();
    ++extra.entity;
    bodies.push_back(extra);
    for (auto& body : bodies)
        body.entity += 32768;
    Check(!world.Synchronize(bodies) && world.BodyCount() == 16384 &&
              world.GetLastError().find("limit") != std::string::npos,
          "capacity overflow is bounded and diagnosed without a native assertion");
    Check(world.GetState(16385).has_value() && !world.GetState(bodies.front().entity),
          "capacity overflow preserves the previous complete world");
    Check(world.Synchronize({}) && world.BodyCount() == 0 && world.GetLastError().empty(),
          "a large world can be cleared and reused");
}

void StableContactIdentity() {
    for (bool planar : {false, true}) {
        PhysicsWorld world(planar);
        PhysicsBodyDescription sensor, actor;
        sensor.entity = 1;
        sensor.size = {4, 4, 4};
        sensor.trigger = true;
        actor.entity = 2;
        actor.type = BodyType::Dynamic;
        Check(world.Synchronize(std::array{sensor, actor}), "stable contact fixtures synchronize");
        world.Step(1.0 / 60, {});
        Check(world.BeganContacts().size() == 1, "a new sensor overlap starts once");
        actor.mass = 3;
        Check(world.Synchronize(std::array{sensor, actor}), "live mass edit synchronizes");
        world.Step(1.0 / 60, {});
        Check(world.BeganContacts().empty() && !world.Contacts().empty(),
              "changing mass during an overlap must not restart the gameplay trigger");
        actor.size = {.5f, .5f, .5f};
        Check(world.Synchronize(std::array{sensor, actor}), "live shape edit synchronizes");
        world.Step(1.0 / 60, {});
        Check(world.BeganContacts().empty() && !world.Contacts().empty(),
              "changing a shape while still overlapping preserves logical contact identity");
        actor.position.x = 10;
        Check(world.Synchronize(std::array{sensor, actor}), "moving out synchronizes");
        world.Step(1.0 / 60, {});
        Check(world.Contacts().empty(), "leaving the volume ends the physical overlap");
        actor.position.x = 0;
        Check(world.Synchronize(std::array{sensor, actor}), "returning synchronizes");
        world.Step(1.0 / 60, {});
        Check(world.BeganContacts().size() == 1, "a genuine re-entry starts a new trigger");
    }
}

void PlanarColliderHierarchy() {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity = {};
    Check(scene.SetSettings(settings), "planar hierarchy settings");
    auto parent = scene.CreateEntity("Parent");
    auto child = scene.CreateEntity("Planar body");
    child.GetComponent<TransformComponent>().rotation.z = .53;
    Check(scene.SetParent(child.GetId(), parent.GetId(), false), "body attaches to parent");
    child.AddComponent<BoxCollider2DComponent>();
    auto& body = child.AddComponent<Rigidbody2DComponent>();
    body.type = BodyType::Dynamic;
    body.velocity = {4, 0};
    scene.OnUpdate(settings.fixedStep);
    Check(scene.GetWorldTransform(child.GetId()).position.x > 0 &&
              scene.GetLastPhysicsError2D().empty(),
          "an ordinary parent does not prevent planar motion");
    parent.GetComponent<TransformComponent>().scale = {2, 1, 1};
    body.isGrounded = true;
    scene.OnUpdate(settings.fixedStep);
    const auto& error = scene.GetLastPhysicsError2D();
    Check(error.find("#" + std::to_string(child.GetId())) != std::string::npos &&
              error.find("sheared") != std::string::npos && !body.isGrounded,
          "a sheared planar collider reports the responsible entity and clears contact state");
    parent.GetComponent<TransformComponent>().scale = {1, 1, 1};
    const auto before = scene.GetWorldTransform(child.GetId()).position.x;
    scene.OnUpdate(settings.fixedStep);
    Check(scene.GetWorldTransform(child.GetId()).position.x > before &&
              scene.GetLastPhysicsError2D().empty(),
          "correcting the parent transform restores planar motion");
    auto& local = child.GetComponent<TransformComponent>();
    local.position.z = 3;
    local.scale.z = 2;
    parent.GetComponent<TransformComponent>().scale.z = 0;
    const auto beforeFlattening = scene.GetWorldTransform(child.GetId());
    scene.OnUpdate(settings.fixedStep);
    const auto afterFlattening = scene.GetWorldTransform(child.GetId());
    Check(afterFlattening.position.x > beforeFlattening.position.x &&
              std::abs(afterFlattening.rotation.z - beforeFlattening.rotation.z) < 1e-5 &&
              local.position.z == 3 && local.scale.z == 2 && scene.GetLastPhysicsError2D().empty(),
          "a collapsed parent Z axis leaves planar motion, rotation and authored depth intact");
}

void MixedPhysicsHierarchy() {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.physicsSubsteps = 8;
    Check(scene.SetSettings(settings), "mixed physics hierarchy settings");
    auto child = scene.CreateEntity("Planar child");
    child.GetComponent<TransformComponent>().position.x = 10;
    child.AddComponent<BoxCollider2DComponent>();
    child.AddComponent<BoxCollider3DComponent>();
    auto& planar = child.AddComponent<Rigidbody2DComponent>();
    planar.type = BodyType::Kinematic;
    planar.velocity = {3, 0};
    auto group = scene.CreateEntity("Group without a collider");
    auto parent = scene.CreateEntity("Spatial parent");
    parent.AddComponent<BoxCollider3DComponent>();
    auto& spatial = parent.AddComponent<Rigidbody3DComponent>();
    spatial.type = BodyType::Kinematic;
    spatial.velocity = {2, 0, 0};
    Check(scene.SetParent(child.GetId(), group.GetId(), false) &&
              scene.SetParent(group.GetId(), parent.GetId(), false),
          "mixed bodies are linked through a non-physics transform");

    for (int frame = 0; frame < 30; ++frame)
        scene.OnUpdate(settings.fixedStep);
    Check(std::abs(scene.GetWorldTransform(parent.GetId()).position.x - 1) < .01 &&
              std::abs(scene.GetWorldTransform(child.GetId()).position.x - 11.5) < .01 &&
              scene.GetLastPhysicsError2D().empty() && scene.GetLastPhysicsError3D().empty(),
          "mixed physics writes parent before child and gives the planar collider precedence");
    RaycastHit3D hit;
    Check(!scene.Raycast3D({11.5, 0, 2}, {0, 0, -1}, 4, hit),
          "a planar body does not also register a spatial collider");
}

void PlanarOffsetIgnoresDepthReflection() {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity = {};
    Check(scene.SetSettings(settings), "planar depth reflection settings");
    auto parent = scene.CreateEntity("Depth reflection");
    parent.GetComponent<TransformComponent>().scale.z = -1;
    auto trigger = scene.CreateEntity("Offset trigger");
    auto& collider = trigger.AddComponent<BoxCollider2DComponent>();
    collider.offset = {0, 2};
    collider.isTrigger = true;
    Check(scene.SetParent(trigger.GetId(), parent.GetId(), false), "trigger attaches to parent");
    auto actor = scene.CreateEntity("Actor");
    actor.GetComponent<TransformComponent>().position.y = 2;
    actor.AddComponent<BoxCollider2DComponent>();
    actor.AddComponent<Rigidbody2DComponent>().type = BodyType::Dynamic;
    scene.OnUpdate(settings.fixedStep);
    const auto& contacts = scene.GetCollisionEvents2D();
    Check(contacts.size() == 1 && contacts.front().isTrigger &&
              scene.GetLastPhysicsError2D().empty(),
          "reflecting depth does not move a planar collider offset to the opposite side");
}

void FlatColliderContact(bool parented) {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity = {};
    Check(scene.SetSettings(settings), "flat collider settings");
    auto wall = scene.CreateEntity("Vertical wall");
    wall.GetComponent<TransformComponent>().scale = {1, 1, 0};
    wall.GetComponent<TransformComponent>().rotation.z = ToRadians(90);
    wall.AddComponent<BoxCollider2DComponent>().size = {4, .25};
    if (parented) {
        auto parent = scene.CreateEntity("Parent");
        Check(scene.SetParent(wall.GetId(), parent.GetId(), false), "flat wall attaches to parent");
    }
    auto actor = scene.CreateEntity("Actor");
    actor.GetComponent<TransformComponent>().position = {0, 1, 0};
    actor.AddComponent<Rigidbody2DComponent>().type = BodyType::Dynamic;
    actor.AddComponent<BoxCollider2DComponent>().size = {.2f, .2f};
    scene.OnUpdate(settings.fixedStep);
    Check(scene.GetCollisionEvents2D().size() == 1 && scene.GetLastPhysicsError2D().empty(),
          "a rotated flat collider makes the same contact with or without a parent");
}

void OverflowingColliderDoesNotStopSimulation() {
    Scene authored;
    auto parent = authored.CreateEntity("Large parent");
    auto child = authored.CreateEntity("Overflowing collider");
    auto healthy = authored.CreateEntity("Healthy dynamic body");
    parent.GetComponent<TransformComponent>().position.x = 1e308;
    child.GetComponent<TransformComponent>().position.x = 1e308;
    child.AddComponent<BoxCollider3DComponent>();
    healthy.GetComponent<TransformComponent>().position.y = 5;
    healthy.AddComponent<BoxCollider3DComponent>();
    healthy.AddComponent<Rigidbody3DComponent>().type = BodyType::Dynamic;
    Check(authored.SetParent(child.GetId(), parent.GetId(), false), "overflow hierarchy links");
    std::string data;
    Scene loaded;
    Check(authored.SerializeToString(data) && loaded.DeserializeFromString(data),
          "finite local coordinates survive the scene round trip");
    const auto step = loaded.GetSettings().fixedStep;
    loaded.OnUpdate(step);
    Check(loaded.GetLastPhysicsError3D().find("non-finite world transform") != std::string::npos &&
              loaded.GetWorldTransform(healthy.GetId()).position.y < 5,
          "overflowing collider is diagnosed while other bodies keep simulating");

    loaded.GetComponent<TransformComponent>(parent.GetId()).position.x = 10;
    loaded.GetComponent<TransformComponent>(child.GetId()).position.x = 1;
    loaded.OnUpdate(step);
    RaycastHit3D hit;
    Check(loaded.GetLastPhysicsError3D().empty() &&
              loaded.Raycast3D({11, 2, 0}, {0, -1, 0}, 5, hit) && hit.entityId == child.GetId(),
          "a corrected collider rejoins the simulation");
}

void FastBodyStaysInSimulation() {
    Scene scene;
    auto settings = scene.GetSettings();
    settings.overrideGravity = true;
    settings.gravity3D = {0, -100000, 0};
    Check(scene.SetSettings(settings), "rapid acceleration settings");
    const auto entity = scene.CreateEntity("Fast rigid body");
    scene.AddComponent<BoxCollider3DComponent>(entity.GetId());
    auto& body = scene.AddComponent<Rigidbody3DComponent>(entity.GetId());
    body.type = BodyType::Dynamic;
    body.gravityScale = 100;
    scene.OnUpdate(settings.fixedStep);
    Check(body.velocity.y < -100000, "solver generates a speed above the old validation limit");
    Vec3 velocity;
    Check(scene.GetVelocity3D(entity.GetId(), velocity) && velocity.y == body.velocity.y,
          "scene velocity queries accept the solver's higher speed");
    Check(!scene.SetVelocity3D(entity.GetId(), velocity) && velocity.y == body.velocity.y,
          "explicit velocity input retains its existing limit");

    const auto first = scene.GetWorldTransform(entity.GetId()).position.y;
    scene.OnUpdate(settings.fixedStep);
    const auto second = scene.GetWorldTransform(entity.GetId()).position.y;
    RaycastHit3D hit;
    Check(second < first && scene.GetLastPhysicsError3D().empty() &&
              scene.Raycast3D({0, second + 2, 0}, {0, -1, 0}, 5, hit) &&
              hit.entityId == entity.GetId(),
          "a fast body keeps moving and remains queryable after synchronization");
}
} // namespace

int main() {
    try {
        Queries();
        CapsuleQueries();
        CapsuleSceneRoundTrip();
        CharacterRayQueries();
        CharacterBlocking();
        FirstStepCharacterBlocking();
        OverlapQueries();
        CharacterMovement();
        CharacterSlopeLimits();
        CharacterLosesRemovedSupport();
        CharacterKeepsLargeWorldVerticalVelocity();
        StreamingTerrainCollision();
        LargeWorldQueries();
        Diagnostics();
        MotionAndEdits();
        GameplayControl();
        for (const uint32 substeps : {1, 2, 4, 8}) {
            KinematicTransformCarriesBox(substeps);
            KinematicTransformCarriesCharacter(substeps, false);
            KinematicTransformCarriesCharacter(substeps, true);
        }
        ParentedCharacterKeepsJumpVelocity(1);
        ParentedCharacterKeepsJumpVelocity(8);
        SharedGroupCarriesCharacter(1);
        SharedGroupCarriesCharacter(8);
        RotatingGroupCarriesJumpingCharacter(1);
        RotatingGroupCarriesJumpingCharacter(8);
        CapacityAndReplacement();
        StableContactIdentity();
        PlanarColliderHierarchy();
        MixedPhysicsHierarchy();
        PlanarOffsetIgnoresDepthReflection();
        FlatColliderContact(false);
        FlatColliderContact(true);
        OverflowingColliderDoesNotStopSimulation();
        FastBodyStaysInSimulation();
        std::cout << "Jolt queries, diagnostics, CCD, triggers and live body edits passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
