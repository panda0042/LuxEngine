#if defined(DIRECT3D12) && !defined(DISABLE_PIPELINE_LIBRARY)
constexpr uint32_t SceneCacheMagic = 0x4c50534fu;
constexpr uint32_t SceneCacheVersion = 1;
constexpr size_t MaxSceneCacheBytes = 64u * 1024 * 1024;

struct SceneCacheHeader {
    uint32_t magic;
    uint32_t version;
    uint64_t bytes;
    uint64_t checksum;
};

uint64_t SceneCacheChecksum(const std::vector<uint8_t>& data) {
    uint64_t hash = 14695981039346656037ull;
    const auto* bytes = data.data();
    for (size_t i = 0; i < data.size(); ++i)
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    return hash;
}

class ScenePipelineCache {
public:
    ScenePipelineCache(Renderer* renderer, const char* family, TinyImageFormat format)
        : renderer_(renderer) {
        if (const auto* enabled = std::getenv("LUX_D3D12_PIPELINE_CACHE");
            enabled && std::strcmp(enabled, "0") == 0)
            return;
        try {
            const auto* overridePath = _wgetenv(L"LUX_D3D12_PIPELINE_CACHE_DIR");
            const auto* localAppData = _wgetenv(L"LOCALAPPDATA");
            if (overridePath && *overridePath)
                path_ = overridePath;
            else if (localAppData && *localAppData)
                path_ = std::filesystem::path(localAppData) / "LuxEngine" / "D3D12";
            else
                return;
            const auto& gpu = renderer_->pGpu->mGpuVendorPreset;
            const std::string build =
                std::to_string(LUX_FORGE_API_VERSION) + "_" + __DATE__ + "_" + __TIME__;
            std::vector<uint8_t> identity(build.begin(), build.end());
            const std::string driver(gpu.mGpuDriverVersion);
            identity.insert(identity.end(), driver.begin(), driver.end());
            if (!AppendRootSignature(identity))
                return;
            path_ /= std::string(family) + "-" + std::to_string(SceneCacheChecksum(identity)) + "-" +
                     std::to_string(gpu.mVendorId) + "-" + std::to_string(gpu.mModelId) + "-" +
                     std::to_string(static_cast<unsigned>(format)) + ".bin";
            auto data = Read();
            PipelineCacheDesc desc{};
            desc.mSize = data.size();
            desc.pData = data.data();
            addPipelineCache(renderer_, &desc, &cache_);
            loadedBytes_ = Get() ? data.size() : 0;
            if (!Get() && !data.empty()) {
                if (cache_)
                    removePipelineCache(renderer_, cache_);
                cache_ = nullptr;
                const PipelineCacheDesc empty{};
                addPipelineCache(renderer_, &empty, &cache_);
            }
        } catch (const std::exception&) {
            path_.clear();
        }
    }

    ~ScenePipelineCache() {
        if (cache_)
            removePipelineCache(renderer_, cache_);
    }

    PipelineCache* Get() const {
        return cache_ && cache_->mDx.pLibrary ? cache_ : nullptr;
    }

    void Save() const {
        if (!Get() || path_.empty())
            return;
        try {
            size_t size = 0;
            getPipelineCacheData(renderer_, cache_, &size, nullptr);
            if (!size || size > MaxSceneCacheBytes || size == loadedBytes_)
                return;
            std::vector<uint8_t> data(size);
            getPipelineCacheData(renderer_, cache_, &size, data.data());
            if (size != data.size())
                return;
            std::filesystem::create_directories(path_.parent_path());
            auto temporary = path_;
            temporary += "." + std::to_string(GetCurrentProcessId()) + "." +
                         std::to_string(GetCurrentThreadId()) + ".tmp";
            std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
            const SceneCacheHeader header{SceneCacheMagic, SceneCacheVersion, data.size(),
                                          SceneCacheChecksum(data)};
            file.write(reinterpret_cast<const char*>(&header), sizeof(header));
            file.write(reinterpret_cast<const char*>(data.data()), data.size());
            file.close();
            if (!file || !MoveFileExW(temporary.c_str(), path_.c_str(),
                                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                std::error_code ec;
                std::filesystem::remove(temporary, ec);
            }
        } catch (const std::exception&) {
        }
    }

    size_t LoadedBytes() const {
        return loadedBytes_;
    }

private:
    static bool AppendRootSignature(std::vector<uint8_t>& identity) {
        FileStream stream{};
        if (!fsOpenStreamFromPath(RD_SHADER_BINARIES, "DIRECT3D12/default.rootsig", FM_READ,
                                  &stream))
            return false;
        std::array<uint8_t, 16 * 1024> signature;
        const auto size = fsGetStreamFileSize(&stream);
        const bool read = size > 0 && static_cast<size_t>(size) <= signature.size() &&
                          fsReadFromStream(&stream, signature.data(), static_cast<size_t>(size)) ==
                              static_cast<size_t>(size);
        fsCloseStream(&stream);
        if (read)
            identity.insert(identity.end(), signature.data(), signature.data() + size);
        return read;
    }

    std::vector<uint8_t> Read() const {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path_, ec);
        if (ec || size <= sizeof(SceneCacheHeader) ||
            size > MaxSceneCacheBytes + sizeof(SceneCacheHeader))
            return {};
        std::ifstream file(path_, std::ios::binary);
        SceneCacheHeader header{};
        if (!file.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
            header.magic != SceneCacheMagic || header.version != SceneCacheVersion ||
            header.bytes != size - sizeof(header))
            return {};
        std::vector<uint8_t> data(static_cast<size_t>(header.bytes));
        if (!file.read(reinterpret_cast<char*>(data.data()), data.size()) ||
            SceneCacheChecksum(data) != header.checksum)
            return {};
        return data;
    }

    Renderer* renderer_;
    std::filesystem::path path_;
    PipelineCache* cache_ = nullptr;
    size_t loadedBytes_ = 0;
};
#endif
