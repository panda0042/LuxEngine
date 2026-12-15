#if defined(LUX_FORGE_TESTING)
std::atomic<bool> g_FailVisibility{false};
#endif

#if defined(DIRECT3D12)
constexpr uint32_t kMaxVisibilityRuns = LuxForgeDevice::kMaxDraws / 2;
constexpr uint32_t kBoundsOffset = 5 + kMaxVisibilityRuns;
static_assert(sizeof(LuxForgeBounds) == 32 && sizeof(IndirectDrawIndexArguments) == 20);

bool InitVisibility(LuxForgeDevice* device, LuxForgeDevice::FrameResources& frame) {
    auto& v = frame.visibility;
    if (v.set)
        return true;
    if (!device->visibilityShader) {
        ShaderLoadDesc shader{};
        shader.mComp.pFileName = "luxvisibility.comp";
        addShader(device->renderer, &shader, &device->visibilityShader);
        if (!device->visibilityShader)
            return false;
    }
    if (!device->visibilityPipeline) {
        PipelineDesc p{};
        p.mType = PIPELINE_TYPE_COMPUTE;
        PIPELINE_LAYOUT_DESC(p, SRT_LAYOUT_DESC(LuxVisibilitySrt, Persistent), NULL, NULL, NULL);
        p.mComputeDesc.pShaderProgram = device->visibilityShader;
        addPipeline(device->renderer, &p, &device->visibilityPipeline);
        if (!device->visibilityPipeline)
            return false;
    }
    const auto allocate = [](Buffer*& buffer, uint32_t count, uint32_t stride, DescriptorType type,
                             ResourceMemoryUsage usage, ResourceState state, const char* name) {
        if (!buffer) {
            BufferLoadDesc load{};
            load.ppBuffer = &buffer;
            load.mDesc.mElementCount = count;
            load.mDesc.mStructStride = stride;
            load.mDesc.mSize = uint64_t(count) * stride;
            load.mDesc.mDescriptors = type;
            load.mDesc.mStartState = state;
            load.mDesc.mMemoryUsage = usage;
            if (usage != RESOURCE_MEMORY_USAGE_GPU_ONLY)
                load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
            load.mDesc.pName = name;
            addResource(&load, nullptr);
        }
        return buffer && (usage == RESOURCE_MEMORY_USAGE_GPU_ONLY || buffer->pCpuMappedAddress);
    };
    constexpr auto indices =
        static_cast<DescriptorType>(DESCRIPTOR_TYPE_RW_BUFFER | DESCRIPTOR_TYPE_BUFFER);
    constexpr auto args =
        static_cast<DescriptorType>(DESCRIPTOR_TYPE_RW_BUFFER | DESCRIPTOR_TYPE_INDIRECT_BUFFER);
    if (!allocate(v.input, kBoundsOffset + 2 * LuxForgeDevice::kMaxDraws, 16,
                  DESCRIPTOR_TYPE_BUFFER, RESOURCE_MEMORY_USAGE_CPU_TO_GPU, kOceanRead,
                  "LuxForge visibility inputs") ||
        !allocate(v.indices, 2 * LuxForgeDevice::kMaxDraws, 4, indices,
                  RESOURCE_MEMORY_USAGE_GPU_ONLY, kOceanRead,
                  "LuxForge visible instance indices") ||
        !allocate(v.arguments, 10 * kMaxVisibilityRuns, 4, args, RESOURCE_MEMORY_USAGE_GPU_ONLY,
                  RESOURCE_STATE_INDIRECT_ARGUMENT, "LuxForge indexed arguments") ||
        !allocate(v.readback, 5 * kMaxVisibilityRuns, 4, DESCRIPTOR_TYPE_UNDEFINED,
                  RESOURCE_MEMORY_USAGE_GPU_TO_CPU, RESOURCE_STATE_COPY_DEST,
                  "LuxForge completed visibility"))
        return false;
    const DescriptorSetDesc desc = SRT_SET_DESC(LuxVisibilitySrt, Persistent, 1, 0);
    addDescriptorSet(device->renderer, &desc, &v.set);
    if (!v.set)
        return false;
    DescriptorData bindings[4]{};
    bindings[0].mIndex = SRT_RES_IDX(LuxVisibilitySrt, Persistent, gCullInput);
    bindings[0].ppBuffers = &v.input;
    bindings[1].mIndex = SRT_RES_IDX(LuxVisibilitySrt, Persistent, gCullDraws);
    bindings[1].ppBuffers = &frame.uniforms;
    bindings[2].mIndex = SRT_RES_IDX(LuxVisibilitySrt, Persistent, gCullIndices);
    bindings[2].ppBuffers = &v.indices;
    bindings[3].mIndex = SRT_RES_IDX(LuxVisibilitySrt, Persistent, gCullArguments);
    bindings[3].ppBuffers = &v.arguments;
    updateDescriptorSet(device->renderer, 0, v.set, 4, bindings);
    return true;
}

