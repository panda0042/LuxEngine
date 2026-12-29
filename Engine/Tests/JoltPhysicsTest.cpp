#include <LuxEngine/Core/Log.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Physics/PhysicsWorld.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void PreparedMeshes() {
    using namespace LuxEngine;
    PhysicsWorld world;
    auto mesh = std::make_shared<TriangleMeshCollider3DData>();
    mesh->vertices = {{-2, 1, -2}, {0, 1, 2}, {2, 1, -2}};
    mesh->indices = {0, 1, 2};
    PhysicsBodyDescription floor;
    floor.entity = 1;
    floor.shape = ColliderShape3D::TriangleMesh;
    floor.mesh = mesh;
    const auto ground = [&](double y) {
        RaycastHit3D hit;
        return world.BodyCount() == 1 && world.Raycast({0, 10, 0}, {0, -1, 0}, 20, hit) &&
               std::abs(hit.point.y - y) < .001;
    };
    std::array batch{floor, floor, floor};
    batch[1].entity = 2;
    batch[2].entity = 3;
    batch[2].size = {-1, 2, 1};
    Check(world.PrepareTriangleMeshes(batch, 2) && world.PreparedTriangleMeshCount() == 2 &&
              world.BodyCount() == 0,
          "prepare unique mesh scales without spawning bodies");
    Check(world.Synchronize({&floor, 1}) && ground(1), "prepared floor");
    auto malformed = std::make_shared<TriangleMeshCollider3DData>(*mesh);
    malformed->indices[2] = 3;
    batch[2].mesh = malformed;
    Check(!world.PrepareTriangleMeshes(batch, 2) && !world.GetLastError().empty() &&
              world.PreparedTriangleMeshCount() == 2 && ground(1),
          "failed preparation preserves cache and active world");
    batch[2].mesh = mesh;
    Check(world.PrepareTriangleMeshes(batch, 2) && world.GetLastError().empty() &&
              world.PreparedTriangleMeshCount() == 2 && ground(1),
          "corrected preparation replaces without duplicates");
    Check(world.Synchronize({}) && world.Synchronize({&batch[2], 1}) && ground(2),
          "re-enter mirrored region");
    floor.size.y = 3;
    Check(world.Synchronize({&floor, 1}) && ground(3), "uncached scale cooks normally");
    Check(world.PrepareTriangleMeshes({}) && !world.PreparedTriangleMeshCount() && ground(3),
          "release prepared meshes without removing active bodies");
    Check(!PhysicsWorld(true).PrepareTriangleMeshes(batch), "reject planar meshes");
}

