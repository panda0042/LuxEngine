#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <LuxEngine/Core/Math.hpp>
#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <cstddef>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace LuxEngine {
class GpuDevice;

struct RawMeshData {
    std::vector<double> vertices;
    std::vector<uint32> indices;
    std::vector<float> normals;
    std::vector<float> texCoords;
    Vec3 boundsMin;
    Vec3 boundsMax;
    uint64 revision = 0;
    bool hasTexCoords = false;
};

struct TextureAssetState {
    uint64 revision = 0;
    std::string error;
};

class LUX_API AssetManager {
public:
    struct FileVersion;
    static Ref<const FileVersion> CaptureFileVersion(const std::string& filepath);
    static bool IsCurrent(const FileVersion& version);

    static void Init();
    static void Shutdown();

    static Ref<GpuTexture> LoadTexture(const std::string& filepath, GpuDevice* device = nullptr);
    static bool HasTexture(const std::string& filepath);
    static void UnloadTexture(const std::string& filepath);

    // Validates image format, dimensions (<= 8192), and decoded memory (<= 256 MiB).
    // Encoded files are limited to 64 MiB, or 128 MiB for JPEG.
    static bool ValidateTextureFile(const std::string& filepath, int* outWidth = nullptr,
                                    int* outHeight = nullptr);

    static bool ProbeTextureDimensions(const std::string& filepath, int& outWidth, int& outHeight);
    static bool ProbeTextureDimensions(std::span<const uint8> encoded, int& outWidth,
                                       int& outHeight);

    // Decodes valid texture pixels to RGBA buffer on CPU without requiring a GPU device.
    static bool DecodeTextureCpu(const std::string& filepath, int& outWidth, int& outHeight,
                                 std::vector<uint8>& outRgbaPixels);
    static bool DecodeTextureCpu(std::span<const uint8> encoded, int& outWidth, int& outHeight,
                                 std::vector<uint8>& outRgbaPixels);

    static bool LoadShaderBytes(const std::string& filepath, std::vector<uint8>& outBytes);
    static Ref<const RawMeshData> LoadMeshShared(const std::string& filepath, bool reload = false);
    static bool LoadMesh(const std::string& filepath, RawMeshData& outMesh, bool reload = false);
    static bool ValidateMeshFile(const std::string& filepath, bool* hasTexCoords = nullptr);
    static bool ReloadMesh(const std::string& filepath, std::string& error,
                           bool requireTexCoords = false);
    static bool ReloadTexture(const std::string& filepath, std::string& error);
    static bool IsBaseColorTextureFile(const std::string& filepath);
    static uint64 GetMeshRevision(const std::string& filepath);
    static uint64 GetTextureRevision(const std::string& filepath);
    static uint64 GetTextureChangeSerial() noexcept;
    static TextureAssetState GetTextureState(const std::string& filepath);
    static std::string GetAssetError(const std::string& filepath, bool texture = false);
    static bool GetMeshBounds(const std::string& filepath, Vec3& minimum, Vec3& maximum);

    static void Clear();
    static size_t GetCachedTextureCount();
    static size_t GetCachedMeshCount();

    // Cache memory instrumentation and budget management (BUG-07)
    static size_t GetTextureCacheMemoryBytes();
    static size_t GetMeshCacheMemoryBytes();
    static size_t GetTotalCacheMemoryBytes();

    static void SetCacheMemoryBudget(size_t maxBytes);
    static size_t GetCacheMemoryBudget();

private:
    friend class GpuDevice;
    static void DetachDevice(const GpuDevice& device);
    static bool LoadMeshImpl(const std::string& filepath, Ref<const RawMeshData>& outMesh,
                             bool reload, std::string& error, bool requireTexCoords = false);
    static bool FitsCacheBudget(size_t incomingBytes);
    static void EvictUnusedUnderBudget(size_t incomingBytes);

    static size_t s_TextureCacheMemoryBytes;
    static size_t s_MeshCacheMemoryBytes;
    static size_t s_CacheMemoryBudget;
};

} // namespace LuxEngine
