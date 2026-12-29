#if defined(DIRECT3D12)
constexpr ResourceState kSkinVertex = static_cast<ResourceState>(kOceanVertex | kOceanRead);
#else
constexpr ResourceState kSkinVertex = kOceanVertex;
#endif

uint32_t AllocateSkin(LuxForgeDevice* device, uint32_t verts, uint32_t bones, const float* data,
                      uint32_t entries, const LuxForgeDevice::SkinBuffers* source);

// Immutable bind geometry, mutable bone palettes per in-flight frame and a graphics-queue output.
uint32_t CreateSkinBuffer(LuxForgeDevice* device, uint32_t verts, uint32_t bones, const float* data,
                          uint32_t entries) {
    if (!device || !data || !verts || verts > 1000000 || !bones || bones > 1024 ||
        entries < 3u * verts || entries > (1u << 24))
        return 0;
    for (uint32_t v = 0; v < verts; ++v) {
        const float* record = data + 12u * v;
        const float offset = record[3], count = record[7];
        if (!(offset >= 0 && offset <= entries && std::floor(offset) == offset && count >= 0 &&
              count <= 1024 && std::floor(count) == count) ||
            3u * verts + uint32_t(offset) + (uint32_t(count) + 1u) / 2u > entries)
            return 0;
        for (uint32_t i = 0; i < uint32_t(count); ++i) {
            const float* influence = data + 4u * (3u * verts + uint32_t(offset)) + 2u * i;
            if (!(influence[0] >= 0 && influence[0] < bones &&
                  std::floor(influence[0]) == influence[0] && influence[1] >= 0 &&
                  std::isfinite(influence[1])))
                return 0;
        }
    }
    if (!device->skinPipeline) {
        if (!device->skinShader) {
            ShaderLoadDesc load{};
            load.mComp.pFileName = "luxskin.comp";
            addShader(device->renderer, &load, &device->skinShader);
        }
        if (!device->skinShader)
            return 0;
        PipelineDesc p{};
        p.mType = PIPELINE_TYPE_COMPUTE;
        PIPELINE_LAYOUT_DESC(p, SRT_LAYOUT_DESC(LuxSkinSrt, Persistent), NULL, NULL, NULL);
        p.mComputeDesc.pShaderProgram = device->skinShader;
        addPipeline(device->renderer, &p, &device->skinPipeline);
        if (!device->skinPipeline)
            return 0;
    }
    return AllocateSkin(device, verts, bones, data, entries, nullptr);
}

uint32_t CreateSkinInstance(LuxForgeDevice* device, uint32_t id) {
    if (!IsLiveBuffer(device, id))
        return 0;
    const auto* source = device->buffers[id].skin;
    if (!source)
        return 0;
    return AllocateSkin(device, source->verts, source->bones, nullptr, 0, source);
}