void FastTriggers() {
    using namespace LuxEngine;
    for (bool planar : {false, true}) {
        for (uint32 workers : {0u, 3u}) {
            PhysicsWorld world(planar);
            world.ConfigureSimulation(workers, true);
            std::array<PhysicsBodyDescription, 4> bodies;
            const double origin = 1e9;
            for (size_t i = 0; i < 3; ++i) {
                bodies[i].entity = static_cast<uint32>(i + 1);
                bodies[i].trigger = true;
                bodies[i].size = {.1, 1, 1};
                bodies[i].position = {origin + double(i) - .5, i == 2 ? 2. : 0., 0};
            }
            auto& mover = bodies.back();
            mover.entity = 4;
            mover.type = BodyType::Dynamic;
            mover.position = {origin - 2, 0, 0};
            mover.size = {.2, .2, .2};
            mover.velocity = {240, 0, 0};
            for (int direction : {1, -1}) {
                Check(world.Synchronize(bodies), "fast trigger fixture");
                world.Step(1.0 / 60, {});
                const auto& events = world.BeganContacts();
                Check(events.size() == 2 && world.Contacts().empty(),
                      "one substep reports both crossed triggers but no resting overlap");
                for (size_t i = 0; i < events.size(); ++i) {
                    const auto& hit = events[i];
                    const auto id = direction > 0 ? 1u + i : 2u - i;
                    Check(hit.entityA == mover.entity && hit.entityB == id && hit.isTrigger &&
                              direction * hit.normal.x > .9 &&
                              std::abs(hit.point.x - bodies[id - 1].position.x) < .06,
                          "swept events preserve order, position and normal");
                }
                const auto state = world.GetState(mover.entity);
                Check(state && std::abs(state->position.x - (origin + direction * 2)) < .01 &&
                          !state->grounded,
                      "sensor crossings do not change motion");
                mover.position = state->position;
                mover.velocity.x *= -1;
            }
            mover.velocity = {};
            Check(world.Synchronize(bodies), "stop outside triggers");
            world.Step(1.0 / 60, {});
            Check(world.BeganContacts().empty(), "no ghost crossing after stopping");
            mover.position.x = origin + 2;
            Check(world.Synchronize(bodies), "teleport across triggers");
            world.Step(1.0 / 60, {});
            Check(world.BeganContacts().empty(), "synchronization is not a swept movement");

            mover.velocity.x = -90;
            Check(world.Synchronize(bodies), "land inside a sensor");
            world.Step(1.0 / 60, {});
            size_t touches = world.BeganContacts().size();
            mover.position = world.GetState(mover.entity)->position;
            mover.velocity = {};
            Check(world.Synchronize(bodies), "rest inside the sensor");
            for (int i = 0; i < 5; ++i) {
                world.Step(1.0 / 60, {});
                touches += world.BeganContacts().size();
            }
            Check(touches == 1 && world.Contacts().size() == 1,
                  "landing inside a trigger must not double-count the subsequent Jolt contact");

            auto& wall = bodies[2];
            wall.trigger = false;
            wall.position = {origin - 1.5, 0, 0};
            mover.position.x = origin - 2;
            mover.velocity.x = 240;
            Check(world.Synchronize(bodies), "blocking wall before the gates");
            world.Step(1.0 / 60, {});
            Check(world.GetState(mover.entity)->position.x < origin - 1 &&
                      std::none_of(
                          world.BeganContacts().begin(), world.BeganContacts().end(),
                          [](const auto& hit) { return hit.isTrigger; }),
                  "sweep uses actual movement stopped by a wall, not the requested displacement");
        }
    }
}

void RestingContacts() {
    using namespace LuxEngine;
    for (bool planar : {false, true}) {
        for (uint32 workers : {0u, 3u}) {
            PhysicsWorld world(planar);
            world.ConfigureSimulation(workers, true);
            std::array<PhysicsBodyDescription, 2> bodies;
            bodies[0].entity = 10;
            bodies[0].position = {0, -.5, 0};
            bodies[0].size = {10, 1, 10};
            bodies[1].entity = 20;
            bodies[1].type = BodyType::Dynamic;
            bodies[1].position = {0, 2, 0};
            Check(world.Synchronize(bodies), "resting contact setup");
            const auto step = [&] { world.Step(1.0 / 60, {0, -9.81, 0}); };
            size_t starts = 0;
            for (int i = 0; i < 240; ++i) {
                step();
                starts += world.BeganContacts().size();
            }
            Check(starts == 1 && world.Contacts().size() == 1 && world.GetState(20)->grounded,
                  "sleep preserves the current contact without a second begin event");
            const auto last = world.Contacts().front();
            world.Step(0, {});
            Check(world.Contacts().empty() && world.BeganContacts().empty(),
                  "invalid steps do not publish contacts");
            step();
            Check(world.Contacts().size() == 1 && world.BeganContacts().empty() &&
                      world.Contacts().front().entityA == last.entityA &&
                      world.Contacts().front().entityB == last.entityB &&
                      world.Contacts().front().normal.y == last.normal.y &&
                      world.Contacts().front().point.y == last.point.y,
                  "the last sleeping point and normal survive a skipped step");
            for (int i = 0; i < 60; ++i) {
                step();
                Check(world.Contacts().size() == 1 && world.BeganContacts().empty() &&
                          world.GetState(20)->grounded,
                      "an idle world retains contact without repeated starts");
            }
            world.Step(1.0 / 60, {0, 9.81, 0});
            for (int i = 0; i < 30; ++i)
                world.Step(1.0 / 60, {0, 9.81, 0});
            Check(world.Contacts().empty() && !world.GetState(20)->grounded &&
                      world.GetState(20)->position.y > 1,
                  "gravity changes invalidate idle contact state");
            for (int i = 0; i < 240; ++i)
                step();
            Check(world.Contacts().size() == 1 && world.GetState(20)->grounded,
                  "the body settles again after restoring gravity");
            world.ConfigureSimulation(workers, false);
            step();
            Check(!world.Contacts().empty() && world.BeganContacts().empty(),
                  "waking a retained pair does not emit a new collision");
            world.Remove(10);
            Check(world.Contacts().empty(), "removed body cannot retain a sleeping contact");
            step();
            Check(world.Contacts().empty() && !world.GetState(20)->grounded,
                  "missing support clears both contact and grounding");
        }
    }
}

