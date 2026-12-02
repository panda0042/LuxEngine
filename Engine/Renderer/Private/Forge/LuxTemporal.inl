// Included from LuxForge.cpp with the scene target and descriptor helpers in scope.
Pipeline* CreateTemporalPipeline(LuxForgeDevice* device, Shader* shader, bool composite) {
    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(desc, SRT_LAYOUT_DESC(LuxTemporalSrt, Persistent), NULL, NULL, NULL);
    auto& graphics = desc.mGraphicsDesc;
    RasterizerStateDesc raster = {};
    raster.mCullMode = CULL_MODE_NONE;
    DepthStateDesc noDepth = {};
    TinyImageFormat formats[] = {kHdrFormat, kTemporalDepthFormat, kHdrFormat};
    graphics.pShaderProgram = shader;
    graphics.pRasterizerState = &raster;
    graphics.pDepthState = &noDepth;
    graphics.pColorFormats = formats;
    graphics.mRenderTargetCount = composite ? 3 : 2;
    graphics.mSampleCount = SAMPLE_COUNT_1;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
    Pipeline* pipeline = nullptr;
    addPipeline(device->renderer, &desc, &pipeline);
    return pipeline;
}

bool InitTemporal(LuxForgeDevice* device) {
    auto& temporal = device->temporal;
    if (temporal.ready)
        return true;
    if (temporal.attempted)
        return false;
    temporal.attempted = true;
    temporal.shader = LoadShader(device, "luxfullscreen.vert", "luxtemporal.frag");
    if (!temporal.shader)
        return false;
    const DescriptorSetDesc layout =
        SRT_SET_DESC(LuxTemporalSrt, Persistent, device->framesInFlight, 0);
    addDescriptorSet(device->renderer, &layout, &temporal.set);

    BufferLoadDesc constants = {};
    constants.ppBuffer = &temporal.constants;
    constants.mDesc.mSize = device->framesInFlight * LuxForgeDevice::kSceneStride;
    constants.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    constants.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
    constants.mDesc.mDescriptors = UniformBufferDescriptor;
    constants.mDesc.pName = "LuxForge temporal constants";
    addResource(&constants, nullptr);
    waitForAllResourceLoads();
    if (!temporal.set || !temporal.constants || !temporal.constants->pCpuMappedAddress)
        return false;

    temporal.pipeline = CreateTemporalPipeline(device, temporal.shader, false);
    temporal.ready = temporal.pipeline != nullptr;
    return temporal.ready;
}

bool PrepareTemporal(LuxForgeDevice* device, LuxForgeDevice::SceneTarget* composite) {
    auto& temporal = device->temporal;
    if (!InitTemporal(device))
        return false;
    if (composite && !temporal.compositePipeline) {
        if (temporal.compositeAttempted)
            return false;
        temporal.compositeAttempted = true;
        temporal.compositeShader =
            LoadShader(device, "luxfullscreen.vert", "luxtemporal_composite.frag");
        if (!temporal.compositeShader)
            return false;
        temporal.compositePipeline = CreateTemporalPipeline(device, temporal.compositeShader, true);
        if (!temporal.compositePipeline)
            return false;
    }
    if (composite && !composite->target &&
        !AddSceneTarget(device, *composite, device->width, device->height, kHdrFormat, 8,
                        "LuxForge temporal overlay"))
        return false;
    if (temporal.color[0].target)
        return true;
    for (unsigned i = 0; i < 2; ++i) {
        if (!AddSceneTarget(device, temporal.color[i], device->width, device->height, kHdrFormat, 8,
                            "LuxForge temporal color") ||
            !AddSceneTarget(device, temporal.depth[i], device->width, device->height,
                            kTemporalDepthFormat, 8, "LuxForge temporal depth")) {
            RetireTemporal(device);
            return false;
        }
    }
    return true;
}

