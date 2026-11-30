struct WaterTemporalFrame {
    uint32_t output = 0, effects = 0;
    bool active = false, historyValid = false;
};

#if defined(VULKAN) || defined(DIRECT3D12)
void PrepareWaterTemporalFrame(LuxForgeDevice* device, const LuxForgeScene& scene, uint64_t frame,
                               uint32_t effects, uint8_t* constants, WaterTemporalFrame& result) {
    const auto& temporal = device->waterTemporal;
    std::array<double, 3> displacement{};
    double distanceSquared = 0, alignment = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        displacement[axis] = scene.temporalOrigin[axis] - temporal.origin[axis];
        distanceSquared += displacement[axis] * displacement[axis];
        alignment += scene.forward[axis] * temporal.forward[axis];
    }

    result.output = temporal.index ^ 1u;
    result.effects = effects;
    result.active = true;
    result.historyValid = temporal.frame != 0 && temporal.frame + 1 == frame &&
                          temporal.view == scene.waterReflectionTemporal &&
                          temporal.environment == scene.environmentMap &&
                          temporal.waterEnvironment == scene.waterEnvironmentMap &&
                          temporal.effects == effects && distanceSquared < 6.0 * 6.0 &&
                          alignment > .9;

    const float options[4] = {result.historyValid ? 1.f : 0.f, 0, 0, 0};
    std::memcpy(constants + offsetof(LuxSceneData, waterTemporal), options, sizeof(options));
    if (!result.historyValid)
        return;

    auto previousProjection = temporal.matrix;
    for (unsigned row = 0; row < 4; ++row) {
        double translation = previousProjection[12 + row];
        for (unsigned axis = 0; axis < 3; ++axis)
            translation += double(previousProjection[4 * axis + row]) * displacement[axis];
        previousProjection[12 + row] = float(translation);
    }
    const float previousCamera[4] = {float(-displacement[0]), float(-displacement[1]),
                                     float(-displacement[2]), 0};
    std::memcpy(constants + offsetof(LuxSceneData, previousWaterViewProjection),
                previousProjection.data(), sizeof(previousProjection));
    std::memcpy(constants + offsetof(LuxSceneData, waterPreviousCamera), previousCamera,
                sizeof(previousCamera));
}
#endif

void RecordWaterTemporal(LuxForgeDevice* device, const LuxForgeScene& scene, uint64_t frame,
                         const WaterTemporalFrame& state) {
    auto& temporal = device->waterTemporal;
    temporal.reflection[state.output].lastUsedFrame = temporal.guide[state.output].lastUsedFrame =
        frame;
    if (state.historyValid) {
        temporal.reflection[temporal.index].lastUsedFrame =
            temporal.guide[temporal.index].lastUsedFrame = frame;
        ++device->frameStats.waterTemporalHistoryPasses;
    }
    temporal.frame = frame;
    temporal.index = state.output;
    temporal.effects = state.effects;
    temporal.view = scene.waterReflectionTemporal;
    temporal.environment = scene.environmentMap;
    temporal.waterEnvironment = scene.waterEnvironmentMap;
    std::copy_n(scene.viewProjection, 16, temporal.matrix.begin());
    std::copy_n(scene.temporalOrigin, 3, temporal.origin.begin());
    std::copy_n(scene.forward, 3, temporal.forward.begin());
    ++device->frameStats.waterTemporalResolvePasses;
}
