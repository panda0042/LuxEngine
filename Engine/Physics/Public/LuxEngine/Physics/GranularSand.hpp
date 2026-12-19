#pragma once

#include <LuxEngine/Core/Math.hpp>
#include <functional>
#include <span>
#include <vector>

namespace LuxEngine {

struct SandSupport {
    double height = 0;
    Vec3 normal{0, 1, 0};
    double waterDepth = 0;
};

struct SandBurst {
    Vec3 center;
    double radius = .1;
    double speed = 1;
    double moisture = 0;
    uint32 grainCount = 256;
    Vec3 velocity{};
};

struct SandGrain {
    Vec3 position, velocity;
    double radius = 0, angle = 0, spin = 0, moisture = 0, restTime = 0;
    uint32 id = 0, units = 1;
    bool operator==(const SandGrain&) const = default;
    LUX_API double Volume() const;
    LUX_API SandGrain Part(uint32 index) const;
};

class LUX_API GranularSand {
public:
    using Ground = std::function<SandSupport(double, double)>;
    using Deposit = std::function<bool(const SandGrain&)>;

    bool Configure(uint32 capacity, uint32 seed);
    void Reset();
    double Emit(const SandBurst& burst, double availableVolume);
    bool Advance(double seconds, const Ground& ground);
    void Collect(const Deposit& deposit);
    std::span<const SandGrain> Grains() const;
    uint32 Fractures() const;

private:
    void ResolveContacts();
    uint32 capacity_ = 0, reserved_ = 0, seed_ = 0, random_ = 0, nextId_ = 0, fractures_ = 0;
    std::vector<SandGrain> grains_, staging_;
    std::vector<int32> heads_, links_;
};
} // namespace LuxEngine