void StackStability() {
    using namespace LuxEngine;
    PhysicsWorld world;
    std::array<PhysicsBodyDescription, 11> stack{};
    stack[0].entity = 1;
    stack[0].position = {0, -.5, 0};
    stack[0].size = {60, 1, 60};
    for (uint32 i = 1; i < stack.size(); ++i) {
        stack[i].entity = i + 1;
        stack[i].position = {0, i - .5, 0};
        stack[i].type = BodyType::Dynamic;
    }
    Check(world.Synchronize(stack), "stack initialization failed");
    double sag = 0, speed = 0;
    for (int i = 0; i < 600; ++i) {
        world.Step(1.0 / 60, {0, -9.81, 0});
        if (i < 300)
            continue;
        const auto top = world.GetState(11);
        Check(top && std::isfinite(top->position.y) && std::isfinite(top->velocity.y),
              "stack lost its top body");
        sag = std::max(sag, std::abs(top->position.y - 9.5));
        speed = std::max(speed, std::abs(top->velocity.y));
    }
    std::cout << "stack max deviation=" << sag << " max speed=" << speed << '\n';
    Check(sag < .015 && speed < .03, "settled stack sinks or oscillates");
}

void RecoverFromColliderConflict() {
    using namespace LuxEngine;
    Scene scene;
    auto invalid = scene.CreateEntity("Capsule");
    invalid.GetComponent<TransformComponent>().position.x = 3;
    invalid.AddComponent<CapsuleCollider3DComponent>();
    const auto healthy = scene.CreateEntity("Box").GetId();
    scene.AddComponent<BoxCollider3DComponent>(healthy);
    const auto step = scene.GetSettings().fixedStep;
    scene.OnUpdate(step);
    RaycastHit3D hit;
    Check(scene.Raycast3D({3, 5, 0}, {0, -1, 0}, 6, hit), "valid capsule is queryable");
    invalid.AddComponent<BoxCollider3DComponent>();
    Check(!scene.Raycast3D({3, 5, 0}, {0, -1, 0}, 6, hit),
          "adding a conflicting shape drops the previous native body immediately");
    std::string saved;
    Check(!scene.SerializeToString(saved), "a conflicting shape cannot become a saved scene");
    scene.OnUpdate(step);
    Check(!scene.GetLastPhysicsError3D().empty() &&
              scene.Raycast3D({0, 5, 0}, {0, -1, 0}, 6, hit) && hit.entityId == healthy,
          "a conflicting entity is diagnosed while healthy entities stay queryable");
    invalid.RemoveComponent<BoxCollider3DComponent>();
    scene.OnUpdate(step);
    Check(scene.GetLastPhysicsError3D().empty() && scene.Raycast3D({3, 5, 0}, {0, -1, 0}, 6, hit) &&
              hit.entityId == invalid.GetId(),
          "removing the conflicting component restores capsule simulation");
}

void GravityFactorWakesBody() {
    using namespace LuxEngine;
    for (const bool planar : {false, true}) {
        PhysicsWorld world(planar);
        world.ConfigureSimulation(0, true);
        PhysicsBodyDescription body;
        body.entity = 1;
        body.type = BodyType::Dynamic;
        body.position = {0, 10, 0};
        body.gravityScale = 0;
        double step = 1.0 / 60;
        const auto sync = [&] { return world.Synchronize(std::span(&body, 1)); };
        Check(sync(), "Create body without gravity");
        for (int i = 0; i < 240; ++i)
            world.Step(step, {0, -9.81, 0});
        Check(world.GetState(1)->position.y == 10, "Zero gravity must keep the body at rest");
        body.gravityScale = 1;
        Check(sync(), "Update the gravity factor");
        for (int i = 0; i < 60; ++i)
            world.Step(step, {0, -9.81, 0});
        const auto state = world.GetState(1);
        Check(state && state->position.y < 6 && state->velocity.y < -9,
              "Changing the gravity factor must wake the body");
    }
}

