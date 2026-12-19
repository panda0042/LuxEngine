#include <LuxEngine/Physics/GranularSand.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace LuxEngine {
namespace {
constexpr double Tau = 2 * std::numbers::pi;
constexpr double Bin = .006;

double Random(uint32& state) {
    state = state * 747796405u + 2891336453u;
    const uint32 bits = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return double((bits >> 22u) ^ bits) / 4294967296.;
}

bool Bounded(Vec3 v, double limit) {
    return std::abs(v.x) <= limit && std::abs(v.y) <= limit && std::abs(v.z) <= limit;
}

bool Valid(SandSupport support) {
    return std::abs(support.height) <= 1.e12 && support.waterDepth >= 0 &&
           std::isfinite(support.waterDepth) && Bounded(support.normal, 1.e6) &&
           support.normal.y > 1.e-6;
}

double SphereVolume(double radius) {
    return (4. * std::numbers::pi / 3.) * radius * radius * radius;
}

double Variation(uint32 id) {
    return Random(id);
}

uint32 BinIndex(int64 x, int64 z, uint32 mask) {
    return (uint32(x) * 0x9e3779b9u ^ uint32(z) * 0x85ebca6bu) & mask;
}

void Split(std::vector<SandGrain>& grains, size_t index, double impact) {
    const SandGrain clod = grains[index];
    const double speed = std::min(1.1, impact * .41);
    for (unsigned i = 0; i < 8; ++i) {
        SandGrain child = clod.Part(i);
        const Vec3 axis = (child.position - clod.position) * (2 / clod.radius);
        const double impulse = speed * (.28 + .23 * Variation(child.id + 179));
        child.velocity += axis * impulse;
        child.velocity.y += speed * (.49 + .37 * Variation(child.id + 711));
        child.spin += speed * (i % 2 ? 1 : -1) * 82;
        child.restTime = 0;
        if (i == 0)
            grains[index] = child;
        else
            grains.push_back(child);
    }
}
} // namespace

double SandGrain::Volume() const {
    return SphereVolume(radius);
}

SandGrain SandGrain::Part(uint32 index) const {
    if (index >= units || (units != 1 && units != 8))
        throw std::out_of_range("Invalid grain index");
    if (units == 1)
        return *this;
    const bool upper = index >= 4;
    const double phase = angle + (index % 4) * Tau / 4 + (upper ? Tau / 8 : 0.) +
                         .23 * (Variation(id + index + 181) - .5);
    const double radial = 1.23 + .25 * Variation(id + index + 93);
    const Vec3 axis{radial * std::cos(phase), upper ? .86 : -.86, radial * std::sin(phase)};
    SandGrain part = *this;
    part.id += index;
    part.units = 1;
    const double spread = .84 * (Variation(id + index % 4) - .5);
    part.radius *= .5 * std::cbrt(1. + (upper ? spread : -spread));
    part.position += axis * (radius * .5);
    part.angle += index * 2.399963;
    return part;
}

bool GranularSand::Configure(uint32 capacity, uint32 seed) {
    if (capacity == 0 || capacity > 65536)
        return false;
    GranularSand fresh;
    fresh.capacity_ = capacity;
    fresh.seed_ = fresh.random_ = seed;
    fresh.grains_.reserve(capacity);
    fresh.staging_.reserve(capacity);
    fresh.links_.resize(capacity);
    uint32 size = 16;
    while (size < capacity * 2)
        size *= 2;
    fresh.heads_.resize(size);
    *this = std::move(fresh);
    return true;
}

void GranularSand::Reset() {
    grains_.clear();
    staging_.clear();
    reserved_ = nextId_ = fractures_ = 0;
    random_ = seed_;
}

double GranularSand::Emit(const SandBurst& burst, double availableVolume) {
    if (reserved_ >= capacity_ || !Bounded(burst.center, 1.e12) || !Bounded(burst.velocity, 100) ||
        !(burst.speed > 0 && burst.speed <= 100) || !(burst.radius >= 0 && burst.radius <= 100) ||
        !(burst.moisture >= 0 && burst.moisture <= 1) ||
        !(availableVolume > 0 && std::isfinite(availableVolume)))
        return 0;
    uint32 budget = std::min(burst.grainCount, capacity_ - reserved_);
    double used = 0.;
    while (budget > 0) {
        uint32 state = random_;
        const double size = Random(state);
        const double single = .000175 + .00074 * size * size;
        const bool clump = budget >= 8 && Random(state) < .08 + .58 * burst.moisture;
        const double radius = clump ? single * 2 : single;
        const double volume = SphereVolume(radius);
        if (used + volume > availableVolume)
            break;
        const double angle = Tau * Random(state);
        const Vec3 radial{std::cos(angle), 0, std::sin(angle)};
        const double distance = burst.radius * (.89 + .26 * Random(state));
        const double speed = burst.speed * (.34 + .79 * Random(state)) * (clump ? .81 : 1.);
        SandGrain grain;
        grain.position = burst.center + radial * distance;
        grain.position.y += radius * (1 + 4 * Random(state));
        grain.velocity = burst.velocity + radial * (speed * (.41 + .48 * Random(state)));
        grain.velocity.y += speed * (.37 + .78 * Random(state));
        grain.angle = Tau * Random(state);
        grain.spin = speed * (Random(state) - .5) * 98;
        grain.radius = radius;
        grain.moisture = burst.moisture;
        grain.units = clump ? 8 : 1;
        grain.id = nextId_ + 1;
        nextId_ += grain.units;
        grains_.push_back(grain);
        random_ = state;
        used += volume;
        reserved_ += grain.units;
        budget -= grain.units;
    }
    return used;
}