uint32_t AllocateSkin(LuxForgeDevice* device, uint32_t verts, uint32_t bones, const float* data,
                      uint32_t entries, const LuxForgeDevice::SkinBuffers* source) {
    const ResourceUpload upload(device);
    LuxForgeDevice::BufferSlot slot{};
    auto bind = source ? source->bind : std::make_shared<LuxForgeDevice::SkinBind>();
    slot.skin = new LuxForgeDevice::SkinBuffers;
    auto& skin = *slot.skin;
    skin.bind = std::move(bind);
    skin.allocation = ++device->resourceRevision;
    skin.verts = verts;
    skin.bones = bones;
    slot.type = LUX_FORGE_BUFFER_VERTEX;
    slot.size = verts * sizeof(LuxForgeVertex);
    BufferLoadDesc seed{};
    if (!source) {
        seed.ppBuffer = &skin.bind->buffer;
        seed.pData = data;
        seed.mDesc.mSize = uint64_t(entries) * 16;
        seed.mDesc.mDescriptors = DESCRIPTOR_TYPE_BUFFER;
        seed.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY;
        seed.mDesc.mStartState = kOceanRead;
        seed.mDesc.mElementCount = entries;
        seed.mDesc.mStructStride = 16;
        seed.mDesc.pName = "LuxForge skin bind geometry and normalized influences";
        SyncToken token{};
        addResource(&seed, &token);
    }
    BufferLoadDesc output{};
    output.ppBuffer = &slot.buffer;
    output.mDesc.mSize = slot.size;
    output.mDesc.mDescriptors =
        static_cast<DescriptorType>(DESCRIPTOR_TYPE_VERTEX_BUFFER | DESCRIPTOR_TYPE_RW_BUFFER_RAW);
#if defined(DIRECT3D12)
    output.mDesc.mDescriptors |= DESCRIPTOR_TYPE_BUFFER_RAW;
#endif
    output.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY;
    output.mDesc.mStartState = kSkinVertex;
    output.mDesc.mElementCount = slot.size / 4;
    output.mDesc.mStructStride = 4;
    output.mDesc.pName = "LuxForge skinned current and previous positions";
    addResource(&output, nullptr);
    for (uint32_t i = 0; i < device->framesInFlight; ++i) {
        BufferLoadDesc palette{};
        palette.ppBuffer = &skin.palettes[i];
        palette.mDesc.mElementCount = 1u + 4u * bones;
        palette.mDesc.mStructStride = 16;
        palette.mDesc.mSize = 16u * palette.mDesc.mElementCount;
        palette.mDesc.mDescriptors = DESCRIPTOR_TYPE_BUFFER;
        palette.mDesc.mStartState = kOceanRead;
        palette.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        palette.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
        palette.mDesc.pName = "LuxForge skin bone palette";
        addResource(&palette, nullptr);
    }
    upload.WaitFor(waitForAllResourceLoads);
    if (!source) {
        upload.Flush(device);
        if (skin.bind->buffer)
            device->skinBindBytes += skin.bind->buffer->mSize;
    }
    const DescriptorSetDesc desc = SRT_SET_DESC(LuxSkinSrt, Persistent, device->framesInFlight, 0);
    if (skin.bind->buffer && slot.buffer)
        addDescriptorSet(device->renderer, &desc, &skin.set);
    if (!skin.set) {
        ReleaseBuffer(device, slot);
        return 0;
    }
    for (uint32_t i = 0; i < device->framesInFlight; ++i) {
        if (!skin.palettes[i] || !skin.palettes[i]->pCpuMappedAddress) {
            ReleaseBuffer(device, slot);
            return 0;
        }
        DescriptorData params[3]{};
        params[0].mIndex = SRT_RES_IDX(LuxSkinSrt, Persistent, gSkinSeed);
        params[0].ppBuffers = &skin.bind->buffer;
        params[1].mIndex = SRT_RES_IDX(LuxSkinSrt, Persistent, gSkinPalette);
        params[1].ppBuffers = &skin.palettes[i];
        params[2].mIndex = SRT_RES_IDX(LuxSkinSrt, Persistent, gSkinOutput);
        params[2].ppBuffers = &slot.buffer;
        updateDescriptorSet(device->renderer, i, skin.set, 3, params);
    }
    upload.AddBytes(seed.mDesc.mSize);
    const auto id = TrackBuffer(device, slot);
    if (skin.bind->live++ == 0)
        ++device->liveSkinBinds;
    return id;
}

void DispatchSkin(LuxForgeDevice* device, Pipeline* pipeline, DescriptorSet* set, uint32_t index,
                  Buffer** outputs, uint32_t groups, uint32_t count) {
    EndPass(device);
    auto* cmd = device->element.pCmds[0];
#if defined(DIRECT3D12)
    BufferBarrier barriers[LUX_SKIN_BATCH_SIZE];
#else
    BufferBarrier barriers[1];
#endif
    for (uint32_t i = 0; i < count; ++i)
        barriers[i] = {outputs[i], kSkinVertex, kOceanWrite};
    cmdResourceBarrier(cmd, count, barriers, 0, nullptr, 0, nullptr);
    cmdBindPipeline(cmd, pipeline);
    cmdBindDescriptorSet(cmd, index, set);
    cmdDispatch(cmd, groups, count, 1);
    for (uint32_t i = 0; i < count; ++i)
        barriers[i] = {outputs[i], kOceanWrite, kSkinVertex};
    cmdResourceBarrier(cmd, count, barriers, 0, nullptr, 0, nullptr);
    ++device->frameStats.pipelineBinds;
    ++device->frameStats.computeDispatches;
    ++device->frameStats.descriptorBinds;
    ++device->frameStats.skinningDispatches;
}

void DispatchSingleSkin(LuxForgeDevice* device, LuxForgeDevice::BufferSlot& slot) {
    DispatchSkin(device, device->skinPipeline, slot.skin->set, device->frameSlot, &slot.buffer,
                 (slot.skin->verts + 63) / 64, 1);
}

#if defined(DIRECT3D12)
#if defined(LUX_FORGE_TESTING)
std::atomic<bool> g_FailSkinBatch{false};
#endif