void SmallBodies() {
    using namespace LuxEngine;
    for (const bool planar : {false, true})
        for (const double origin : {0., 1e9, 1e12})
            for (const int fps : {30, 60, 120})
                for (const uint32 substeps : {1u, 4u})
                    for (const double size : {.01, .019, .02, .1, 1.}) {
                        Scene scene;
                        auto settings = scene.GetSettings();
                        settings.overrideGravity = true;
                        settings.gravity = {0, -9.81};
                        settings.gravity3D = {0, -9.81, 0};
                        settings.physicsSubsteps = substeps;
                        Check(scene.SetSettings(settings), "small body settings");
                        auto floor = scene.CreateEntity("Floor");
                        floor.GetComponent<TransformComponent>().position = {origin, origin - .5,
                                                                             0};
                        auto box = scene.CreateEntity("Small box");
                        auto& transform = box.GetComponent<TransformComponent>();
                        transform.position = {origin + .125, origin + 3, 0};
                        transform.scale = {size, size, size};
                        if (planar) {
                            floor.AddComponent<BoxCollider2DComponent>().size = {20, 1};
                            box.AddComponent<BoxCollider2DComponent>();
                            box.AddComponent<Rigidbody2DComponent>();
                        } else {
                            floor.AddComponent<BoxCollider3DComponent>().size = {20, 1, 20};
                            box.AddComponent<BoxCollider3DComponent>();
                            box.AddComponent<Rigidbody3DComponent>();
                        }
                        std::string snapshot;
                        Check(scene.SerializeToString(snapshot), "small body scene can be saved");
                        bool contact = false;
                        for (int frame = 0; frame < fps * 2; ++frame) {
                            scene.OnUpdate(1. / fps);
                            contact |= planar ? !scene.GetCollisionEvents2D().empty()
                                              : !scene.GetCollisionEvents3D().empty();
                        }
                        const double height = transform.position.y - origin;
                        if (!contact || std::abs(height - size * .5) >= .04) {
                            std::cerr << "small body: planar=" << planar << " origin=" << origin
                                      << " fps=" << fps << " substeps=" << substeps
                                      << " size=" << size << " height=" << height << '\n';
                            throw std::runtime_error("small authored body lost its simulation");
                        }
                    }
    Scene invalid;
    auto box = invalid.CreateEntity("Collapsed collider");
    box.AddComponent<BoxCollider3DComponent>();
    box.GetComponent<TransformComponent>().scale = {};
    const auto before = Log::ReadAfter(0);
    const auto cursor = before.empty() ? 0 : before.back().sequence;
    invalid.OnUpdate(1. / 60);
    const auto warning = Log::ReadAfter(cursor);
    Check(warning.size() == 1 && warning.front().level == LogLevel::Warn &&
              warning.front().message.find("#1") != std::string::npos,
          "invalid world collider reports its entity instead of silently disappearing");
    invalid.OnUpdate(1. / 60);
    Check(Log::ReadAfter(warning.front().sequence).empty(),
          "unchanged invalid collider does not flood the editor console");
}

