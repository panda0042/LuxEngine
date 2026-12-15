#pragma once

#include <LuxEngine/Scene/Scene.hpp>

namespace LuxEngine {
bool SameAuthoredComponents(const Scene& current, uint32 local, const Scene& previous,
                            uint32 source,
                            const std::unordered_map<uint32, uint32>& localReferences,
                            const std::unordered_map<uint32, uint32>& sourceReferences);
}
