#include "ModelFileStamp.hpp"
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/FbxImporter.hpp>
#include <LuxEngine/Core/Log.hpp>
#include <LuxEngine/Renderer/RHI/GpuDevice.hpp>
#include <SDL3/SDL.h>
#include <cstring>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stb_image.h>
#include <stdexcept>
#include <tuple>

namespace LuxEngine {

struct AssetManager::FileVersion {
    ModelFiles::FileStamp stamp;
};

Ref<const AssetManager::FileVersion> AssetManager::CaptureFileVersion(const std::string& filepath) {
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return {};
    auto stamp = ModelFiles::ProbeFile(std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(filepath.data()), filepath.size())));
    if (!stamp)
        return {};
    return CreateRef<FileVersion>(FileVersion{std::move(*stamp)});
}

bool AssetManager::IsCurrent(const FileVersion& version) {
    return ModelFiles::Current(version.stamp);
}

size_t AssetManager::s_TextureCacheMemoryBytes = 0;
size_t AssetManager::s_MeshCacheMemoryBytes = 0;
size_t AssetManager::s_CacheMemoryBudget = 512ull * 1024ull * 1024ull; // 512 MiB default

namespace {
std::mutex s_AssetMutex, s_AssetKeyMutex;
std::array<std::mutex, 64> s_MeshLoadLocks;
std::unordered_map<std::string, std::string> s_AssetKeys;

struct CachedTexture {
    Ref<GpuTexture> texture;
    size_t bytes;
    ModelFiles::FileStamp stamp;
    uint64 used;
    bool stale = false;
};

struct CachedMesh {
    Ref<const RawMeshData> data;
    uint64 used;
};

uint64 cacheClock = 0;
std::unordered_map<std::string, CachedMesh> s_MeshCache;

std::unordered_multimap<std::string, CachedTexture> s_TextureCache;

struct TextureDecodeFailure {
    ModelFiles::FileStamp stamp;
    std::chrono::steady_clock::time_point retryAfter;
};

std::unordered_map<std::string, TextureDecodeFailure> s_TextureDecodeFailures;

void RemoveCachedTextures(const std::string& key, size_t& bytes) {
    const auto [begin, end] = s_TextureCache.equal_range(key);
    for (auto it = begin; it != end; ++it)
        bytes -= it->second.bytes;
    s_TextureCache.erase(begin, end);
}

size_t MeshBytes(const RawMeshData& mesh) {
    return mesh.vertices.size() * sizeof(double) +
           (mesh.normals.size() + mesh.texCoords.size()) * sizeof(float) +
           mesh.indices.size() * sizeof(uint32);
}

std::unordered_map<std::string, uint64> s_MeshVersions, s_TextureVersions;
std::unordered_map<std::string, uint64> s_MeshRequests, s_TextureRequests;
std::unordered_map<std::string, std::string> s_MeshErrors, s_TextureErrors;
uint64 s_AssetSequence = 0, s_AssetEpoch = 0, s_ClearRevision = 0;
std::atomic<uint64> s_TextureChangeSerial{0};
std::array<uint64, 4096> s_RetiredTextureVersions{};

uint64& RetiredTextureVersion(const std::string& key) {
    return s_RetiredTextureVersions[std::hash<std::string>{}(key) %
                                    s_RetiredTextureVersions.size()];
}

uint64 TextureVersion(const std::string& key) {
    const auto found = s_TextureVersions.find(key);
    return found == s_TextureVersions.end() ? RetiredTextureVersion(key) : found->second;
}

uint64 TextureRequest(const std::string& key) {
    const auto found = s_TextureRequests.find(key);
    return found == s_TextureRequests.end() ? 0 : found->second;
}

void RecordTextureVersion(const std::string& key) {
    const auto current = s_TextureVersions.insert_or_assign(key, ++s_AssetSequence).first;
    if (s_TextureVersions.size() > s_RetiredTextureVersions.size()) {
        auto removed = s_TextureVersions.begin();
        if (removed == current)
            ++removed;
        // A collision can trigger revalidation, but must never hide an unseen update.
        auto& retired = RetiredTextureVersion(removed->first);
        retired = std::max(retired, removed->second);
        s_TextureVersions.erase(removed);
    }
    s_TextureChangeSerial.fetch_add(1, std::memory_order_release);
}

constexpr uint64 MaxTextureFileSizeBytes =
    64ull * 1024ull * 1024ull; // 64 MiB max compressed texture file
constexpr uint64 MaxJpegTextureFileBytes = 128ull << 20;
constexpr int MaxTextureDimension = 8192; // 8192 x 8192 max 2D texture width/height
constexpr uint64 MaxDecodedTextureBytes =
    256ull * 1024ull * 1024ull; // 256 MiB max uncompressed pixel memory
constexpr uint64 MaxMeshSizeBytes = 64ull * 1024ull * 1024ull; // 64 MiB
constexpr size_t MaxMeshVertexElements = 3'000'000;            // 1,000,000 vertices (x,y,z)
constexpr size_t MaxMeshIndexElements = 3'000'000;             // 1,000,000 triangles
constexpr size_t MaxFaceVertices = 1024;                       // 1024 vertices max per polygon face

bool IsJpegSignature(std::span<const uint8> bytes) {
    return bytes.size() >= 3 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff;
}

bool FitsDecodedTexture(int width, int height) {
    return width > 0 && height > 0 && width <= MaxTextureDimension &&
           height <= MaxTextureDimension &&
           static_cast<uint64>(width) * static_cast<uint64>(height) * 4 <= MaxDecodedTextureBytes;
}

std::filesystem::path Path(const std::string& path) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
}

