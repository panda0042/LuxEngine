bool ConfigureDlss(Renderer* renderer, bool initialize) {
    if (renderer->pGpu->mGpuVendorPreset.mVendorId != 0x10de)
        return false;
    std::error_code error;
    const auto* local = _wgetenv(L"LOCALAPPDATA");
    auto dataPath = local && *local ? std::filesystem::path(local)
                                    : std::filesystem::temp_directory_path(error);
    if (error)
        return false;
    dataPath /= L"LuxEngine";
    dataPath /= L"NGX";
    std::filesystem::create_directories(dataPath, error);
    if (error)
        return false;
    HMODULE module = nullptr;
    std::wstring moduleName(32768, L'\0');
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&g_NgxInitialized), &module))
        return false;
    const auto length = GetModuleFileNameW(module, moduleName.data(), DWORD(moduleName.size()));
    if (length == 0 || length >= moduleName.size())
        return false;
    moduleName.resize(length);
    const auto directory = std::filesystem::path(moduleName).parent_path();
    if (!std::filesystem::is_regular_file(directory / L"nvngx_dlss.dll", error))
        return false;
    const wchar_t* paths[] = {directory.c_str()};
    NVSDK_NGX_FeatureCommonInfo features{};
    features.PathListInfo = {paths, 1};
    constexpr NVSDK_NGX_ProjectIdDescription project{"9a4b3cb9-57a3-4af6-95df-f64965871b8b",
                                                     NVSDK_NGX_ENGINE_TYPE_CUSTOM, "LuxEngine"};
    if (!initialize) {
        NVSDK_NGX_FeatureDiscoveryInfo discovery{};
        discovery.SDKVersion = NVSDK_NGX_Version_API;
        discovery.FeatureID = NVSDK_NGX_Feature_SuperSampling;
        discovery.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        discovery.Identifier.v.ProjectDesc = project;
        discovery.ApplicationDataPath = dataPath.c_str();
        discovery.FeatureInfo = &features;
        NVSDK_NGX_FeatureRequirement requirements{};
        const auto result = NVSDK_NGX_D3D12_GetFeatureRequirements(renderer->pGpu->mDx.pGpu,
                                                                   &discovery, &requirements);
        return NVSDK_NGX_SUCCEED(result) && requirements.FeatureSupported == 0;
    }
    const auto result = NVSDK_NGX_D3D12_Init_with_ProjectID(project.ProjectId, project.EngineType,
                                                            project.EngineVersion, dataPath.c_str(),
                                                            renderer->mDx.pDevice, &features);
    g_NgxInitialized = NVSDK_NGX_SUCCEED(result);
    if (!g_NgxInitialized)
        return false;
    NVSDK_NGX_Parameter* capabilities = nullptr;
    if (NVSDK_NGX_SUCCEED(NVSDK_NGX_D3D12_GetCapabilityParameters(&capabilities))) {
        int available = 0;
        const bool supported = NVSDK_NGX_SUCCEED(capabilities->Get(
                                   NVSDK_NGX_Parameter_SuperSampling_Available, &available)) &&
                               available != 0;
        NVSDK_NGX_D3D12_DestroyParameters(capabilities);
        return supported;
    }
    return false;
}

void StopDlss(Renderer* renderer) {
    if (g_NgxInitialized)
        NVSDK_NGX_D3D12_Shutdown1(renderer->mDx.pDevice);
    g_NgxInitialized = false;
    g_NgxDlssAvailable = false;
}

void ShutdownDlss(LuxForgeDevice* device) {
    std::lock_guard lock(g_NgxMutex);
    auto& dlss = device->dlss;
    if (dlss.handle)
        NVSDK_NGX_D3D12_ReleaseFeature(dlss.handle);
    if (dlss.parameters)
        NVSDK_NGX_D3D12_DestroyParameters(dlss.parameters);
    if (dlss.set)
        removeDescriptorSet(device->renderer, dlss.set);
    if (dlss.constants)
        removeResource(dlss.constants);
    for (auto* target : {&dlss.velocity, &dlss.currentColorBias, &dlss.output, &dlss.fogColor})
        RetireTarget(device, *target);
    for (auto* pipeline : dlss.motionPipelines)
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    for (auto* shader : dlss.motionShaders)
        if (shader)
            removeShader(device->renderer, shader);
}

constexpr TinyImageFormat kDlssVelocityFormat = TinyImageFormat_R16G16_SFLOAT;
constexpr TinyImageFormat kDlssCurrentColorBiasFormat = TinyImageFormat_R8_UNORM;

