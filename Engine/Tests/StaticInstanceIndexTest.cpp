#include <LuxEngine/Renderer/Renderer3D/StaticInstanceIndex.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>

using namespace LuxEngine;

int main() {
    StaticInstanceIndex index;
    const Vec3 origin{1.e12, 100, -1.e12};
    std::vector<Vec3> points{origin, origin + Vec3{10, 0, 0}, origin - Vec3{10, 0, 0},
                             origin, origin + Vec3{0, 6, 8},  origin - Vec3{9.999, 0, 0}};
    std::vector<uint32> ids;
    const std::vector<uint32> expected{0, 3, 5};
    if (!index.Build(points) || !index.QuerySphere(origin, 10, ids) || ids != expected)
        return std::cerr << "Strict boundary or order mismatch\n", 1;
    points.front().x = std::numeric_limits<double>::quiet_NaN();
    if (index.Build(points) || index.QuerySphere(origin, -1, ids) ||
        index.QuerySphere(points.front(), 10, ids) || ids != expected ||
        !index.QuerySphere(origin, 10, ids) || ids != expected)
        return std::cerr << "Invalid input changed the index or query result\n", 1;
    points.clear();
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> value(-1000, 1000);
    for (int i = 0; i < 10000; ++i)
        points.push_back(origin + Vec3{value(rng), value(rng), value(rng)});
    if (!index.Build(points))
        return 1;
    for (int i = 0; i < 100; ++i) {
        const auto eye = points[i];
        const double radius = 1 + std::abs(value(rng));
        std::vector<uint32> reference;
        for (uint32 j = 0; j < points.size(); ++j) {
            const auto delta = points[j] - eye;
            if (delta.Dot(delta) < radius * radius)
                reference.push_back(j);
        }
        if (!index.QuerySphere(eye, radius, ids) || ids != reference)
            return std::cerr << "Indexed query differs from linear scan\n", 1;
    }
    return index.Build({}) && index.QuerySphere(origin, 1, ids) && ids.empty() ? 0 : 1;
}