std::string Key(const std::string& path) {
    const auto input = Path(path);
    const bool absolute = input.is_absolute();
    if (absolute) {
        std::lock_guard lock(s_AssetKeyMutex);
        if (const auto found = s_AssetKeys.find(path); found != s_AssetKeys.end())
            return found->second;
    }
    std::error_code error;
    const auto result = std::filesystem::weakly_canonical(input, error);
    const auto utf8 = result.generic_u8string();
    const auto key =
        error ? path : std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    if (absolute && !error) {
        std::lock_guard lock(s_AssetKeyMutex);
        if (s_AssetKeys.size() >= 4096)
            s_AssetKeys.erase(s_AssetKeys.begin());
        s_AssetKeys[path] = key;
    }
    return key;
}

bool ReadTextureFile(const std::string& filepath, std::vector<uint8>& data) {
    data.clear();
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return false;
    try {
        const auto file = Path(filepath);
        const auto stamp = ModelFiles::ProbeFile(file);
        if (!stamp || !stamp->size || stamp->size > MaxJpegTextureFileBytes)
            return false;
        const auto size = static_cast<size_t>(stamp->size);
#if defined(_WIN32)
        const auto handle = CreateFileW(file.c_str(), GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return false;
        const std::unique_ptr<void, decltype(&CloseHandle)> input(handle, CloseHandle);
        const auto read = [&](uint8* output, size_t bytes) {
            DWORD count = 0;
            return ReadFile(handle, output, static_cast<DWORD>(bytes), &count, nullptr) &&
                   count == bytes;
        };
#else
        std::ifstream input(file, std::ios::binary);
        if (!input)
            return false;
        const auto read = [&](uint8* output, size_t bytes) {
            return bool(
                input.read(reinterpret_cast<char*>(output), static_cast<std::streamsize>(bytes)));
        };
#endif
        std::array<uint8, 3> signature{};
        size_t prefix = 0;
        if (size > MaxTextureFileSizeBytes) {
            // High-quality 8K JPEGs can exceed the ordinary encoded-file allowance.
            // Check the signature before allocating and keep the decoded RGBA8 bounds.
            prefix = signature.size();
            if (!read(signature.data(), prefix) || !IsJpegSignature(signature))
                return false;
        }
        data.resize(size);
        std::copy_n(signature.begin(), prefix, data.begin());
        if (!read(data.data() + prefix, size - prefix) || !ModelFiles::Current(*stamp)) {
            data.clear();
            return false;
        }
        return true;
    } catch (...) {
        data.clear();
        return false;
    }
}

struct TextureHeaderInput {
    std::ifstream* file;
    std::span<const uint8> bytes;
    int size;
    int cursor = 0;
    int remainingRead = 64 * 1024;
    bool failed = false;
};

bool ProbeTextureHeader(TextureHeaderInput input, int& outWidth, int& outHeight) {
    constexpr stbi_io_callbacks callbacks{
        [](void* user, char* output, int requested) {
            auto& reader = *static_cast<TextureHeaderInput*>(user);
            const auto count =
                std::min({requested, reader.size - reader.cursor, reader.remainingRead});
            if (reader.failed || count <= 0)
                return 0;
            if (reader.file) {
                if (!reader.file->read(output, count)) {
                    reader.failed = true;
                    return 0;
                }
            } else {
                std::memcpy(output, reader.bytes.data() + reader.cursor,
                            static_cast<size_t>(count));
            }
            reader.cursor += count;
            reader.remainingRead -= count;
            return count;
        },
        [](void* user, int count) {
            auto& reader = *static_cast<TextureHeaderInput*>(user);
            if (reader.failed)
                return;
            if (count < -reader.cursor || count > reader.size - reader.cursor ||
                (reader.file && !reader.file->seekg(count, std::ios::cur))) {
                reader.failed = true;
                return;
            }
            reader.cursor += count;
        },
        [](void* user) -> int {
            const auto& reader = *static_cast<const TextureHeaderInput*>(user);
            return reader.failed || reader.cursor == reader.size || reader.remainingRead == 0;
        }};

    int width = 0, height = 0, channels = 0;
    if (!stbi_info_from_callbacks(&callbacks, &input, &width, &height, &channels) || input.failed ||
        !FitsDecodedTexture(width, height))
        return false;
    outWidth = width;
    outHeight = height;
    return true;
}

stbi_uc* DecodeTexture(std::span<const uint8> fileData, int& width, int& height,
                       const std::string& filepath = "embedded image") {
    const auto byteCount = fileData.size();
    if (fileData.empty() || byteCount > MaxJpegTextureFileBytes ||
        (byteCount > MaxTextureFileSizeBytes && !IsJpegSignature(fileData))) {
        Log::Warn("Image data empty or exceeds size limit: " + filepath);
        return nullptr;
    }
    // Inspect image header before allocating decoded pixels to prevent decompression bombs
    int testW = 0, testH = 0, testChannels = 0;
    if (!stbi_info_from_memory(fileData.data(), static_cast<int>(byteCount), &testW, &testH,
                               &testChannels)) {
        Log::Warn("Image header validation failed: " + filepath);
        return nullptr;
    }

    if (testW <= 0 || testH <= 0 || testW > MaxTextureDimension || testH > MaxTextureDimension) {
        Log::Warn("Image dimensions exceed allowed maximum (" +
                  std::to_string(MaxTextureDimension) + "): " + filepath);
        return nullptr;
    }

    const uint64 requiredMemory = static_cast<uint64>(testW) * static_cast<uint64>(testH) * 4ull;
    if (requiredMemory > MaxDecodedTextureBytes) {
        Log::Warn("Image uncompressed pixel memory exceeds limit: " + filepath);
        return nullptr;
    }

    // Detect truncated BMP files where declared resolution exceeds actual file payload
    const auto* rawBytes = fileData.data();
    if (byteCount >= 54 && rawBytes[0] == 'B' && rawBytes[1] == 'M') {
        const uint32 claimedFileSize =
            rawBytes[2] | (rawBytes[3] << 8) | (rawBytes[4] << 16) | (rawBytes[5] << 24);
        const uint32 pixelOffset =
            rawBytes[10] | (rawBytes[11] << 8) | (rawBytes[12] << 16) | (rawBytes[13] << 24);
        const int32 bmpW = static_cast<int32>(rawBytes[18] | (rawBytes[19] << 8) |
                                              (rawBytes[20] << 16) | (rawBytes[21] << 24));
        const int32 bmpH = std::abs(static_cast<int32>(
            rawBytes[22] | (rawBytes[23] << 8) | (rawBytes[24] << 16) | (rawBytes[25] << 24)));
        const uint16 bpp = rawBytes[28] | (rawBytes[29] << 8);
        const uint32 compression =
            rawBytes[30] | (rawBytes[31] << 8) | (rawBytes[32] << 16) | (rawBytes[33] << 24);
        if (byteCount < pixelOffset || (claimedFileSize > 54 && byteCount < claimedFileSize)) {
            Log::Warn("BMP image file truncated before pixel data: " + filepath);
            return nullptr;
        }
        if (compression == 0 && bpp > 0 && bmpW > 0 && bmpH > 0) {
            const uint64 rowBytes = ((static_cast<uint64>(bmpW) * bpp + 31ull) / 32ull) * 4ull;
            const uint64 minExpected = static_cast<uint64>(pixelOffset) + rowBytes * bmpH;
            if (byteCount < minExpected) {
                Log::Warn("BMP image file truncated: declared resolution requires " +
                          std::to_string(minExpected) + " bytes but file has " +
                          std::to_string(byteCount));
                return nullptr;
            }
        }
    }

    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(fileData.data(), static_cast<int>(byteCount), &width,
                                            &height, &channels, STBI_rgb_alpha);
    const char* failureReason = stbi_failure_reason();
    if (!pixels) {
        Log::Warn(std::string("Image load failed: ") + filepath +
                  " (reason: " + (failureReason ? failureReason : "unknown") + ")");
        return nullptr;
    }

    if (width <= 0 || height <= 0 || width > MaxTextureDimension || height > MaxTextureDimension) {
        stbi_image_free(pixels);
        Log::Warn("Decoded image dimension check failed: " + filepath);
        return nullptr;
    }

    return pixels;
}

stbi_uc* DecodeTexture(const std::string& filepath, int& width, int& height) {
    std::vector<uint8> fileData;
    if (!ReadTextureFile(filepath, fileData)) {
        Log::Warn("Image file missing, changing, empty or exceeds size limit: " + filepath);
        return nullptr;
    }
    return DecodeTexture(fileData, width, height, filepath);
}

bool DecodeTexturePixels(const auto& input, int& outWidth, int& outHeight,
                         std::vector<uint8>& outRgbaPixels) {
    outWidth = outHeight = 0;
    outRgbaPixels.clear();
    try {
        int width = 0, height = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            DecodeTexture(input, width, height), &stbi_image_free);
        if (!pixels)
            return false;
        const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        outRgbaPixels.resize(bytes);
        std::memcpy(outRgbaPixels.data(), pixels.get(), bytes);
        outWidth = width;
        outHeight = height;
        return true;
    } catch (const std::exception&) {
        outRgbaPixels.clear();
        return false;
    }
}
} // namespace