bool InitDlssMotion(LuxForgeDevice* device, bool currentColorBias = false) {
    auto& dlss = device->dlss;
    const auto variant = static_cast<size_t>(currentColorBias);
    auto*& pipeline = dlss.motionPipelines[variant];
    if (dlss.shaderAttempted[variant])
        return pipeline != nullptr;
    dlss.shaderAttempted[variant] = true;
    auto*& shader = dlss.motionShaders[variant];
    shader = LoadShader(device, "luxfullscreen.vert",
                        currentColorBias ? "luxdlssmotion_coast.frag" : "luxdlssmotion.frag");
    if (!shader)
        return false;
    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(desc, SRT_LAYOUT_DESC(LuxTemporalSrt, Persistent), NULL, NULL, NULL);
    auto& graphics = desc.mGraphicsDesc;
    RasterizerStateDesc raster = {};
    raster.mCullMode = CULL_MODE_NONE;
    DepthStateDesc noDepth = {};
    TinyImageFormat formats[] = {kDlssVelocityFormat, kDlssCurrentColorBiasFormat};
    graphics.pShaderProgram = shader;
    graphics.pRasterizerState = &raster;
    graphics.pDepthState = &noDepth;
    graphics.pColorFormats = formats;
    graphics.mRenderTargetCount = currentColorBias ? 2 : 1;
    graphics.mSampleCount = SAMPLE_COUNT_1;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
    addPipeline(device->renderer, &desc, &pipeline);
    return pipeline != nullptr;
}

bool PrepareDlss(LuxForgeDevice* device, Cmd* cmd, uint32_t mode) {
    auto& dlss = device->dlss;
    if (!g_NgxDlssAvailable || dlss.failed || device->width < 32 || device->height < 32 ||
        !InitTemporal(device) || !InitDlssMotion(device))
        return false;
    std::lock_guard lock(g_NgxMutex);
    if (!g_NgxDlssAvailable || (!g_NgxInitialized && !ConfigureDlss(device->renderer, true))) {
        g_NgxDlssAvailable = false;
        return false;
    }
    if (dlss.handle &&
        (dlss.width != device->width || dlss.height != device->height || dlss.mode != mode)) {
        waitQueueIdle(device->graphicsQueue);
        NVSDK_NGX_D3D12_ReleaseFeature(dlss.handle);
        dlss.handle = nullptr;
        RetireTarget(device, dlss.velocity);
        RetireTarget(device, dlss.currentColorBias);
        RetireTarget(device, dlss.output);
        RetireTarget(device, dlss.fogColor);
        dlss.historyFrame = 0;
    }
    if (!dlss.parameters &&
        NVSDK_NGX_FAILED(NVSDK_NGX_D3D12_GetCapabilityParameters(&dlss.parameters))) {
        dlss.failed = true;
        return false;
    }
    if (!dlss.handle) {
        NVSDK_NGX_DLSS_Create_Params creation{};
        creation.Feature.InWidth = creation.Feature.InTargetWidth = device->width;
        creation.Feature.InHeight = creation.Feature.InTargetHeight = device->height;
        creation.Feature.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_DLAA;
        if (mode >= 2 && mode <= 4) {
            creation.Feature.InPerfQualityValue =
                mode == 4   ? NVSDK_NGX_PerfQuality_Value_UltraPerformance
                : mode == 3 ? NVSDK_NGX_PerfQuality_Value_MaxPerf
                            : NVSDK_NGX_PerfQuality_Value_MaxQuality;
            unsigned maxWidth = 0, maxHeight = 0, minWidth = 0, minHeight = 0;
            float sharpness = 0.f;
            const auto optimum = NGX_DLSS_GET_OPTIMAL_SETTINGS(
                dlss.parameters, device->width, device->height, creation.Feature.InPerfQualityValue,
                &creation.Feature.InWidth, &creation.Feature.InHeight, &maxWidth, &maxHeight,
                &minWidth, &minHeight, &sharpness);
            if (NVSDK_NGX_FAILED(optimum) || creation.Feature.InWidth < 32 ||
                creation.Feature.InHeight < 32 || creation.Feature.InWidth >= device->width ||
                creation.Feature.InHeight >= device->height)
                return false;
        }
        creation.InFeatureCreateFlags =
            NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
            NVSDK_NGX_DLSS_Feature_Flags_AutoExposure | NVSDK_NGX_DLSS_Feature_Flags_AlphaUpscaling;
        const auto result = NGX_D3D12_CREATE_DLSS_EXT(cmd->mDx.pCmdList, 1, 1, &dlss.handle,
                                                      dlss.parameters, &creation);
        luxForgeRestoreD3D12Bindings(cmd);
        device->boundPipeline = nullptr;
        if (NVSDK_NGX_FAILED(result)) {
            std::fprintf(stderr, "[LuxForge] NVIDIA DLSS creation failed (0x%08x)\n",
                         static_cast<unsigned>(result));
            dlss.failed = true;
            return false;
        }
        dlss.width = device->width;
        dlss.height = device->height;
        dlss.renderWidth = creation.Feature.InWidth;
        dlss.renderHeight = creation.Feature.InHeight;
        dlss.mode = mode;
        device->temporal.frame = 0;
    }
    dlss.lastUsedFrame = device->frameNumber + 1;
    return true;
}