void GranularSand::ResolveContacts() {
    std::fill(heads_.begin(), heads_.end(), -1);
    const auto mask = uint32(heads_.size() - 1);
    for (size_t i = 0; i < staging_.size(); ++i) {
        auto& a = staging_[i];
        const auto x = int64(std::floor(a.position.x / Bin));
        const auto z = int64(std::floor(a.position.z / Bin));
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const auto bucket = BinIndex(x + dx, z + dz, mask);
                for (int32 j = heads_[bucket]; j >= 0; j = links_[j]) {
                    auto& b = staging_[j];
                    const Vec3 delta = a.position - b.position;
                    const double distance2 = delta.Dot(delta);
                    const double radius = a.radius + b.radius;
                    if (distance2 >= radius * radius || distance2 < 1.e-20)
                        continue;
                    const double distance = std::sqrt(distance2);
                    const Vec3 n = delta * (1 / distance);
                    const double weight = b.Volume() / (a.Volume() + b.Volume());
                    const Vec3 separation = n * ((radius - distance) * .76);
                    a.position += separation * weight;
                    b.position += separation * (weight - 1);
                    const double closing = (a.velocity - b.velocity).Dot(n);
                    if (closing < 0) {
                        const Vec3 impulse = n * (-1.16 * closing);
                        a.velocity += impulse * weight;
                        b.velocity += impulse * (weight - 1);
                    }
                }
            }
        const auto key = BinIndex(x, z, mask);
        links_[i] = heads_[key];
        heads_[key] = int32(i);
    }
}

bool GranularSand::Advance(double seconds, const Ground& ground) {
    if (!(seconds > 0 && seconds <= .1) || !capacity_ || !ground)
        return false;
    if (grains_.empty())
        return true;
    staging_ = grains_;
    auto fractures = fractures_;
    const int iterations = int(std::ceil(seconds * 240.));
    const double h = seconds / iterations;
    for (int step = 0; step < iterations; ++step) {
        for (auto& grain : staging_) {
            grain.velocity.y -= 9.81 * h;
            grain.position += grain.velocity * h;
            grain.angle = std::remainder(grain.angle + grain.spin * h, Tau);
        }
        ResolveContacts();
        const auto count = staging_.size();
        for (size_t i = 0; i < count; ++i) {
            auto& g = staging_[i];
            const auto support = ground(g.position.x, g.position.z);
            if (!Valid(support))
                return false;
            const double clearance = g.position.y - support.height;
            if (clearance < support.waterDepth && support.waterDepth > 0) {
                const double damping = std::exp(-h * std::min(36., .011 / g.radius));
                g.velocity.y += 3.7 * h;
                g.velocity = g.velocity * damping;
                g.spin *= damping;
                g.moisture = 1;
            }
            if (clearance > g.radius) {
                g.restTime = 0;
                continue;
            }
            g.position.y = support.height + g.radius;
            const Vec3 n = support.normal.Normalized();
            const double speed = std::max(0., -g.velocity.Dot(n));
            const Vec3 tangent = g.velocity + n * speed;
            const double slide = std::sqrt(tangent.Dot(tangent));
            const double friction = (.61 + .35 * g.moisture) * speed;
            g.velocity = tangent * std::max(0., 1 - friction / std::max(1.e-8, slide));
            g.velocity += n * (speed < .09 ? 0 : (.31 - .18 * g.moisture) * speed);
            g.spin *= .59;
            g.restTime = g.velocity.Dot(g.velocity) < .0025 ? g.restTime + h : 0.;
            if (g.units > 1 && speed > .18 + .43 * g.moisture) {
                const auto offset = staging_.size();
                Split(staging_, i, speed);
                for (size_t k = 0; k < 8; ++k) {
                    auto& child = staging_[k == 0 ? i : offset + k - 1];
                    const auto floor = ground(child.position.x, child.position.z);
                    if (!Valid(floor))
                        return false;
                    child.position.y = std::max(child.position.y, floor.height + child.radius);
                }
                ++fractures;
            }
        }
    }
    grains_.swap(staging_);
    fractures_ = fractures;
    return true;
}

void GranularSand::Collect(const Deposit& deposit) {
    if (!deposit)
        return;
    for (size_t i = grains_.size(); i > 0; --i) {
        auto& grain = grains_[i - 1];
        if (grain.restTime < .85 || !deposit(grain))
            continue;
        reserved_ -= grain.units;
        grain = grains_.back();
        grains_.pop_back();
    }
}

std::span<const SandGrain> GranularSand::Grains() const {
    return grains_;
}

uint32 GranularSand::Fractures() const {
    return fractures_;
}
} // namespace LuxEngine