void DispatchVisibility(LuxForgeDevice* device, Cmd* cmd, const LuxForgeScene& scene,
                        SceneDrawList& list, uint32_t firstDraw, bool compactShadows) {
    auto& frame = device->frames[device->frameSlot];
    auto& v = frame.visibility;
    auto* input = static_cast<uint8_t*>(v.input->pCpuMappedAddress);
    for (size_t i = 0; i < list.opaqueEnd;) {
        auto& mesh = list.meshes[i];
        const auto& draw = *mesh.draw;
        if (draw.cullIndex && mesh.instances > 1) {
            const uint32_t first = firstDraw + static_cast<uint32_t>(i);
            const uint32_t run[4] = {first, kBoundsOffset + 2 * (draw.cullIndex - 1),
                                     mesh.instances, draw.indexCount};
            mesh.indirect = v.groups++;
            v.candidates += mesh.instances;
            std::memcpy(input + (5 + mesh.indirect) * sizeof(run), run, sizeof(run));
            if (compactShadows)
                mesh.shadowIndirect = kMaxVisibilityRuns + mesh.indirect;
            const float bases[] = {float(first + 1),
                                   compactShadows ? float(LuxForgeDevice::kMaxDraws + first + 1)
                                                  : 0.f};
            auto* block = static_cast<uint8_t*>(frame.uniforms->pCpuMappedAddress) +
                          first * LuxForgeDevice::kDrawStride;
            std::memcpy(block + offsetof(LuxDraw, visibility), bases, sizeof(bases));
        }
        i += mesh.instances;
    }
    if (!v.groups)
        return;
    float rows[16];
    for (unsigned i = 0; i < 16; ++i)
        rows[i] = scene.viewProjection[(i % 4) * 4 + i / 4];
    std::memcpy(input, rows, sizeof(rows));
    const uint32_t offsets[4] = {LuxForgeDevice::kMaxDraws, kMaxVisibilityRuns};
    std::memcpy(input + sizeof(rows), offsets, sizeof(offsets));
    BufferBarrier before[] = {{v.indices, kOceanRead, kOceanWrite},
                              {v.arguments, RESOURCE_STATE_INDIRECT_ARGUMENT, kOceanWrite}};
    cmdResourceBarrier(cmd, 2, before, 0, nullptr, 0, nullptr);
    BindPipeline(device, cmd, device->visibilityPipeline);
    BindDescriptors(device, cmd, 0, v.set);
    cmdDispatch(cmd, v.groups, compactShadows ? 2 : 1, 1);
    ++device->frameStats.computeDispatches;
    device->frameStats.cullingCandidates = v.candidates;
    BufferBarrier after[] = {{v.indices, kOceanWrite, kOceanRead},
                             {v.arguments, kOceanWrite, RESOURCE_STATE_COPY_SOURCE}};
    cmdResourceBarrier(cmd, 2, after, 0, nullptr, 0, nullptr);
    cmd->mDx.pCmdList->CopyBufferRegion(v.readback->mDx.pResource, 0, v.arguments->mDx.pResource, 0,
                                        v.groups * sizeof(IndirectDrawIndexArguments));
    BufferBarrier ready{v.arguments, RESOURCE_STATE_COPY_SOURCE, RESOURCE_STATE_INDIRECT_ARGUMENT};
    cmdResourceBarrier(cmd, 1, &ready, 0, nullptr, 0, nullptr);
}
#endif

LuxForgeBounds* PrepareVisibility(LuxForgeDevice* device, uint32_t drawCount) {
#if defined(DIRECT3D12)
    if (!device || !device->frameOpen || device->scenePasses)
        return nullptr;
    auto& frame = device->frames[device->frameSlot];
    if (drawCount > LuxForgeDevice::kMaxDraws - frame.draws)
        return nullptr;
#if defined(LUX_FORGE_TESTING)
    if (g_FailVisibility.exchange(false))
        return nullptr;
#endif
    if (!InitVisibility(device, frame))
        return nullptr;
    auto* input = static_cast<uint8_t*>(frame.visibility.input->pCpuMappedAddress);
    return reinterpret_cast<LuxForgeBounds*>(input + kBoundsOffset * 16);
#else
    (void)device;
    (void)drawCount;
    return nullptr;
#endif
}