bool PrepareDlssTargets(LuxForgeDevice* device) {
    auto& dlss = device->dlss;
    if (!dlss.set) {
        const DescriptorSetDesc desc =
            SRT_SET_DESC(LuxTemporalSrt, Persistent, device->framesInFlight, 0);
        addDescriptorSet(device->renderer, &desc, &dlss.set);
    }
    if (!dlss.constants) {
        BufferLoadDesc constants = {};
        constants.ppBuffer = &dlss.constants;
        constants.mDesc.mSize = device->framesInFlight * LuxForgeDevice::kSceneStride;
        constants.mDesc.mDescriptors = DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        constants.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        constants.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
        addResource(&constants, nullptr);
        waitForAllResourceLoads();
    }
    if (!dlss.set || !dlss.constants || !dlss.constants->pCpuMappedAddress)
        return false;
    if (!dlss.velocity.target &&
        !AddSceneTarget(device, dlss.velocity, dlss.renderWidth, dlss.renderHeight,
                        kDlssVelocityFormat, 4, "LuxForge DLSS velocity"))
        return false;
    return dlss.output.target || AddSceneTarget(device, dlss.output, dlss.width, dlss.height,
                                                kHdrFormat, 8, "LuxForge DLSS output", true);
}

Texture* ResolveDlss(LuxForgeDevice* device, Cmd* cmd, const LuxForgeScene& scene, Texture* color,
                     LuxForgeDevice::SceneTarget& depth, LuxForgeDevice::SceneTarget* opaqueDepth,
                     const std::array<float, 2>& jitter, bool validView, uint64_t frame,
                     Texture* waterResponse) {
    auto& dlss = device->dlss;
    auto& temporal = device->temporal;
    const auto offset = device->frameSlot * LuxForgeDevice::kSceneStride;
    const bool history = validView && dlss.historyFrame != 0 && dlss.historyFrame + 1 == frame;
    std::array<float, 40> values{};
    std::memcpy(values.data(),
                static_cast<const uint8_t*>(temporal.constants->pCpuMappedAddress) + offset,
                sizeof(values));
    for (unsigned col = 0; col < 4; ++col) {
        values[col * 4] -= temporal.jitter[0] * values[col * 4 + 3];
        values[col * 4 + 1] -= temporal.jitter[1] * values[col * 4 + 3];
    }
    std::copy_n(scene.right, 4, values.begin() + 16);
    std::copy_n(scene.up, 4, values.begin() + 20);
    std::copy_n(scene.forward, 4, values.begin() + 24);
    values[28] = float(device->width);
    values[29] = float(device->height);
    values[30] = jitter[0];
    values[31] = jitter[1];
    values[32] = history ? 1.f : 0.f;
    values[33] = opaqueDepth ? 1.f : 0.f;
    values[34] = 1.f;
    values[35] = waterResponse ? 1.f : 0.f;
    values[39] = opaqueDepth && scene.shoreRunup > 0.f ? 1.f : 0.f;
    std::memcpy(static_cast<uint8_t*>(dlss.constants->pCpuMappedAddress) + offset, values.data(),
                sizeof(values));
    DescriptorDataRange range{offset, LuxForgeDevice::kSceneStride, 0};
    DescriptorData params[8] = {};
    params[0].mIndex = SRT_RES_IDX(LuxTemporalSrt, Persistent, gTemporal);
    params[0].pRanges = &range;
    params[0].ppBuffers = &dlss.constants;
    Texture* textures[] = {color,
                           depth.target->pTexture,
                           color,
                           color,
                           (opaqueDepth ? opaqueDepth : &depth)->target->pTexture,
                           temporal.motion.target->pTexture,
                           waterResponse ? waterResponse : color};
    const uint32_t slots[] = {SRT_RES_IDX(LuxTemporalSrt, Persistent, gCurrentColor),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gCurrentDepth),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gPreviousColor),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gPreviousDepth),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gTemporalOpaqueDepth),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gMotionVectors),
                              SRT_RES_IDX(LuxTemporalSrt, Persistent, gShutterTiles)};
    for (unsigned i = 0; i < std::size(textures); ++i) {
        params[i + 1].mIndex = slots[i];
        params[i + 1].ppTextures = &textures[i];
    }
    updateDescriptorSet(device->renderer, device->frameSlot, dlss.set, std::size(params), params);
    const bool useBias =
        history && InitDlssMotion(device, true) &&
        (dlss.currentColorBias.target ||
         AddSceneTarget(device, dlss.currentColorBias, dlss.renderWidth, dlss.renderHeight,
                        kDlssCurrentColorBiasFormat, 1, "LuxForge DLSS history rejection"));
    Transition(cmd, depth, RESOURCE_STATE_SHADER_RESOURCE);
    if (opaqueDepth)
        Transition(cmd, *opaqueDepth, RESOURCE_STATE_SHADER_RESOURCE);
    Transition(cmd, dlss.velocity, RESOURCE_STATE_RENDER_TARGET);
    BindRenderTargetsDesc targets = {};
    targets.mRenderTargetCount = 1;
    targets.mRenderTargets[0].pRenderTarget = dlss.velocity.target;
    targets.mRenderTargets[0].mLoadAction = LOAD_ACTION_CLEAR;
    targets.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
    if (useBias) {
        Transition(cmd, dlss.currentColorBias, RESOURCE_STATE_RENDER_TARGET);
        targets.mRenderTargetCount = 2;
        targets.mRenderTargets[1].pRenderTarget = dlss.currentColorBias.target;
        targets.mRenderTargets[1].mLoadAction = LOAD_ACTION_CLEAR;
        targets.mRenderTargets[1].mStoreAction = STORE_ACTION_STORE;
    }
    cmdBindRenderTargets(cmd, &targets);
    cmdSetViewport(cmd, 0, 0, float(device->width), float(device->height), 0, 1);
    cmdSetScissor(cmd, 0, 0, device->width, device->height);
    BindPipeline(device, cmd, dlss.motionPipelines[useBias]);
    BindDescriptors(device, cmd, device->frameSlot, dlss.set);
    cmdDraw(cmd, 3, 0);
    cmdBindRenderTargets(cmd, nullptr);
    ++device->frameStats.drawCalls;
    dlss.velocity.lastUsedFrame = frame;
    if (dlss.output.lastUsedFrame == 0) {
        targets.mRenderTargetCount = 1;
        targets.mRenderTargets[0].pRenderTarget = dlss.output.target;
        cmdBindRenderTargets(cmd, &targets);
        cmdBindRenderTargets(cmd, nullptr);
    }
    Transition(cmd, dlss.velocity, RESOURCE_STATE_SHADER_RESOURCE);
    Transition(cmd, dlss.output, RESOURCE_STATE_UNORDERED_ACCESS);
    NVSDK_NGX_D3D12_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = color->mDx.pResource;
    eval.Feature.pInOutput = dlss.output.target->pTexture->mDx.pResource;
    eval.pInDepth = depth.target->pTexture->mDx.pResource;
    eval.pInMotionVectors = dlss.velocity.target->pTexture->mDx.pResource;
    if (useBias) {
        Transition(cmd, dlss.currentColorBias, RESOURCE_STATE_SHADER_RESOURCE);
        dlss.currentColorBias.lastUsedFrame = frame;
        eval.pInBiasCurrentColorMask = dlss.currentColorBias.target->pTexture->mDx.pResource;
    }
    eval.InJitterOffsetX = jitter[0] * float(device->width) * .5f;
    eval.InJitterOffsetY = -jitter[1] * float(device->height) * .5f;
    eval.InRenderSubrectDimensions = {device->width, device->height};
    eval.InReset = !history;
    NVSDK_NGX_Result result;
    {
        std::lock_guard lock(g_NgxMutex);
        result =
            NGX_D3D12_EVALUATE_DLSS_EXT(cmd->mDx.pCmdList, dlss.handle, dlss.parameters, &eval);
    }
    luxForgeRestoreD3D12Bindings(cmd);
    device->boundPipeline = nullptr;
    dlss.output.lastUsedFrame = frame;
    Transition(cmd, dlss.output, RESOURCE_STATE_SHADER_RESOURCE);
    if (NVSDK_NGX_FAILED(result)) {
        std::fprintf(stderr, "[LuxForge] NVIDIA DLSS evaluation failed (0x%08x)\n",
                     static_cast<unsigned>(result));
        dlss.failed = true;
        return nullptr;
    }
    ++device->frameStats.dlssPasses;
    device->frameStats.dlssRenderWidth = dlss.renderWidth;
    device->frameStats.dlssRenderHeight = dlss.renderHeight;
    ++device->frameStats.temporalResolvePasses;
    dlss.historyFrame = frame;
    if (history)
        ++device->frameStats.temporalHistoryPasses;
    return dlss.output.target->pTexture;
}