bool AssetManager::FitsCacheBudget(size_t incomingBytes) {
    if (incomingBytes > s_CacheMemoryBudget)
        return false;
    const auto available = s_CacheMemoryBudget - incomingBytes;
    return s_TextureCacheMemoryBytes <= available &&
           s_MeshCacheMemoryBytes <= available - s_TextureCacheMemoryBytes;
}

void AssetManager::EvictUnusedUnderBudget(size_t incomingBytes) {
    if (FitsCacheBudget(incomingBytes))
        return;

    using TextureIt = decltype(s_TextureCache)::iterator;
    using MeshIt = decltype(s_MeshCache)::iterator;

    struct Candidate {
        uint64 used;
        TextureIt texture;
        MeshIt mesh;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(s_TextureCache.size() + s_MeshCache.size());
    for (auto it = s_TextureCache.begin(); it != s_TextureCache.end(); ++it)
        if (it->second.texture.use_count() <= 1)
            candidates.push_back({it->second.used, it, s_MeshCache.end()});
    for (auto it = s_MeshCache.begin(); it != s_MeshCache.end(); ++it)
        candidates.push_back({it->second.used, s_TextureCache.end(), it});
    std::ranges::sort(candidates, {}, &Candidate::used);
    for (const auto& item : candidates) {
        if (FitsCacheBudget(incomingBytes))
            break;
        if (item.texture != s_TextureCache.end()) {
            s_TextureCacheMemoryBytes -= item.texture->second.bytes;
            s_TextureCache.erase(item.texture);
        } else {
            s_MeshCacheMemoryBytes -= MeshBytes(*item.mesh->second.data);
            s_MeshCache.erase(item.mesh);
        }
    }
}

void AssetManager::Init() {
    Clear();
}

void AssetManager::Shutdown() {
    Clear();
}

Ref<GpuTexture> AssetManager::LoadTexture(const std::string& filepath, GpuDevice* device) {
    if (!device || !device->IsReady())
        return {};
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return {};
    std::string key;
    std::optional<ModelFiles::FileStamp> stamp;
    try {
        key = Key(filepath);
        stamp = ModelFiles::ProbeFile(Path(filepath));
    } catch (const std::exception&) {
        return {};
    }
    uint64 epoch, revision, request;
    {
        std::lock_guard<std::mutex> lock(s_AssetMutex);
        const auto [begin, end] = s_TextureCache.equal_range(key);
        if (begin != end && (!stamp || !ModelFiles::SameFileStamp(begin->second.stamp, *stamp))) {
            for (auto it = begin; it != end; ++it)
                it->second.stale = true;
        } else if (begin != end && !begin->second.stale) {
            for (auto it = begin; it != end; ++it)
                if (it->second.texture->BelongsTo(*device)) {
                    it->second.used = ++cacheClock;
                    return it->second.texture;
                }
        }
        if (!stamp) {
            s_TextureDecodeFailures.erase(key);
            return {};
        }
        const auto failed = s_TextureDecodeFailures.find(key);
        if (failed != s_TextureDecodeFailures.end()) {
            if (ModelFiles::SameFileStamp(failed->second.stamp, *stamp) &&
                std::chrono::steady_clock::now() < failed->second.retryAfter)
                return {};
            s_TextureDecodeFailures.erase(failed);
        }
        epoch = s_AssetEpoch;
        revision = TextureVersion(key);
        request = TextureRequest(key);
    }
    int width = 0, height = 0;
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        DecodeTexture(filepath, width, height), stbi_image_free);
    if (!ModelFiles::Current(*stamp))
        return {};
    if (!pixels) {
        std::lock_guard lock(s_AssetMutex);
        if (epoch == s_AssetEpoch && revision == TextureVersion(key) &&
            request == TextureRequest(key)) {
            if (s_TextureDecodeFailures.size() >= 256)
                s_TextureDecodeFailures.erase(s_TextureDecodeFailures.begin());
            s_TextureDecodeFailures[key] = {*stamp, std::chrono::steady_clock::now() +
                                                        std::chrono::seconds(1)};
        }
        return {};
    }
    auto texture = CreateRef<GpuTexture>();
    const bool valid = width > 0 && height > 0 &&
                       texture->Initialize(device, static_cast<uint32>(width),
                                           static_cast<uint32>(height), pixels.get());
    if (!valid)
        return {};

    const size_t textureBytes = texture->GetStorageBytes();
    {
        std::lock_guard<std::mutex> lock(s_AssetMutex);
        if (epoch != s_AssetEpoch || revision != TextureVersion(key) ||
            request != TextureRequest(key))
            return {};
        const auto previous = s_TextureCache.find(key);
        if ((previous != s_TextureCache.end() && previous->second.stale) || request ||
            s_TextureErrors.contains(key)) {
            RecordTextureVersion(key);
            RemoveCachedTextures(key, s_TextureCacheMemoryBytes);
            s_TextureRequests.erase(key);
            s_TextureErrors.erase(key);
            s_TextureDecodeFailures.erase(key);
        }
        const auto [begin, end] = s_TextureCache.equal_range(key);
        for (auto it = begin; it != end;) {
            const auto& cached = it->second.texture;
            if (cached->BelongsTo(*device)) {
                it->second.used = ++cacheClock;
                return cached;
            }
            if (!cached->IsValid()) {
                s_TextureCacheMemoryBytes -= it->second.bytes;
                it = s_TextureCache.erase(it);
            } else {
                ++it;
            }
        }
        if (textureBytes > s_CacheMemoryBudget)
            return texture;
        EvictUnusedUnderBudget(textureBytes);
        if (!FitsCacheBudget(textureBytes))
            return texture;
        s_TextureCache.emplace(key, CachedTexture{texture, textureBytes, *stamp, ++cacheClock});
        s_TextureCacheMemoryBytes += textureBytes;
    }
    return texture;
}

