struct ScenePass {
    LuxForgeDevice* device;
    Cmd* command;
    const SceneDrawList& draws;
    uint32_t firstDraw;
    uint64_t frame;
};

void SetSceneViewport(const LuxForgeDevice* device, Cmd* cmd) {
    cmdSetViewport(cmd, 0.0f, 0.0f, static_cast<float>(device->width),
                   static_cast<float>(device->height), 0.0f, 1.0f);
    cmdSetScissor(cmd, 0, 0, device->width, device->height);
}

void DrawShadowPass(const ScenePass& pass, uint32_t entry, const VirtualShadowPlan& shadowPlan) {
    auto* device = pass.device;
    auto* cmd = pass.command;
    const GpuStageTiming timing(device, cmd, GpuTimingStage::Shadow);
    Transition(cmd, device->shadow, RESOURCE_STATE_DEPTH_WRITE);
    BindRenderTargetsDesc bind = {};
    bind.mDepthStencil.pDepthStencil = device->shadow.target;
    bind.mDepthStencil.mLoadAction = shadowPlan.preserve ? LOAD_ACTION_LOAD : LOAD_ACTION_CLEAR;
    bind.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.mLoadActionStencil = LOAD_ACTION_DONTCARE;
    bind.mDepthStencil.mStoreActionStencil = STORE_ACTION_DONTCARE;
    cmdBindRenderTargets(cmd, &bind);
    DrawVirtualShadowPages(device, cmd, pass.draws.meshes, pass.firstDraw, entry, shadowPlan);
    device->frameStats.virtualShadowPages += shadowPlan.count;
    device->frameStats.reusedShadowPages += shadowPlan.reused;
    device->frameStats.requestedShadowPages += shadowPlan.requestedPages;
    cmdBindRenderTargets(cmd, nullptr);
    Transition(cmd, device->shadow, RESOURCE_STATE_SHADER_RESOURCE);
    device->shadow.lastUsedFrame = pass.frame;
}

#if defined(DIRECT3D12)
bool CompatibleDiffuseLights(const LuxForgeDevice& device, const LuxForgeScene& scene) {
    const auto& previous = device.diffuseTemporal.pointLighting;
    const auto& current = device.pointLighting;
    if (previous.count != current.count)
        return false;
    const auto changed = [](float a, float b) { return std::abs(a - b) > .125f * std::max(a, b); };
    for (uint32_t i = 0; i < current.count; ++i) {
        const auto& a = previous.lights[i];
        const auto& b = current.lights[i];
        if (a.castsShadow != b.castsShadow || changed(a.radius, b.radius) ||
            !std::equal(a.directionOuter, a.directionOuter + 4, b.directionOuter) ||
            !std::equal(a.photometry, a.photometry + 2, b.photometry))
            return false;
        double distanceSquared = 0;
        for (unsigned axis = 0; axis < 3; ++axis) {
            if (changed(a.color[axis] * a.intensity, b.color[axis] * b.intensity))
                return false;
            const double cameraDelta = scene.temporalOrigin[axis] - device.temporal.origin[axis];
            const double delta = double(b.position[axis]) - a.position[axis] + cameraDelta;
            distanceSquared += delta * delta;
        }
        const double tolerance = .125 * std::min(a.radius, b.radius);
        if (distanceSquared > tolerance * tolerance)
            return false;
    }
    return true;
}

bool PrepareDiffuseHistory(LuxForgeDevice* device, const LuxForgeScene& scene, uint64_t frame,
                           uint8_t* constants) {
    auto& state = device->diffuseTemporal;
    std::array<float, 16> previous{};
    double displacement = 0;
    const bool history =
        state.frame != 0 && state.frame + 1 == frame && state.mode == scene.dlss &&
        state.distance == scene.rayOptions[1] && state.sun == device->sun &&
        state.rotation == scene.options[0] &&
        std::equal(state.environment.begin(), state.environment.end(), scene.environment) &&
        PreviousViewProjection(device, scene, frame, previous.data(), displacement) &&
        CompatibleDiffuseLights(*device, scene);
    state.sun = device->sun;
    state.pointLighting = device->pointLighting;
    state.mode = scene.dlss;
    state.distance = scene.rayOptions[1];
    state.rotation = scene.options[0];
    std::copy_n(scene.environment, 4, state.environment.begin());
    if (!history)
        return false;
    const float valid = 1.f;
    std::memcpy(constants + offsetof(LuxSceneData, diffuseTemporal), &valid, sizeof(valid));
    std::memcpy(constants + offsetof(LuxSceneData, previousDiffuseViewProjection), previous.data(),
                sizeof(previous));
    state.lighting[state.index].lastUsedFrame = state.guide[state.index].lastUsedFrame = frame;
    ++device->frameStats.rayDiffuseHistoryPasses;
    return true;
}
#endif