int Run(int, char**) {
    using namespace LuxEngine;
    {
        PhysicsWorld world;
        world.ConfigureSimulation(3, true);
        std::array<PhysicsBodyDescription, 18> bodies;
        bodies[0].entity = 1;
        bodies[0].position = {0, -.5, 0};
        bodies[0].size = {40, 1, 20};
        for (size_t i = 1; i < bodies.size(); ++i) {
            bodies[i].entity = static_cast<uint32>(i + 1);
            bodies[i].type = BodyType::Dynamic;
            bodies[i].position = {double(i) * 2 - 16, 3, 0};
        }
        Check(world.Synchronize(bodies), "Parallel sleeping world synchronizes");
        bool contacted = false;
        for (int i = 0; i < 240; ++i) {
            world.Step(1.0 / 60, {0, -9.81, 0});
            contacted |= !world.BeganContacts().empty();
        }
        Check(contacted && world.GetState(2)->grounded && world.GetState(2)->position.y > .4,
              "Sleeping bodies preserve grounding after parallel contact collection");
        world.Remove(1);
        for (int i = 0; i < 30; ++i)
            world.Step(1.0 / 60, {0, -9.81, 0});
        Check(world.GetState(2)->position.y < .1 && !world.GetState(2)->grounded,
              "Removing the support wakes sleeping dynamics");
        world.ConfigureSimulation(0, false);
    }
    {
        PhysicsWorld world;
        PhysicsBodyDescription body;
        body.entity = 1;
        const std::span bodies{&body, 1};
        const auto hitsAt = [&](double x) {
            RaycastHit3D hit;
            return world.Raycast({x, 0, 4}, {0, 0, -1}, 8, hit);
        };
        Check(world.Synchronize(bodies) && hitsAt(0), "initial collision shape is at the origin");
        body.position.x = 10;
        Check(world.Synchronize(bodies) && hitsAt(10) && world.GetState(1)->position.x == 10,
              "immediate synchronization publishes the moved body");
        body.position.x = 0;
        Check(world.Synchronize(bodies) && hitsAt(0) && !hitsAt(10),
              "a second synchronization before stepping restores the collision shape");
        world.Step(1.0 / 60, {});
        Check(world.GetState(1)->position.x == 0, "stepping retains the latest synchronized pose");
    }
    for (bool planar : {false, true}) {
        for (const double skipped : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                                     std::numeric_limits<double>::infinity(), 1.0 / 120}) {
            Scene scene;
            auto settings = scene.GetSettings();
            settings.overrideGravity = true;
            settings.gravity = {};
            settings.gravity3D = {};
            Check(scene.SetSettings(settings), "contact lifetime settings");
            auto sensor = scene.CreateEntity("Contact sensor");
            auto actor = scene.CreateEntity("Contact actor");
            if (planar) {
                sensor.AddComponent<BoxCollider2DComponent>().isTrigger = true;
                actor.AddComponent<BoxCollider2DComponent>();
                actor.AddComponent<Rigidbody2DComponent>().velocity = {1, 0};
            } else {
                sensor.AddComponent<BoxCollider3DComponent>().isTrigger = true;
                actor.AddComponent<BoxCollider3DComponent>();
                actor.AddComponent<Rigidbody3DComponent>().velocity = {1, 0, 0};
            }
            scene.OnUpdate(1.0 / 60);
            Check(planar ? !scene.GetCollisionEvents2D().empty()
                         : !scene.GetCollisionEvents3D().empty(),
                  "contact lifetime fixture must produce an event");
            const auto before = scene.GetWorldTransform(actor.GetId()).position;
            scene.OnUpdate(skipped);
            Check(scene.GetCollisionEvents2D().empty() && scene.GetCollisionEvents3D().empty(),
                  "updates without a physics step must not replay previous collision events");
            const auto after = scene.GetWorldTransform(actor.GetId()).position;
            Check(after.x == before.x && after.y == before.y && after.z == before.z,
                  "updates without a physics step must preserve body poses");
            scene.OnUpdate(1.0 / 60);
            Check(scene.GetCollisionEvents2D().empty() && scene.GetCollisionEvents3D().empty(),
                  "continued contact after a skipped update must not restart the trigger");
        }
    }
    RestingContacts();
    PreparedMeshes();
    FastTriggers();
    StackStability();
    RecoverFromColliderConflict();
    GravityFactorWakesBody();
    SmallBodies();
    for (const bool planar : {false, true}) {
        PhysicsWorld world(planar);
        PhysicsBodyDescription floor;
        floor.entity = 1;
        floor.size = {20, 1, 20};
        floor.position = {0, -.5f, 0};
        PhysicsBodyDescription box;
        box.entity = 2;
        box.type = BodyType::Dynamic;
        box.position = {0, 3, planar ? 12.f : 0};
        std::array descriptions{floor, box};
        Check(world.Synchronize(descriptions), "Jolt body creation failed");
        bool contact = false;
        for (unsigned i = 0; i < 240; ++i) {
            world.Step(1.0 / 60, {0, -9.81f, 0});
            contact |= !world.BeganContacts().empty();
        }
        const auto state = world.GetState(2);
        Check(state && state->position.y > .45f && state->position.y < .55f,
              "Jolt box did not rest on the authored floor");
        Check(contact && state->grounded, "Jolt contact/grounding missing");
        if (planar)
            Check(std::abs(state->position.z) < .001f, "Plane2D escaped XY");
        const auto before = *state;
        world.Step(-1, {0, -9.81f, 0});
        Check(world.GetState(2)->position.y == before.position.y,
              "Invalid timestep changed a Jolt body");
        box.type = BodyType::Kinematic;
        box.position = {0, 3, 0};
        box.velocity = {2, 0, planar ? 4.f : 0};
        descriptions = {floor, box};
        Check(world.Synchronize(descriptions), "Kinematic synchronization failed");
        for (unsigned i = 0; i < 60; ++i)
            world.Step(1.0 / 60, {0, -9.81f, 0});
        const auto kinematic = *world.GetState(2);
        Check(std::abs(kinematic.position.x - 2) < .01f &&
                  std::abs(kinematic.position.y - 3) < .01f,
              "Kinematic Jolt motion was affected by gravity");
        if (planar)
            Check(std::abs(kinematic.position.z) < .001f, "Planar velocity escaped XY");
        box.type = BodyType::Dynamic;
        box.position = {0, 3, 0};
        box.velocity = {};
        floor.trigger = true;
        descriptions = {floor, box};
        Check(world.Synchronize(descriptions), "Trigger synchronization failed");
        bool trigger = false;
        for (unsigned i = 0; i < 90; ++i) {
            world.Step(1.0 / 60, {0, -9.81f, 0});
            for (const auto& event : world.BeganContacts())
                trigger |= event.isTrigger;
        }
        Check(trigger && world.GetState(2)->position.y < -2,
              "Jolt trigger blocked the falling body");
        box.velocity.x = std::numeric_limits<float>::quiet_NaN();
        descriptions = {floor, box};
        Check(!world.Synchronize(descriptions) && !world.GetState(2) &&
                  !world.GetLastError().empty(),
              "Invalid Jolt body was retained");
        world.Remove(1);
        Check(world.BodyCount() == 0 && world.BeganContacts().empty(),
              "Jolt removal retained stale contact data");
    }
    Scene scene;
    auto floor = scene.CreateEntity("Floor");
    floor.GetComponent<TransformComponent>().position = {0, -.5f, 0};
    floor.AddComponent<BoxCollider3DComponent>().size = {12, 1, 12};
    auto box = scene.CreateEntity("Box");
    box.GetComponent<TransformComponent>().position = {0, 4, 0};
    box.AddComponent<BoxCollider3DComponent>();
    box.AddComponent<Rigidbody3DComponent>();
    bool event = false;
    for (unsigned i = 0; i < 240; ++i) {
        scene.OnUpdate(1.0 / 60);
        event |= !scene.GetCollisionEvents3D().empty();
    }
    Check(event, "Scene did not expose 3D collision events");
    Check(scene.GetWorldTransform(box.GetId()).position.y > .45f,
          "Scene body fell through Jolt floor");
    std::string saved;
    Check(scene.SerializeToString(saved), "Jolt scene cannot be serialized");
    Scene loaded;
    Check(loaded.DeserializeFromString(saved), "Jolt scene cannot be reloaded");
    loaded.OnUpdate(1.0 / 60);
    const auto boxId = box.GetId();
    box.GetComponent<TransformComponent>().position.y = 3;
    for (unsigned i = 0; i < 120; ++i) {
        scene.OnUpdate(1.0 / 60);
        if (!scene.GetCollisionEvents3D().empty())
            break;
    }
    Check(!scene.GetCollisionEvents3D().empty(), "Scene did not produce a renewed 3D contact");
    Check(scene.DeserializeFromString(saved) && scene.GetCollisionEvents3D().empty(),
          "Scene reload retained old 3D contact events");
    Check(scene.IsAlive(boxId), "Scene reload lost the 3D box");
    Scene replacement;
    std::string restored;
    Check(scene.SerializeToString(restored) && replacement.DeserializeFromString(restored),
          "Scene state clone failed");
    Check(scene.ApplyState(replacement), "Jolt-backed scene state application failed");
    scene.OnUpdate(1.0 / 60);
    std::cout << "Jolt 2D/3D world and scene checks passed\n";
    return 0;
}
} // namespace
LUX_ENGINE_MAIN(Run)