bool AssetManager::ValidateTextureFile(const std::string& filepath, int* outWidth, int* outHeight) {
    if (outWidth)
        *outWidth = 0;
    if (outHeight)
        *outHeight = 0;
    std::vector<uint8> bytes;
    if (!ReadTextureFile(filepath, bytes))
        return false;
    int width = 0, height = 0, channels = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height,
                               &channels) ||
        !FitsDecodedTexture(width, height))
        return false;
    if (outWidth)
        *outWidth = width;
    if (outHeight)
        *outHeight = height;
    return true;
}

bool AssetManager::ProbeTextureDimensions(const std::string& filepath, int& outWidth,
                                          int& outHeight) {
    outWidth = outHeight = 0;
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return false;
    try {
        std::ifstream input(Path(filepath), std::ios::binary | std::ios::ate);
        const std::streamoff size = input.tellg();
        if (size <= 0 || static_cast<uint64>(size) > MaxJpegTextureFileBytes || !input.seekg(0))
            return false;
        if (static_cast<uint64>(size) > MaxTextureFileSizeBytes) {
            std::array<uint8, 3> signature{};
            if (!input.read(reinterpret_cast<char*>(signature.data()), signature.size()) ||
                !IsJpegSignature(signature) || !input.seekg(0))
                return false;
        }
        return ProbeTextureHeader({&input, {}, static_cast<int>(size)}, outWidth, outHeight);
    } catch (const std::exception&) {
        return false;
    }
}

bool AssetManager::ProbeTextureDimensions(std::span<const uint8> encoded, int& outWidth,
                                          int& outHeight) {
    outWidth = outHeight = 0;
    const auto size = encoded.size();
    if (size == 0 || size > MaxJpegTextureFileBytes ||
        (size > MaxTextureFileSizeBytes && !IsJpegSignature(encoded)))
        return false;
    return ProbeTextureHeader({nullptr, encoded, static_cast<int>(size)}, outWidth, outHeight);
}

bool AssetManager::DecodeTextureCpu(const std::string& filepath, int& outWidth, int& outHeight,
                                    std::vector<uint8>& outRgbaPixels) {
    return DecodeTexturePixels(filepath, outWidth, outHeight, outRgbaPixels);
}