bool PrepareMotion(LuxForgeDevice* device) {
    auto& temporal = device->temporal;
    if (!temporal.motionAttempted) {
        temporal.motionAttempted = true;
        temporal.motionShader = LoadShader(device, "luxmotion.vert", "luxmotion.frag");
        if (!temporal.motionShader)
            return false;

        PipelineDesc desc = {};
        desc.mType = PIPELINE_TYPE_GRAPHICS;
        PIPELINE_LAYOUT_DESC(desc, SRT_LAYOUT_DESC(LuxSceneSrt, Persistent),
                             SRT_LAYOUT_DESC(LuxSceneSrt, PerFrame),
                             SRT_LAYOUT_DESC(LuxSceneSrt, PerBatch),
                             SRT_LAYOUT_DESC(LuxSceneSrt, PerDraw));
        VertexLayout layout;
        MeshVertexLayout(layout);
        layout.mBindingCount = 2;
        layout.mBindings[1].mStride = LuxForgeDevice::kVertexStride;
        layout.mAttribCount = 5;
        layout.mAttribs[4] = layout.mAttribs[0];
        layout.mAttribs[4].mSemantic = SEMANTIC_TEXCOORD1;
        layout.mAttribs[4].mLocation = 4;
        layout.mAttribs[4].mBinding = 1;
        auto& graphics = desc.mGraphicsDesc;
        RasterizerStateDesc raster = {};
        DepthStateDesc depth = {};
        depth.mDepthTest = true;
        depth.mDepthFunc = CMP_EQUAL;
        TinyImageFormat format = kMotionFormat;
        graphics.pShaderProgram = temporal.motionShader;
        graphics.pVertexLayout = &layout;
        graphics.pRasterizerState = &raster;
        graphics.pDepthState = &depth;
        graphics.pColorFormats = &format;
        graphics.mRenderTargetCount = 1;
        graphics.mDepthStencilFormat = kDepthFormat;
        graphics.mSampleCount = SAMPLE_COUNT_1;
        graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
        for (unsigned variant = 0; variant < 4; ++variant) {
            raster.mCullMode = variant & 2u ? CULL_MODE_NONE : CULL_MODE_BACK;
            raster.mFrontFace = variant & 1u ? FRONT_FACE_CW : FRONT_FACE_CCW;
            addPipeline(device->renderer, &desc, &temporal.motionPipelines[variant]);
            if (!temporal.motionPipelines[variant])
                return false;
        }
        temporal.motionReady = true;
    }
    return temporal.motionReady &&
           (temporal.motion.target ||
            AddSceneTarget(device, temporal.motion, device->width, device->height, kMotionFormat,
                           16, "LuxForge temporal motion"));
}

float RadicalInverse(unsigned index, unsigned base) {
    float value = 0, place = 1;
    while (index) {
        place /= float(base);
        value += float(index % base) * place;
        index /= base;
    }
    return value;
}

struct TemporalHistory {
    std::array<float, 16> viewProjection{};
    bool valid = false;
};

TemporalHistory GetTemporalHistory(const LuxForgeDevice* device, const LuxForgeScene& scene,
                                   uint64_t frame) {
    const auto& temporal = device->temporal;
    std::array<double, 3> displacement{};
    double distanceSquared = 0, alignment = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        displacement[axis] = scene.temporalOrigin[axis] - temporal.origin[axis];
        distanceSquared += displacement[axis] * displacement[axis];
        alignment += scene.forward[axis] * temporal.forward[axis];
    }
    TemporalHistory history;
    history.valid = temporal.frame != 0 && temporal.frame + 1 == frame &&
                    temporal.view == scene.temporalView &&
                    temporal.environment == scene.environmentMap &&
                    distanceSquared < 24.0 * 24.0 && alignment > 0.75;
    if (history.valid) {
        history.viewProjection = temporal.matrix;
        for (unsigned row = 0; row < 4; ++row) {
            double translation = history.viewProjection[12 + row];
            for (unsigned axis = 0; axis < 3; ++axis)
                translation += double(history.viewProjection[4 * axis + row]) * displacement[axis];
            history.viewProjection[12 + row] = float(translation);
        }
    }
    return history;
}

