struct BloomConstants {
    float frameSize[4];
    float reducedSize[4];
    float inputSize[4];
    float options[4];
    float colorGrading[4];
};

static_assert(sizeof(BloomConstants) <= LuxForgeDevice::kSceneStride);

enum BloomPipeline : uint32_t {
    BloomExtract,
    BloomHorizontal,
    BloomVertical,
    BloomTone,
    BloomDownsample,
    BloomCombine
};

constexpr uint32_t kBloomPasses = 8;

void ShutdownBloom(LuxForgeDevice* device) {
    auto& bloom = device->bloom;
    if (bloom.set)
        removeDescriptorSet(device->renderer, bloom.set);
    for (auto* pipeline : bloom.pipelines)
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    for (auto* shader : bloom.shaders)
        if (shader)
            removeShader(device->renderer, shader);
    if (bloom.constants)
        removeResource(bloom.constants);
    RetireBloomTargets(device);
    bloom = {};
}

bool CreateBloomPipeline(LuxForgeDevice* device, BloomPipeline pipeline, const char* name) {
    auto& shader = device->bloom.shaders[pipeline];
    shader = LoadShader(device, "luxfullscreen.vert", name);
    if (!shader)
        return false;
    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(desc, SRT_LAYOUT_DESC(LuxBloomSrt, Persistent), NULL, NULL, NULL);
    auto& graphics = desc.mGraphicsDesc;
    RasterizerStateDesc raster = {};
    raster.mCullMode = CULL_MODE_NONE;
    DepthStateDesc noDepth = {};
    TinyImageFormat colorFormat = kHdrFormat;
    graphics.mRenderTargetCount = 1;
    graphics.pColorFormats = &colorFormat;
    graphics.pRasterizerState = &raster;
    graphics.pDepthState = &noDepth;
    graphics.mSampleCount = SAMPLE_COUNT_1;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;

    auto blend = SceneBlendState();
    blend.mSrcFactors[0] = BC_ONE;
    if (pipeline == BloomTone) {
        colorFormat = static_cast<TinyImageFormat>(device->swapChain->ppRenderTargets[0]->mFormat);
        graphics.mDepthStencilFormat = kDepthFormat;
        graphics.pBlendState = &blend;
    }
    graphics.pShaderProgram = shader;
    addPipeline(device->renderer, &desc, &device->bloom.pipelines[pipeline]);
    return device->bloom.pipelines[pipeline] != nullptr;
}

bool InitBloom(LuxForgeDevice* device) {
    auto& bloom = device->bloom;
    if (bloom.attempted)
        return bloom.ready;
    bloom.attempted = true;

    const uint32_t scenes = device->framesInFlight * LuxForgeDevice::kMaxScenePasses;
    const uint32_t entries = scenes * kBloomPasses;
    const DescriptorSetDesc set = SRT_SET_DESC(LuxBloomSrt, Persistent, entries, 0);
    addDescriptorSet(device->renderer, &set, &bloom.set);

    BufferLoadDesc constants = {};
    constants.ppBuffer = &bloom.constants;
    constants.mDesc.mSize = entries * LuxForgeDevice::kSceneStride;
    constants.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    constants.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
    constants.mDesc.mDescriptors = UniformBufferDescriptor;
    constants.mDesc.pName = "LuxForge bloom constants";
    addResource(&constants, nullptr);
    waitForAllResourceLoads();
    if (!bloom.set || !bloom.constants || !bloom.constants->pCpuMappedAddress)
        return false;

    bloom.ready = CreateBloomPipeline(device, BloomExtract, "luxbloom_extract.frag") &&
                  CreateBloomPipeline(device, BloomHorizontal, "luxbloom_horizontal.frag") &&
                  CreateBloomPipeline(device, BloomVertical, "luxbloom_vertical.frag") &&
                  CreateBloomPipeline(device, BloomTone, "luxbloom_tone.frag");
    return bloom.ready;
}

bool PrepareBloomTargets(LuxForgeDevice* device, uint32_t width, uint32_t height) {
    auto& targets = device->bloom.targets;
    if (targets[0].target)
        return true;
    if (AddSceneTarget(device, targets[0], width, height, kHdrFormat, 8, "LuxForge bloom image") &&
        AddSceneTarget(device, targets[1], width, height, kHdrFormat, 8, "LuxForge bloom scratch"))
        return true;
    RetireBloomTargets(device);
    return false;
}

bool PrepareBloomPyramid(LuxForgeDevice* device, uint32_t width, uint32_t height) {
    if (width == 1 && height == 1)
        return false;
    auto& bloom = device->bloom;
    if (!bloom.pyramidAttempted) {
        bloom.pyramidAttempted = true;
        bloom.pyramidReady = CreateBloomPipeline(device, BloomDownsample, "luxbloom_down.frag") &&
                             CreateBloomPipeline(device, BloomCombine, "luxbloom_combine.frag");
    }
    if (!bloom.pyramidReady)
        return false;
    if (bloom.pyramid[0].target)
        return true;
    for (auto& level : bloom.pyramid) {
        width = (width + 1u) / 2u;
        height = (height + 1u) / 2u;
        if (!AddSceneTarget(device, level, width, height, kHdrFormat, 8, "LuxForge bloom level")) {
            RetireBloomPyramid(device);
            return false;
        }
    }
    return true;
}