bool AssetManager::DecodeTextureCpu(std::span<const uint8> encoded, int& outWidth, int& outHeight,
                                    std::vector<uint8>& outRgbaPixels) {
    return DecodeTexturePixels(encoded, outWidth, outHeight, outRgbaPixels);
}

void AssetManager::DetachDevice(const GpuDevice& device) {
    std::lock_guard lock(s_AssetMutex);
    std::erase_if(s_TextureCache, [&](const auto& entry) {
        if (!entry.second.texture->BelongsTo(device))
            return false;
        s_TextureCacheMemoryBytes -= entry.second.bytes;
        return true;
    });
}

bool AssetManager::HasTexture(const std::string& filepath) {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    const auto [begin, end] = s_TextureCache.equal_range(Key(filepath));
    return std::any_of(begin, end,
                       [](const auto& entry) { return entry.second.texture->IsValid(); });
}

void AssetManager::UnloadTexture(const std::string& filepath) {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    const auto key = Key(filepath);
    RecordTextureVersion(key);
    s_TextureRequests.erase(key);
    s_TextureDecodeFailures.erase(key);
    RemoveCachedTextures(key, s_TextureCacheMemoryBytes);
}

bool AssetManager::LoadShaderBytes(const std::string& filepath, std::vector<uint8>& outBytes) {
    outBytes.clear();
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return false;
    std::filesystem::path file;
    try {
        file = Path(filepath);
    } catch (const std::exception&) {
        return false;
    }
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in)
        return false;
    const auto length = in.tellg();
    if (length <= 0 || length > 64 * 1024 * 1024)
        return false;
    std::vector<uint8> bytes(static_cast<size_t>(length));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), length))
        return false;
    outBytes.swap(bytes);
    return true;
}