bool PrepareSkinBatch(LuxForgeDevice* device, LuxForgeDevice::FrameResources& frame) {
#if defined(LUX_FORGE_TESTING)
    if (g_FailSkinBatch.exchange(false))
        return false;
#endif
    if (frame.skinBatchesUsed >= LuxForgeDevice::kMaxSkinBatches)
        return false;
    if (frame.skinBatches)
        return true;
    if (!device->skinBatchShader) {
        FileStream stream{};
        if (!fsOpenStreamFromPath(RD_SHADER_BINARIES, "DIRECT3D12/luxskin_batch.comp", FM_READ,
                                  &stream))
            return false;
        const bool present = fsGetStreamFileSize(&stream) > 0;
        fsCloseStream(&stream);
        if (!present)
            return false;
        ShaderLoadDesc load{};
        load.mComp.pFileName = "luxskin_batch.comp";
        addShader(device->renderer, &load, &device->skinBatchShader);
        if (!device->skinBatchShader)
            return false;
    }
    if (!device->skinBatchPipeline) {
        PipelineDesc p{};
        p.mType = PIPELINE_TYPE_COMPUTE;
        PIPELINE_LAYOUT_DESC(p, SRT_LAYOUT_DESC(LuxSkinBatchSrt, Persistent), NULL, NULL, NULL);
        p.mComputeDesc.pShaderProgram = device->skinBatchShader;
        addPipeline(device->renderer, &p, &device->skinBatchPipeline);
        if (!device->skinBatchPipeline)
            return false;
    }
    const DescriptorSetDesc desc =
        SRT_SET_DESC(LuxSkinBatchSrt, Persistent, LuxForgeDevice::kMaxSkinBatches, 0);
    addDescriptorSet(device->renderer, &desc, &frame.skinBatches);
    return frame.skinBatches != nullptr;
}
#endif

void FlushSkinJobs(LuxForgeDevice* device) {
#if defined(DIRECT3D12)
    const auto count = std::exchange(device->skinCount, 0u);
    if (!count)
        return;
    auto& frame = device->frames[device->frameSlot];
    if (count == 1 || !PrepareSkinBatch(device, frame)) {
        for (uint32_t i = 0; i < count; ++i)
            DispatchSingleSkin(device, device->buffers[device->skinJobs[i]]);
        return;
    }
    Buffer* seeds[LUX_SKIN_BATCH_SIZE];
    Buffer* palettes[LUX_SKIN_BATCH_SIZE];
    Buffer* outputs[LUX_SKIN_BATCH_SIZE];
    for (uint32_t i = 0; i < LUX_SKIN_BATCH_SIZE; ++i) {
        const auto& slot = device->buffers[device->skinJobs[i < count ? i : 0]];
        seeds[i] = slot.skin->bind->buffer;
        palettes[i] = slot.skin->palettes[device->frameSlot];
        outputs[i] = slot.buffer;
    }
    DescriptorData bindings[3]{};
    bindings[0].mIndex = SRT_RES_IDX(LuxSkinBatchSrt, Persistent, gSkinSeeds);
    bindings[0].ppBuffers = seeds;
    bindings[1].mIndex = SRT_RES_IDX(LuxSkinBatchSrt, Persistent, gSkinPalettes);
    bindings[1].ppBuffers = palettes;
    bindings[2].mIndex = SRT_RES_IDX(LuxSkinBatchSrt, Persistent, gSkinOutputs);
    bindings[2].ppBuffers = outputs;
    for (auto& binding : bindings)
        binding.mCount = LUX_SKIN_BATCH_SIZE;
    const auto index = frame.skinBatchesUsed++;
    updateDescriptorSet(device->renderer, index, frame.skinBatches, 3, bindings);
    DispatchSkin(device, device->skinBatchPipeline, frame.skinBatches, index, outputs,
                 device->maxSkinGroups, count);
#else
    (void)device;
#endif
}

int UpdateSkinBuffer(LuxForgeDevice* device, uint32_t id, const float* palette, uint32_t bones) {
    if (!IsLiveBuffer(device, id) || !device->frameOpen || !palette)
        return 0;
    auto& slot = device->buffers[id];
    if (!slot.skin || slot.skin->bones != bones)
        return 0;
    auto& skin = *slot.skin;
    const uint64_t frame = device->frameNumber + 1;
    if (skin.frame == frame || slot.lastUsedFrame == frame)
        return 0;
    const uint32_t index = device->frameSlot;
    auto* dst = static_cast<float*>(skin.palettes[index]->pCpuMappedAddress);
    dst[0] = float(skin.verts);
    dst[1] = skin.frame ? 1.f : 0.f;
    dst[2] = dst[3] = 0;
    std::memcpy(dst + 4, palette, size_t(bones) * 16 * sizeof(float));
    skin.frame = slot.lastUsedFrame = frame;
    slot.revision = ++device->resourceRevision;
#if defined(DIRECT3D12)
    const uint32_t groups = (skin.verts + 63) / 64;
    if (device->skinCount &&
        (groups > device->minSkinGroups * 2 || device->maxSkinGroups > groups * 2))
        FlushSkinJobs(device);
    if (!device->skinCount)
        device->minSkinGroups = device->maxSkinGroups = groups;
    device->minSkinGroups = std::min(device->minSkinGroups, groups);
    device->maxSkinGroups = std::max(device->maxSkinGroups, groups);
    device->skinJobs[device->skinCount++] = id;
    if (device->skinCount == device->skinJobs.size())
        FlushSkinJobs(device);
#else
    DispatchSingleSkin(device, slot);
#endif
    return 1;
}