bool DrawBloomTonePass(LuxForgeDevice* device, Cmd* cmd, const LuxForgeScene& scene, uint32_t pass,
                       Texture* source, uint64_t frame) {
    const float intensity = scene.bloomOptions[1];
    const float threshold = scene.bloomOptions[2];
    if (!(scene.bloomOptions[0] > 0.5f && intensity > 0.0f && std::isfinite(intensity) &&
          threshold >= 0.0f && std::isfinite(threshold)) ||
        !InitBloom(device))
        return false;

    const uint32_t width = (device->width + 1u) / 2u;
    const uint32_t height = (device->height + 1u) / 2u;
    if (!PrepareBloomTargets(device, width, height))
        return false;

    auto& bloom = device->bloom;
    const bool multiscale =
        scene.bloomOptions[3] > 0.5f && PrepareBloomPyramid(device, width, height);
    const uint32_t sceneIndex = device->frameSlot * LuxForgeDevice::kMaxScenePasses + pass;
    const uint32_t flags =
        static_cast<uint32_t>(scene.options[2]) | (device->transparentClear ? 4u : 0u);
    uint32_t stage = 0;
    const auto bind = [&](BloomPipeline pipeline, uint32_t outputWidth, uint32_t outputHeight,
                          Texture* input, std::array<Texture*, 3> glow) {
        const uint32_t entry = sceneIndex * kBloomPasses + stage++;
        const uint32_t offset = entry * LuxForgeDevice::kSceneStride;
        const BloomConstants constants = {
            {float(device->width), float(device->height), 1.0f / float(device->width),
             1.0f / float(device->height)},
            {float(outputWidth), float(outputHeight), 1.0f / float(outputWidth),
             1.0f / float(outputHeight)},
            {float(input->mWidth), float(input->mHeight), 1.0f / float(input->mWidth),
             1.0f / float(input->mHeight)},
            {threshold, intensity, scene.camera[3], float(flags)},
            {scene.colorGrading[0], scene.colorGrading[1], scene.colorGrading[2],
             scene.colorGrading[3]}};
        std::memcpy(static_cast<uint8_t*>(bloom.constants->pCpuMappedAddress) + offset, &constants,
                    sizeof(constants));
        DescriptorDataRange range{offset, sizeof(BloomConstants), 0};
        DescriptorData descriptors[5] = {};
        descriptors[0].mIndex = SRT_RES_IDX(LuxBloomSrt, Persistent, gBloom);
        descriptors[0].ppBuffers = &bloom.constants;
        descriptors[0].pRanges = &range;
        descriptors[1].mIndex = SRT_RES_IDX(LuxBloomSrt, Persistent, gBloomInput);
        descriptors[1].ppTextures = &input;
        const uint32_t indices[3] = {SRT_RES_IDX(LuxBloomSrt, Persistent, gBloomImage),
                                     SRT_RES_IDX(LuxBloomSrt, Persistent, gBloomCoarse),
                                     SRT_RES_IDX(LuxBloomSrt, Persistent, gBloomCoarsest)};
        for (size_t i = 0; i < glow.size(); ++i) {
            if (!glow[i])
                glow[i] = input;
            descriptors[i + 2].mIndex = indices[i];
            descriptors[i + 2].ppTextures = &glow[i];
        }
        updateDescriptorSet(device->renderer, entry, bloom.set, std::size(descriptors),
                            descriptors);
        BindPipeline(device, cmd, bloom.pipelines[pipeline]);
        BindDescriptors(device, cmd, entry, bloom.set);
        cmdDraw(cmd, 3, 0);
        ++device->frameStats.drawCalls;
    };
    const auto draw = [&](BloomPipeline pipeline, LuxForgeDevice::SceneTarget& target,
                          Texture* input, std::array<Texture*, 3> glow = {}) {
        Transition(cmd, target, RESOURCE_STATE_RENDER_TARGET);
        BindRenderTargetsDesc reduced = {};
        reduced.mRenderTargetCount = 1;
        reduced.mRenderTargets[0].pRenderTarget = target.target;
        reduced.mRenderTargets[0].mLoadAction = LOAD_ACTION_CLEAR;
        reduced.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
        cmdBindRenderTargets(cmd, &reduced);
        const uint32_t targetWidth = target.target->mWidth;
        const uint32_t targetHeight = target.target->mHeight;
        cmdSetViewport(cmd, 0, 0, float(targetWidth), float(targetHeight), 0, 1);
        cmdSetScissor(cmd, 0, 0, targetWidth, targetHeight);
        bind(pipeline, targetWidth, targetHeight, input, glow);
        cmdBindRenderTargets(cmd, nullptr);
        Transition(cmd, target, RESOURCE_STATE_SHADER_RESOURCE);
        target.lastUsedFrame = frame;
        return target.target->pTexture;
    };
    auto* bright = draw(BloomExtract, bloom.targets[0], source);
    auto* horizontal = draw(BloomHorizontal, bloom.targets[1], bright);
    auto* glow = draw(BloomVertical, bloom.targets[0], horizontal);
    if (multiscale) {
        auto* quarter = draw(BloomDownsample, bloom.pyramid[0], glow);
        auto* eighth = draw(BloomDownsample, bloom.pyramid[1], quarter);
        auto* sixteenth = draw(BloomDownsample, bloom.pyramid[2], eighth);
        glow = draw(BloomCombine, bloom.targets[1], glow, {quarter, eighth, sixteenth});
    }

    BindPass(device, false, nullptr);
    bind(BloomTone, device->width, device->height, source, {glow});
    device->boundPipeline = bloom.pipelines[BloomTone];
    device->boundTexture = 0;
    return true;
}