namespace {
bool ReadMeshFile(const std::string& filepath, RawMeshData& outMesh, std::string* error = nullptr) {
    auto extension = Path(filepath).extension().u8string();
    std::string format(reinterpret_cast<const char*>(extension.data()), extension.size());
    std::transform(format.begin(), format.end(), format.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (format == ".fbx") {
        std::string detail;
        const bool loaded = Detail::ReadFbxMesh(filepath, outMesh, detail);
        if (error)
            *error = std::move(detail);
        return loaded;
    }
    std::error_code ec;
    const auto fileSize = std::filesystem::file_size(Path(filepath), ec);
    if (ec || fileSize == 0 || fileSize > MaxMeshSizeBytes)
        return false;
    const auto writeTime = std::filesystem::last_write_time(Path(filepath), ec);
    if (ec)
        return false;
    std::ifstream in(Path(filepath));
    if (!in)
        return false;
    RawMeshData mesh;
    std::vector<Vec3> positions, normals;
    std::vector<Vec2> uvs;
    std::vector<bool> authoredNormals;
    std::vector<std::pair<int64, int64>> normalGroups;
    std::map<std::tuple<int64, int64, int64, int64>, uint32> corners;
    std::string line;
    int64 smoothing = 0, faceNumber = 0;
    bool firstLine = true, allUvs = true, sawUv = false;
    in.imbue(std::locale::classic());
    try {
        const auto resolve = [](const std::string& text, size_t count) -> int64 {
            size_t used = 0;
            const auto value = std::stoll(text, &used);
            if (used != text.size() || value == 0 || value < -static_cast<int64>(count) ||
                value > static_cast<int64>(count))
                throw std::runtime_error("Invalid OBJ index");
            return value > 0 ? value - 1 : static_cast<int64>(count) + value;
        };
        while (std::getline(in, line)) {
            if (firstLine && line.starts_with("\xef\xbb\xbf"))
                line.erase(0, 3);
            firstLine = false;
            std::istringstream row(line);
            row.imbue(std::locale::classic());
            std::string kind;
            row >> kind;
            if (kind == "v" || kind == "vn") {
                Vec3 v;
                if (!(row >> v.x >> v.y >> v.z) || !std::isfinite(v.x) || !std::isfinite(v.y) ||
                    !std::isfinite(v.z))
                    return false;
                auto& values = kind == "v" ? positions : normals;
                if (values.size() >= MaxMeshVertexElements / 3)
                    return false;
                if (kind == "vn") {
                    if (v.Dot(v) < 1e-20f || !std::isfinite(v.Dot(v)))
                        return false;
                    v = v.Normalized();
                }
                values.push_back(v);
            } else if (kind == "vt") {
                Vec2 uv;
                if (!(row >> uv.x))
                    return false;
                row >> std::ws;
                if (row.peek() != std::char_traits<char>::eof() && row.peek() != '#')
                    if (!(row >> uv.y))
                        return false;
                if (!std::isfinite(uv.x) || !std::isfinite(uv.y) ||
                    uvs.size() >= MaxMeshVertexElements / 3)
                    return false;
                uvs.push_back(uv);
            } else if (kind == "s") {
                std::string group;
                if (!(row >> group))
                    return false;
                size_t used = 0;
                smoothing = group == "off" ? 0 : group == "on" ? 1 : std::stoll(group, &used);
                if (smoothing < 0 || (group != "off" && group != "on" && used != group.size()))
                    return false;
            } else if (kind == "f") {
                ++faceNumber;
                std::vector<uint32> face;
                std::string token;
                while (row >> token) {
                    if (token.starts_with('#'))
                        break;
                    const auto first = token.find('/');
                    const auto second =
                        first == std::string::npos ? first : token.find('/', first + 1);
                    if (second != std::string::npos &&
                        token.find('/', second + 1) != std::string::npos)
                        return false;
                    const auto p = resolve(token.substr(0, first), positions.size());
                    int64 uv = -1, normal = -1;
                    if (first != std::string::npos) {
                        const auto text = token.substr(
                            first + 1, second == std::string::npos ? second : second - first - 1);
                        if (!text.empty())
                            uv = resolve(text, uvs.size());
                        else if (second == std::string::npos)
                            return false;
                    }
                    allUvs &= uv >= 0;
                    sawUv |= uv >= 0;
                    if (second != std::string::npos)
                        normal = resolve(token.substr(second + 1), normals.size());
                    const auto key = std::tuple{p, uv, normal,
                                                normal >= 0 ? int64{0}
                                                : smoothing ? smoothing
                                                            : -faceNumber};
                    auto found = corners.find(key);
                    if (found == corners.end()) {
                        if (mesh.vertices.size() + 3 > MaxMeshVertexElements)
                            return false;
                        const auto index = static_cast<uint32>(mesh.vertices.size() / 3);
                        found = corners.emplace(key, index).first;
                        const auto& position = positions[static_cast<size_t>(p)];
                        const auto n = normal >= 0 ? normals[static_cast<size_t>(normal)] : Vec3{};
                        const auto t = uv >= 0 ? uvs[static_cast<size_t>(uv)] : Vec2{};
                        mesh.vertices.insert(mesh.vertices.end(),
                                             {position.x, position.y, position.z});
                        mesh.normals.insert(mesh.normals.end(),
                                            {static_cast<float>(n.x), static_cast<float>(n.y),
                                             static_cast<float>(n.z)});
                        mesh.texCoords.insert(mesh.texCoords.end(),
                                              {static_cast<float>(t.x), static_cast<float>(t.y)});
                        authoredNormals.push_back(normal >= 0);
                        normalGroups.emplace_back(p, smoothing ? smoothing : -faceNumber);
                    }
                    face.push_back(found->second);
                    if (face.size() > MaxFaceVertices)
                        return false;
                }
                if (face.size() < 3 ||
                    mesh.indices.size() + (face.size() - 2) * 3 > MaxMeshIndexElements)
                    return false;
                for (size_t j = 1; j + 1 < face.size(); ++j)
                    mesh.indices.insert(mesh.indices.end(), {face[0], face[j], face[j + 1]});
            }
        }
    } catch (const std::exception&) {
        return false;
    }
    if (in.bad() || mesh.vertices.empty() || mesh.indices.empty())
        return false;
    mesh.hasTexCoords = allUvs && sawUv;
    mesh.boundsMin = mesh.boundsMax = {mesh.vertices[0], mesh.vertices[1], mesh.vertices[2]};
    for (size_t i = 0; i < mesh.vertices.size(); i += 3) {
        mesh.boundsMin.x = std::min<double>(mesh.boundsMin.x, mesh.vertices[i]);
        mesh.boundsMin.y = std::min<double>(mesh.boundsMin.y, mesh.vertices[i + 1]);
        mesh.boundsMin.z = std::min<double>(mesh.boundsMin.z, mesh.vertices[i + 2]);
        mesh.boundsMax.x = std::max<double>(mesh.boundsMax.x, mesh.vertices[i]);
        mesh.boundsMax.y = std::max<double>(mesh.boundsMax.y, mesh.vertices[i + 1]);
        mesh.boundsMax.z = std::max<double>(mesh.boundsMax.z, mesh.vertices[i + 2]);
    }
    const auto position = [&](uint32 index) {
        return Vec3{mesh.vertices[index * 3], mesh.vertices[index * 3 + 1],
                    mesh.vertices[index * 3 + 2]};
    };
    std::map<std::pair<int64, int64>, Vec3> generatedNormals;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        const auto n = (position(b) - position(a)).Cross(position(c) - position(a));
        if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z))
            return false;
        for (const auto index : {a, b, c})
            if (!authoredNormals[index]) {
                auto& sum = generatedNormals[normalGroups[index]];
                sum = sum + n;
            }
    }
    for (size_t i = 0; i < mesh.normals.size(); i += 3) {
        const auto n = (authoredNormals[i / 3]
                            ? Vec3{mesh.normals[i], mesh.normals[i + 1], mesh.normals[i + 2]}
                            : generatedNormals[normalGroups[i / 3]])
                           .Normalized();
        if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z))
            return false;
        mesh.normals[i] = n.x;
        mesh.normals[i + 1] = n.y;
        mesh.normals[i + 2] = n.z;
    }
    if (std::filesystem::file_size(Path(filepath), ec) != fileSize || ec ||
        std::filesystem::last_write_time(Path(filepath), ec) != writeTime || ec)
        return false;
    outMesh = std::move(mesh);
    return true;
}

void RecordAssetError(const std::string& key, const std::string& message, bool texture) {
    auto& errors = texture ? s_TextureErrors : s_MeshErrors;
    if (errors.size() >= 128 && !errors.contains(key))
        errors.erase(errors.begin());
    errors[key] = message;
}

} // namespace

bool AssetManager::ValidateMeshFile(const std::string& filepath, bool* hasTexCoords) {
    if (hasTexCoords)
        *hasTexCoords = false;
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return false;
    try {
        RawMeshData data;
        if (!ReadMeshFile(filepath, data))
            return false;
        if (hasTexCoords)
            *hasTexCoords = data.hasTexCoords;
        return true;
    } catch (...) {
        return false;
    }
}

Ref<const RawMeshData> AssetManager::LoadMeshShared(const std::string& filepath, bool reload) {
    Ref<const RawMeshData> result;
    std::string error;
    LoadMeshImpl(filepath, result, reload, error);
    return result;
}