void BindRayHistory(const ScenePass& pass, BindRenderTargetsDesc& bind,
                    LuxForgeDevice::RayTemporalState& state, uint32_t output) {
    auto* cmd = pass.command;
    cmdBindRenderTargets(cmd, nullptr);
    auto& lighting = state.lighting[output];
    auto& guide = state.guide[output];
    Transition(cmd, lighting, RESOURCE_STATE_RENDER_TARGET);
    Transition(cmd, guide, RESOURCE_STATE_RENDER_TARGET);
    bind.mRenderTargetCount = 3;
    bind.mRenderTargets[0].mLoadAction = LOAD_ACTION_LOAD;
    bind.mDepthStencil.mLoadAction = LOAD_ACTION_LOAD;
    bind.mRenderTargets[1].pRenderTarget = lighting.target;
    bind.mRenderTargets[2].pRenderTarget = guide.target;
    for (unsigned i = 1; i < bind.mRenderTargetCount; ++i) {
        bind.mRenderTargets[i].mLoadAction = LOAD_ACTION_CLEAR;
        bind.mRenderTargets[i].mStoreAction = STORE_ACTION_STORE;
        bind.mRenderTargets[i].mClearValue = {{0, 0, 0, 0}};
        bind.mRenderTargets[i].mOverrideClearValue = 1;
    }
    cmdBindRenderTargets(cmd, &bind);
    SetSceneViewport(pass.device, cmd);
}

void DrawHdrPass(const ScenePass& pass, uint32_t entry, bool showSkybox, bool water,
                 bool rayTracing, LuxForgeDevice::SceneTarget& color,
                 LuxForgeDevice::SceneTarget& depth, Pipeline* const* variants = nullptr,
                 bool diffuseTemporal = false, bool reuseDepth = false) {
    auto* device = pass.device;
    auto* cmd = pass.command;
    // HDR pass. Alpha 0 marks pixels no 3D geometry touched; the tone pass skips them.
    Transition(cmd, color, RESOURCE_STATE_RENDER_TARGET);
    Transition(cmd, depth, RESOURCE_STATE_DEPTH_WRITE);
    BindRenderTargetsDesc bind = {};
    bind.mRenderTargetCount = 1;
    bind.mRenderTargets[0].pRenderTarget = color.target;
    bind.mRenderTargets[0].mLoadAction = LOAD_ACTION_CLEAR;
    bind.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
    bind.mRenderTargets[0].mClearValue = {{0.0f, 0.0f, 0.0f, 0.0f}};
    bind.mRenderTargets[0].mOverrideClearValue = 1;
    bind.mDepthStencil.pDepthStencil = depth.target;
    bind.mDepthStencil.mLoadAction = reuseDepth ? LOAD_ACTION_LOAD : LOAD_ACTION_CLEAR;
    bind.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.mLoadActionStencil = LOAD_ACTION_DONTCARE;
    bind.mDepthStencil.mStoreActionStencil = STORE_ACTION_DONTCARE;
    cmdBindRenderTargets(cmd, &bind);
    SetSceneViewport(device, cmd);
    if (showSkybox) {
        BindPipeline(device, cmd, device->pipelineSky);
        BindDescriptors(device, cmd,
                        device->frameSlot * LuxForgeDevice::kMaxLightBlocks + device->currentLight,
                        device->lightSet);
        BindDescriptors(device, cmd, entry, device->sceneSet);
        cmdDraw(cmd, 3, 0);
        ++device->frameStats.drawCalls;
    }
    const size_t end = water ? pass.draws.opaqueEnd : pass.draws.colorEnd;
    size_t begin = 0;
    if (diffuseTemporal) {
        auto& state = device->diffuseTemporal;
        state.index ^= 1u;
        BindRayHistory(pass, bind, state, state.index);
        begin = pass.draws.opaqueEnd;
        DrawColorMeshes(device, cmd, pass.draws.meshes, pass.firstDraw, 0, begin, entry, rayTracing,
                        false, state.pipelines);
        cmdBindRenderTargets(cmd, nullptr);
        auto& lighting = state.lighting[state.index];
        auto& guide = state.guide[state.index];
        Transition(cmd, lighting, RESOURCE_STATE_SHADER_RESOURCE);
        Transition(cmd, guide, RESOURCE_STATE_SHADER_RESOURCE);
        lighting.lastUsedFrame = guide.lastUsedFrame = state.frame = pass.frame;
        ++device->frameStats.rayDiffuseResolvePasses;
        if (begin < end) {
            bind.mRenderTargetCount = 1;
            cmdBindRenderTargets(cmd, &bind);
            SetSceneViewport(device, cmd);
        }
    }
    if (!diffuseTemporal || begin < end) {
        DrawColorMeshes(device, cmd, pass.draws.meshes, pass.firstDraw, begin, end, entry,
                        rayTracing, false, variants);
        cmdBindRenderTargets(cmd, nullptr);
    }
    Transition(cmd, color, RESOURCE_STATE_SHADER_RESOURCE);
    color.lastUsedFrame = depth.lastUsedFrame = pass.frame;
}