Texture* ResolveTemporal(LuxForgeDevice* device, Cmd* cmd, const LuxForgeScene& scene,
                         LuxForgeDevice::SceneTarget& color, LuxForgeDevice::SceneTarget& depth,
                         LuxForgeDevice::SceneTarget* opaqueDepth,
                         LuxForgeDevice::SceneTarget* composite, const std::array<float, 2>& jitter,
                         const TemporalHistory& history, bool motion, uint64_t frame,
                         Texture* dedicatedWaterHistory) {
    auto& temporal = device->temporal;
    const auto old = temporal.index;
    const unsigned output = old ^ 1u;
    std::array<float, 36> values{};
    std::copy(history.viewProjection.begin(), history.viewProjection.end(), values.begin());
    std::copy_n(scene.right, 4, values.begin() + 16);
    std::copy_n(scene.up, 4, values.begin() + 20);
    std::copy_n(scene.forward, 4, values.begin() + 24);
    values[28] = float(device->width);
    values[29] = float(device->height);
    values[30] = jitter[0];
    values[31] = jitter[1];
    values[32] = history.valid ? 1.f : 0.f;
    values[33] = opaqueDepth ? 1.f : 0.f;
    values[34] = motion ? 1.f : 0.f;
    values[35] = dedicatedWaterHistory ? 1.f : 0.f;

    const uint32_t offset = device->frameSlot * LuxForgeDevice::kSceneStride;
    std::memcpy(static_cast<uint8_t*>(temporal.constants->pCpuMappedAddress) + offset,
                values.data(), sizeof(values));
    DescriptorDataRange range{offset, LuxForgeDevice::kSceneStride, 0};
    DescriptorData params[8] = {};
    params[0].mIndex = SRT_RES_IDX(LuxTemporalSrt, Persistent, gTemporal);
    params[0].pRanges = &range;
    params[0].ppBuffers = &temporal.constants;
    Texture* textures[] = {color.target->pTexture, depth.target->pTexture,
                           (history.valid ? temporal.color[old] : color).target->pTexture,
                           (history.valid ? temporal.depth[old] : color).target->pTexture,
                           (opaqueDepth ? opaqueDepth : &depth)->target->pTexture,
                           (motion ? temporal.motion : color).target->pTexture,
                           dedicatedWaterHistory ? dedicatedWaterHistory : color.target->pTexture};
    const uint32_t slots[] = {SRT_RES_IDX(LuxTemporalSrt, Persistent, gCurrentColor),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gCurrentDepth),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gPreviousColor),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gPreviousDepth),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gTemporalOpaqueDepth),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gTemporalMotion),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gDedicatedWaterHistory)};
    for (unsigned i = 0; i < std::size(textures); ++i) {
        params[i + 1].mIndex = slots[i];
        params[i + 1].ppTextures = &textures[i];
    }
    updateDescriptorSet(device->renderer, device->frameSlot, temporal.set, std::size(params),
                        params);

    Transition(cmd, depth, RESOURCE_STATE_SHADER_RESOURCE);
    Transition(cmd, temporal.color[output], RESOURCE_STATE_RENDER_TARGET);
    Transition(cmd, temporal.depth[output], RESOURCE_STATE_RENDER_TARGET);
    BindRenderTargetsDesc targets = {};
    targets.mRenderTargetCount = 2;
    targets.mRenderTargets[0].pRenderTarget = temporal.color[output].target;
    targets.mRenderTargets[1].pRenderTarget = temporal.depth[output].target;
    if (composite) {
        Transition(cmd, *composite, RESOURCE_STATE_RENDER_TARGET);
        targets.mRenderTargetCount = 3;
        targets.mRenderTargets[2].pRenderTarget = composite->target;
    }
    for (unsigned i = 0; i < targets.mRenderTargetCount; ++i) {
        targets.mRenderTargets[i].mLoadAction = LOAD_ACTION_CLEAR;
        targets.mRenderTargets[i].mStoreAction = STORE_ACTION_STORE;
    }
    if (composite && composite->lastUsedFrame != 0)
        targets.mRenderTargets[2].mLoadAction = LOAD_ACTION_DONTCARE;
    cmdBindRenderTargets(cmd, &targets);
    cmdSetViewport(cmd, 0, 0, float(device->width), float(device->height), 0, 1);
    cmdSetScissor(cmd, 0, 0, device->width, device->height);
    BindPipeline(device, cmd, composite ? temporal.compositePipeline : temporal.pipeline);
    BindDescriptors(device, cmd, device->frameSlot, temporal.set);
    cmdDraw(cmd, 3, 0);
    cmdBindRenderTargets(cmd, nullptr);
    Transition(cmd, temporal.color[output], RESOURCE_STATE_SHADER_RESOURCE);
    Transition(cmd, temporal.depth[output], RESOURCE_STATE_SHADER_RESOURCE);

    temporal.color[output].lastUsedFrame = temporal.depth[output].lastUsedFrame = frame;
    if (history.valid)
        temporal.color[old].lastUsedFrame = temporal.depth[old].lastUsedFrame = frame;
    temporal.index = output;
    temporal.frame = frame;
    temporal.view = scene.temporalView;
    temporal.environment = scene.environmentMap;
    std::copy_n(scene.temporalOrigin, 3, temporal.origin.begin());
    std::copy_n(scene.forward, 3, temporal.forward.begin());
    std::copy_n(scene.viewProjection, 16, temporal.matrix.begin());
    ++device->frameStats.drawCalls;
    ++device->frameStats.temporalResolvePasses;
    if (history.valid)
        ++device->frameStats.temporalHistoryPasses;
    return temporal.color[output].target->pTexture;
}