bool AssetManager::LoadMesh(const std::string& filepath, RawMeshData& outMesh, bool reload) {
    outMesh = {};
    auto mesh = LoadMeshShared(filepath, reload);
    if (!mesh)
        return false;
    try {
        outMesh = RawMeshData(*mesh);
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

bool AssetManager::LoadMeshImpl(const std::string& filepath, Ref<const RawMeshData>& outMesh,
                                bool reload, std::string& error, bool requireTexCoords) {
    outMesh.reset();
    error.clear();
    if (filepath.empty() || filepath.find('\0') != std::string::npos) {
        error = "메시 경로가 올바르지 않습니다.";
        return false;
    }
    try {
        if (reload) {
            std::lock_guard lock(s_AssetKeyMutex);
            s_AssetKeys.erase(filepath);
        }
        const auto key = Key(filepath);
        const auto stripe = std::hash<std::string>{}(key) % s_MeshLoadLocks.size();
        std::lock_guard loadLock(s_MeshLoadLocks[stripe]);
        uint64 epoch, ticket;
        {
            std::lock_guard lock(s_AssetMutex);
            if (!reload)
                if (const auto found = s_MeshCache.find(key); found != s_MeshCache.end()) {
                    found->second.used = ++cacheClock;
                    outMesh = found->second.data;
                    return true;
                }
            epoch = s_AssetEpoch;
            ticket = ++s_AssetSequence;
            if (s_MeshRequests.size() >= 4096 && !s_MeshRequests.contains(key))
                s_MeshRequests.erase(s_MeshRequests.begin());
            s_MeshRequests[key] = ticket;
        }
        RawMeshData mesh;
        if (!ReadMeshFile(filepath, mesh, &error)) {
            std::lock_guard lock(s_AssetMutex);
            if (error.empty())
                error = "모델 메시 파일을 읽을 수 없거나 내용이 올바르지 않습니다: " + filepath;
            const auto request = s_MeshRequests.find(key);
            if (epoch == s_AssetEpoch && request != s_MeshRequests.end() &&
                request->second == ticket)
                RecordAssetError(key, error, false);
            return false;
        }
        if (requireTexCoords && !mesh.hasTexCoords) {
            error = "텍스처를 적용할 UV 좌표가 없는 모델입니다: " + filepath;
            std::lock_guard lock(s_AssetMutex);
            const auto request = s_MeshRequests.find(key);
            if (epoch == s_AssetEpoch && request != s_MeshRequests.end() &&
                request->second == ticket)
                RecordAssetError(key, error, false);
            return false;
        }
        auto next = CreateRef<RawMeshData>(std::move(mesh));
        const auto bytes = MeshBytes(*next);
        {
            std::lock_guard lock(s_AssetMutex);
            const auto request = s_MeshRequests.find(key);
            if (epoch != s_AssetEpoch || request == s_MeshRequests.end() ||
                request->second != ticket) {
                error = "더 최근 요청 또는 캐시 초기화로 메시 갱신이 취소되었습니다.";
                return false;
            }
            const auto old = s_MeshCache.find(key);
            const auto oldBytes = old == s_MeshCache.end() ? 0 : MeshBytes(*old->second.data);
            const auto [version, inserted] = s_MeshVersions.try_emplace(key, 0);
            try {
                if (bytes <= s_CacheMemoryBudget) {
                    s_MeshCache.insert_or_assign(key, CachedMesh{next, ++cacheClock});
                    s_MeshCacheMemoryBytes = s_MeshCacheMemoryBytes - oldBytes + bytes;
                } else if (old != s_MeshCache.end()) {
                    s_MeshCache.erase(old);
                    s_MeshCacheMemoryBytes -= oldBytes;
                }
            } catch (...) {
                if (inserted)
                    s_MeshVersions.erase(version);
                throw;
            }
            next->revision = ticket;
            version->second = next->revision;
            if (s_MeshVersions.size() > 4096) {
                auto oldest = std::min_element(
                    s_MeshVersions.begin(), s_MeshVersions.end(),
                    [](const auto& a, const auto& b) { return a.second < b.second; });
                s_MeshVersions.erase(oldest);
            }
            EvictUnusedUnderBudget(0);
            s_MeshErrors.erase(key);
        }
        outMesh = std::move(next);
        return true;
    } catch (const std::bad_alloc&) {
        error = "메시를 갱신할 CPU 메모리가 부족합니다.";
        return false;
    } catch (const std::exception&) {
        error = "메시 경로 또는 데이터를 처리하지 못했습니다.";
        return false;
    }
}

bool AssetManager::ReloadMesh(const std::string& filepath, std::string& error,
                              bool requireTexCoords) {
    Ref<const RawMeshData> mesh;
    return LoadMeshImpl(filepath, mesh, true, error, requireTexCoords);
}

bool AssetManager::IsBaseColorTextureFile(const std::string& filepath) {
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return false;
    try {
        auto bytes = Path(filepath).extension().u8string();
        std::string extension(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
               extension == ".bmp" || extension == ".tga";
    } catch (...) {
        return false;
    }
}

bool AssetManager::ReloadTexture(const std::string& filepath, std::string& error) {
    error.clear();
    if (!IsBaseColorTextureFile(filepath)) {
        error = "기본 색상 텍스처는 PNG/JPG/JPEG/BMP/TGA 파일이어야 합니다.";
        return false;
    }
    try {
        const auto key = Key(filepath);
        uint64 epoch, ticket;
        {
            std::lock_guard lock(s_AssetMutex);
            epoch = s_AssetEpoch;
            ticket = ++s_AssetSequence;
            if (s_TextureRequests.size() >= 4096 && !s_TextureRequests.contains(key))
                s_TextureRequests.erase(s_TextureRequests.begin());
            s_TextureRequests[key] = ticket;
        }
        std::error_code ec;
        const auto file = Path(filepath);
        const auto size = std::filesystem::file_size(file, ec);
        const auto time = std::filesystem::last_write_time(file, ec);
        int width = 0, height = 0;
        std::vector<uint8> pixels;
        const bool decoded = !ec && DecodeTextureCpu(filepath, width, height, pixels);
        const bool stable = decoded && std::filesystem::file_size(file, ec) == size && !ec &&
                            std::filesystem::last_write_time(file, ec) == time && !ec;
        std::lock_guard lock(s_AssetMutex);
        const auto request = s_TextureRequests.find(key);
        if (epoch != s_AssetEpoch || request == s_TextureRequests.end() ||
            request->second != ticket) {
            error = "텍스처 캐시가 변경되어 다시 불러오기가 취소되었습니다.";
            return false;
        }
        if (!stable) {
            error = "텍스처 파일을 읽을 수 없거나 내용이 올바르지 않습니다: " + filepath;
            RecordAssetError(key, error, true);
            s_TextureChangeSerial.fetch_add(1, std::memory_order_release);
            return false;
        }
        RecordTextureVersion(key);
        s_TextureRequests.erase(request);
        RemoveCachedTextures(key, s_TextureCacheMemoryBytes);
        s_TextureDecodeFailures.erase(key);
        s_TextureErrors.erase(key);
        return true;
    } catch (const std::exception&) {
        error = "텍스처 경로 또는 데이터가 올바르지 않습니다.";
        return false;
    }
}

uint64 AssetManager::GetMeshRevision(const std::string& filepath) {
    try {
        const auto key = Key(filepath);
        std::lock_guard lock(s_AssetMutex);
        const auto found = s_MeshVersions.find(key);
        if (found != s_MeshVersions.end())
            return found->second;
        const auto cached = s_MeshCache.find(key);
        return cached == s_MeshCache.end() ? s_ClearRevision : cached->second.data->revision;
    } catch (...) {
        return 0;
    }
}

uint64 AssetManager::GetTextureRevision(const std::string& filepath) {
    try {
        const auto key = Key(filepath);
        std::lock_guard lock(s_AssetMutex);
        return TextureVersion(key);
    } catch (...) {
        return 0;
    }
}

uint64 AssetManager::GetTextureChangeSerial() noexcept {
    return s_TextureChangeSerial.load(std::memory_order_acquire);
}

TextureAssetState AssetManager::GetTextureState(const std::string& filepath) {
    try {
        const auto key = Key(filepath);
        std::lock_guard lock(s_AssetMutex);
        const auto found = s_TextureErrors.find(key);
        return {TextureVersion(key),
                found == s_TextureErrors.end() ? std::string{} : found->second};
    } catch (...) {
        return {0, "자산 경로가 올바르지 않습니다."};
    }
}

std::string AssetManager::GetAssetError(const std::string& filepath, bool texture) {
    try {
        const auto key = Key(filepath);
        std::lock_guard lock(s_AssetMutex);
        const auto& errors = texture ? s_TextureErrors : s_MeshErrors;
        const auto found = errors.find(key);
        return found == errors.end() ? std::string{} : found->second;
    } catch (...) {
        return "자산 경로가 올바르지 않습니다.";
    }
}

bool AssetManager::GetMeshBounds(const std::string& filepath, Vec3& minimum, Vec3& maximum) {
    if (filepath.empty() || filepath.find('\0') != std::string::npos)
        return false;
    const auto key = Key(filepath);
    {
        std::lock_guard lock(s_AssetMutex);
        if (const auto found = s_MeshCache.find(key); found != s_MeshCache.end()) {
            found->second.used = ++cacheClock;
            minimum = found->second.data->boundsMin;
            maximum = found->second.data->boundsMax;
            return true;
        }
    }
    auto mesh = LoadMeshShared(filepath);
    if (!mesh)
        return false;
    minimum = mesh->boundsMin;
    maximum = mesh->boundsMax;
    return true;
}

void AssetManager::Clear() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    ++s_AssetEpoch;
    s_ClearRevision = ++s_AssetSequence;
    {
        std::lock_guard keyLock(s_AssetKeyMutex);
        s_AssetKeys.clear();
    }
    s_MeshVersions.clear();
    s_TextureVersions.clear();
    s_RetiredTextureVersions.fill(s_ClearRevision);
    s_MeshRequests.clear();
    s_TextureRequests.clear();
    s_MeshErrors.clear();
    s_TextureErrors.clear();
    s_TextureCache.clear();
    s_TextureDecodeFailures.clear();
    s_MeshCache.clear();
    s_TextureCacheMemoryBytes = 0;
    s_MeshCacheMemoryBytes = 0;
    s_TextureChangeSerial.fetch_add(1, std::memory_order_release);
}

size_t AssetManager::GetCachedTextureCount() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    return s_TextureCache.size();
}

size_t AssetManager::GetCachedMeshCount() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    return s_MeshCache.size();
}

size_t AssetManager::GetTextureCacheMemoryBytes() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    return s_TextureCacheMemoryBytes;
}

size_t AssetManager::GetMeshCacheMemoryBytes() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    return s_MeshCacheMemoryBytes;
}

size_t AssetManager::GetTotalCacheMemoryBytes() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    return s_TextureCacheMemoryBytes + s_MeshCacheMemoryBytes;
}

void AssetManager::SetCacheMemoryBudget(size_t maxBytes) {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    s_CacheMemoryBudget = maxBytes;
    EvictUnusedUnderBudget(0);
}

size_t AssetManager::GetCacheMemoryBudget() {
    std::lock_guard<std::mutex> lock(s_AssetMutex);
    return s_CacheMemoryBudget;
}
} // namespace LuxEngine