void DrawWaterPass(const ScenePass& pass, uint32_t entry, bool waterRayTracing, bool rayTracing,
                   bool compositeBlend, const WaterTemporalFrame& waterTemporal) {
    auto* device = pass.device;
    auto* cmd = pass.command;
    Transition(cmd, device->sceneDepth, RESOURCE_STATE_SHADER_RESOURCE);
    Transition(cmd, device->waterHdr, RESOURCE_STATE_RENDER_TARGET);
    Transition(cmd, device->waterDepth, RESOURCE_STATE_DEPTH_WRITE);
    // D3D12 requires initialization before drawing to a non-zeroed target.
    const LoadActionType loadAction =
        device->waterHdr.lastUsedFrame == 0 ? LOAD_ACTION_CLEAR : LOAD_ACTION_DONTCARE;
    BindRenderTargetsDesc bind = {};
    bind.mRenderTargetCount = 1;
    bind.mRenderTargets[0].pRenderTarget = device->waterHdr.target;
    bind.mRenderTargets[0].mLoadAction = loadAction;
    bind.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.pDepthStencil = device->waterDepth.target;
    bind.mDepthStencil.mLoadAction = loadAction;
    bind.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.mLoadActionStencil = LOAD_ACTION_DONTCARE;
    bind.mDepthStencil.mStoreActionStencil = STORE_ACTION_DONTCARE;
    cmdBindRenderTargets(cmd, &bind);
    SetSceneViewport(device, cmd);
    BindPipeline(device, cmd, device->pipelineOpaqueCopy);
    BindDescriptors(device, cmd, entry, device->sceneSet);
    cmdDraw(cmd, 3, 0);
    ++device->frameStats.drawCalls;
    if (waterTemporal.active)
        BindRayHistory(pass, bind, device->waterTemporal, waterTemporal.output);
    // Both the opaque snapshot and the composite are stable until subsequent frames on
    // this queue. Water writes the composite's depth before standard transparent geometry.
    DrawColorMeshes(device, cmd, pass.draws.meshes, pass.firstDraw, pass.draws.opaqueEnd,
                    pass.draws.waterEnd, entry, waterRayTracing, waterTemporal.active);
    const bool drawBlend = !compositeBlend && pass.draws.waterEnd < pass.draws.colorEnd;
    if (waterTemporal.active) {
        cmdBindRenderTargets(cmd, nullptr);
        Transition(cmd, device->waterTemporal.lighting[waterTemporal.output],
                   RESOURCE_STATE_SHADER_RESOURCE);
        Transition(cmd, device->waterTemporal.guide[waterTemporal.output],
                   RESOURCE_STATE_SHADER_RESOURCE);
        if (drawBlend) {
            bind.mRenderTargetCount = 1;
            cmdBindRenderTargets(cmd, &bind);
            SetSceneViewport(device, cmd);
        }
    }
    if (drawBlend)
        DrawColorMeshes(device, cmd, pass.draws.meshes, pass.firstDraw, pass.draws.waterEnd,
                        pass.draws.colorEnd, entry, rayTracing);
    if (!waterTemporal.active || drawBlend)
        cmdBindRenderTargets(cmd, nullptr);
    Transition(cmd, device->waterHdr, RESOURCE_STATE_SHADER_RESOURCE);
    device->waterHdr.lastUsedFrame = device->waterDepth.lastUsedFrame = pass.frame;
}

void DrawResolvedOverlays(const ScenePass& pass, uint32_t entry,
                          LuxForgeDevice::SceneTarget& currentDepth,
                          LuxForgeDevice::SceneTarget& composite, bool rayTracing) {
    auto* device = pass.device;
    auto* cmd = pass.command;
    Transition(cmd, currentDepth, RESOURCE_STATE_DEPTH_WRITE);
    BindRenderTargetsDesc bind = {};
    bind.mRenderTargetCount = 1;
    bind.mRenderTargets[0].pRenderTarget = composite.target;
    bind.mRenderTargets[0].mLoadAction = LOAD_ACTION_LOAD;
    bind.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.pDepthStencil = currentDepth.target;
    bind.mDepthStencil.mLoadAction = LOAD_ACTION_LOAD;
    bind.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.mLoadActionStencil = LOAD_ACTION_DONTCARE;
    bind.mDepthStencil.mStoreActionStencil = STORE_ACTION_DONTCARE;
    cmdBindRenderTargets(cmd, &bind);
    SetSceneViewport(device, cmd);
    DrawColorMeshes(device, cmd, pass.draws.meshes, pass.firstDraw, pass.draws.waterEnd,
                    pass.draws.colorEnd, entry, rayTracing);
    cmdBindRenderTargets(cmd, nullptr);
    Transition(cmd, composite, RESOURCE_STATE_SHADER_RESOURCE);
}

void DrawTonePass(const ScenePass& pass, uint32_t entry) {
    auto* device = pass.device;
    auto* cmd = pass.command;
    BindPass(device, false, nullptr);
    BindPipeline(device, cmd, device->pipelineTone);
    BindDescriptors(device, cmd, entry, device->sceneSet);
    cmdDraw(cmd, 3, 0);
    ++device->frameStats.drawCalls;
    device->boundPipeline = device->pipelineTone;
    device->boundTexture = 0;
}
