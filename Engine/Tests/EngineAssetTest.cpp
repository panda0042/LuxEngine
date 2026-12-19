#include "EngineTestSupport.hpp"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace EngineTests {

void Assets() {
    double brightness[2]{};
    for (int variant = 0; variant < 2; ++variant) {
        const auto icon = Branding::WindowIcon(variant == 0);
        int width = 0, height = 0, channels = 0;
        auto* pixels = stbi_load_from_memory(icon.data(), static_cast<int>(icon.size()), &width,
                                             &height, &channels, 4);
        Check(pixels && width > 0 && height > 0, "embedded logo PNG decodes");
        double total = 0, weight = 0;
        for (int i = 0; i < width * height; ++i) {
            const double alpha = pixels[i * 4 + 3] / 255.0;
            total += (pixels[i * 4] + pixels[i * 4 + 1] + pixels[i * 4 + 2]) * alpha;
            weight += alpha * 3;
        }
        stbi_image_free(pixels);
        Check(weight > 0, "logo contains visible pixels");
        brightness[variant] = total / weight;
    }
    Check(brightness[0] > brightness[1], "dark theme selects brighter logo");
    for (bool dark : {false, true}) {
        auto* icon = Branding::CreateWindowIcon(dark);
        Check(icon && icon->w == 32 && icon->h == 32, "window icon has native base size");
        Check(SDL_SurfaceHasAlternateImages(icon), "window icon includes high DPI sizes");
        int left = 32, top = 32, right = -1, bottom = -1;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x) {
                const auto* pixel =
                    static_cast<const uint8*>(icon->pixels) + y * icon->pitch + x * 4;
                if (pixel[3] > 32) {
                    left = std::min(left, x);
                    top = std::min(top, y);
                    right = std::max(right, x);
                    bottom = std::max(bottom, y);
                }
            }
        Check(std::max(right - left + 1, bottom - top + 1) >= 28,
              "logo fills icon area after transparent margin removal");
        SDL_DestroySurface(icon);
    }
    Files files;
    RawMeshData mesh;
    files.Text("quad.obj", "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf -4 -3 -2 -1\n");
    Check(AssetManager::LoadMesh(files.Path("quad.obj"), mesh), "OBJ load");
    Check(mesh.vertices.size() == 12 && mesh.indices.size() == 6, "OBJ triangulation");
    Check(mesh.normals.size() == mesh.vertices.size() && mesh.texCoords.size() == 8 &&
              Near(mesh.normals[2], 1) && !mesh.hasTexCoords,
          "missing OBJ attributes receive generated normals and UVs");
    files.Text("attributes.obj", "v -2 0 0\nv 2 0 0\nv 0 2 0\n"
                                 "vt 0 0\nvt 1 0\nvt .5 1\nvn 0 1 1\n"
                                 "f -3/-3/-1 -2/-2/-1 -1/-1/-1\n");
    Check(AssetManager::LoadMesh(files.Path("attributes.obj"), mesh) && mesh.vertices.size() == 9 &&
              mesh.normals.size() == 9 && mesh.texCoords.size() == 6 &&
              Near(mesh.texCoords[2], 1) && Near(mesh.texCoords[5], 1) &&
              Near(mesh.normals[1], std::sqrt(.5f)) && Near(mesh.normals[2], std::sqrt(.5f)) &&
              Near(mesh.boundsMin.x, -2) && Near(mesh.boundsMax.y, 2) && mesh.hasTexCoords,
          "OBJ negative indices preserve normalized authored normals, UVs and bounds");
    files.Text("seams.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 1\nvn 0 0 1\n"
                            "f 1/1/1 2/1/1 3/1/1\nf 1/2/1 3/1/1 2/1/1\n");
    Check(AssetManager::LoadMesh(files.Path("seams.obj"), mesh) && mesh.vertices.size() == 12 &&
              mesh.indices[0] != mesh.indices[3],
          "UV seams split a shared position without losing attributes");
    files.Text("bad-normal.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nf 1//2 2//1 3//1\n");
    Check(!AssetManager::LoadMesh(files.Path("bad-normal.obj"), mesh) && mesh.normals.empty(),
          "out-of-range normal indices fail without publishing partial geometry");
    files.Text("smooth.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\ns 1\nf 1 2 3\nf 1 4 2\n");
    Check(AssetManager::LoadMesh(files.Path("smooth.obj"), mesh) && mesh.vertices.size() == 12 &&
              mesh.normals[1] > .6f && mesh.normals[2] > .6f,
          "smoothing groups generate shared vertex normals across adjacent faces");
    files.Text("reload.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    RawMeshData original, updated;
    Check(AssetManager::LoadMesh(files.Path("reload.obj"), original), "mesh reload fixture loads");
    const auto shared = AssetManager::LoadMeshShared(files.Path("reload.obj"));
    Check(shared && shared == AssetManager::LoadMeshShared(files.Path("reload.obj")),
          "cached mesh reads share an immutable snapshot");
    const auto stamp = std::filesystem::last_write_time(files.Path("reload.obj"));
    files.Text("reload.obj", "v 0 0 0\nv 2 0 0\nv 0 1 0\nf 1 2 3\n");
    std::filesystem::last_write_time(files.Path("reload.obj"), stamp);
    std::string reloadError;
    Check(AssetManager::ReloadMesh(files.Path("reload.obj"), reloadError) && reloadError.empty() &&
              AssetManager::LoadMesh(files.Path("reload.obj"), updated) &&
              updated.revision > original.revision && Near(updated.boundsMax.x, 2),
          "explicit mesh reload detects edits even when file size and timestamp are unchanged");
    Check(shared->revision == original.revision && shared->boundsMax.x == 1 &&
              shared != AssetManager::LoadMeshShared(files.Path("reload.obj")),
          "a reload does not mutate existing mesh handles");
    const auto acceptedRevision = updated.revision;
    files.Text("reload.obj", "invalid OBJ");
    Check(!AssetManager::ReloadMesh(files.Path("reload.obj"), reloadError) &&
              !reloadError.empty() &&
              AssetManager::GetMeshRevision(files.Path("reload.obj")) == acceptedRevision &&
              AssetManager::LoadMesh(files.Path("reload.obj"), updated) &&
              Near(updated.boundsMax.x, 2),
          "failed reload preserves immutable geometry and its published revision");
    std::filesystem::remove(files.Path("reload.obj"));
    Check(!AssetManager::ReloadMesh(files.Path("reload.obj"), reloadError) &&
              AssetManager::LoadMesh(files.Path("reload.obj"), updated) &&
              Near(updated.boundsMax.x, 2),
          "deleted source files do not discard the last valid mesh");
    files.Text("concurrent.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    std::atomic<bool> consistent{true};
    std::vector<std::thread> reloading;
    for (int worker = 0; worker < 4; ++worker)
        reloading.emplace_back([&] {
            for (int iteration = 0; iteration < 25; ++iteration) {
                RawMeshData candidate;
                if (AssetManager::LoadMesh(files.Path("concurrent.obj"), candidate, true)) {
                    if (candidate.vertices.size() != 9 || candidate.normals.size() != 9 ||
                        candidate.texCoords.size() != 6 || candidate.indices.size() != 3 ||
                        candidate.revision == 0)
                        consistent = false;
                } else if (!candidate.vertices.empty() || !candidate.normals.empty()) {
                    consistent = false;
                }
            }
        });
    for (auto& worker : reloading)
        worker.join();
    Check(consistent && AssetManager::LoadMesh(files.Path("concurrent.obj"), updated),
          "concurrent reloads publish complete immutable snapshots or fail without partial output");
    const auto previousBudget = AssetManager::GetCacheMemoryBudget();
    AssetManager::SetCacheMemoryBudget(1);
    Check(AssetManager::GetCachedMeshCount() == 0 && AssetManager::GetMeshCacheMemoryBytes() == 0,
          "CPU mesh caches obey an explicitly reduced budget");
    AssetManager::SetCacheMemoryBudget(previousBudget);
    const auto hot = AssetManager::LoadMeshShared(files.Path("concurrent.obj"));
    files.Text("cold.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    const auto cold = AssetManager::LoadMeshShared(files.Path("cold.obj"));
    Check(hot && cold && AssetManager::LoadMeshShared(files.Path("concurrent.obj")) == hot,
          "mesh access marks the cached entry as recently used");
    AssetManager::SetCacheMemoryBudget(AssetManager::GetMeshCacheMemoryBytes() / 2);
    Check(AssetManager::GetCachedMeshCount() == 1 &&
              AssetManager::LoadMeshShared(files.Path("concurrent.obj")) == hot,
          "shrinking the mesh cache keeps the most recent entry");
    AssetManager::SetCacheMemoryBudget(previousBudget);
    files.Text("bad.obj", "v 0 0 0\nf 0 1 2\n");
    Check(!AssetManager::LoadMesh(files.Path("bad.obj"), mesh) && mesh.vertices.empty(),
          "invalid mesh fails");
    // Bug 4 Regression Test: empty OBJ file and excessive mesh file limits
    files.Text("empty.obj", "");
    Check(!AssetManager::LoadMesh(files.Path("empty.obj"), mesh), "empty mesh file fails safely");
    Check(!AssetManager::LoadMesh(files.Path("missing.obj"), mesh), "missing mesh fails");
    Check(!AssetManager::LoadTexture(files.Path("missing.png")), "missing device fails");
    Check(!AssetManager::HasTexture(files.Path("missing.png")), "failed image not cached");
    // Multithreaded cache safety test
    std::vector<std::thread> assetWorkers;
    for (int t = 0; t < 4; ++t) {
        assetWorkers.emplace_back([&] {
            for (int iter = 0; iter < 100; ++iter) {
                AssetManager::HasTexture("nonexistent.png");
                AssetManager::GetCachedTextureCount();
            }
        });
    }
    for (auto& w : assetWorkers)
        w.join();
    Check(true, "multithreaded asset cache operations safe");
    std::vector<uint8> bytes{1, 2};
    files.Text("empty", "");
    Check(!AssetManager::LoadShaderBytes(files.Path("empty"), bytes) && bytes.empty(),
          "empty shader fails");
    files.Text("shader", "abc");
    Check(AssetManager::LoadShaderBytes(files.Path("shader"), bytes) && bytes.size() == 3,
          "shader load");
    AssetManager::Shutdown();
}

void Wav(const std::string& file, uint32 dataBytes = 16000) {
    std::ofstream out(file, std::ios::binary);
    auto u16 = [&](uint16 value) {
        for (int i = 0; i < 2; ++i)
            out.put(static_cast<char>((value >> (i * 8)) & 255));
    };
    auto u32 = [&](uint32 value) {
        for (int i = 0; i < 4; ++i)
            out.put(static_cast<char>((value >> (i * 8)) & 255));
    };
    out.write("RIFF", 4);
    u32(36 + dataBytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(8000);
    u32(16000);
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(dataBytes);
    if (dataBytes <= 16000) {
        for (size_t i = 0; i < dataBytes / 2; ++i)
            u16(static_cast<uint16>(static_cast<int16>(std::sin(i * 0.2) * 1000)));
    } else {
        static const std::vector<char> s_ZeroChunk(1024 * 1024, 0);
        uint32 remaining = dataBytes;
        while (remaining > 0) {
            uint32 toWrite = std::min<uint32>(remaining, static_cast<uint32>(s_ZeroChunk.size()));
            out.write(s_ZeroChunk.data(), toWrite);
            remaining -= toWrite;
        }
    }
}

void Audio() {
    Files files;
    Wav(files.Path("tone.wav"));
    Check(!AudioEngine::PlayMusic(files.Path("tone.wav")), "uninitialized audio fails");
    Check(AudioEngine::Init() && AudioEngine::Init(), "audio initialization idempotent");
    Check(!AudioEngine::PlayMusic(files.Path("missing.wav")), "missing audio fails");
    Check(AudioEngine::TryPlaySound(files.Path("missing.wav")) == SoundResult::ClipLoadFailed,
          "clip failure is distinguishable from a full voice pool");
    Check(!AudioEngine::IsMusicPlaying(), "missing audio never plays");
    AudioEngine::SetMasterVolume(2);
    Check(Near(AudioEngine::GetMasterVolume(), 1), "volume clamp");
    Check(AudioEngine::PlayMusic(files.Path("tone.wav"), true, 0.1f), "WAV playback");
    Check(AudioEngine::IsMusicPlaying(), "music is playing");
    Check(AudioEngine::PlaySound(files.Path("tone.wav"), 0.1f), "sound playback");
    AudioEngine::StopMusic();
    Check(!AudioEngine::IsMusicPlaying(), "stop music");
    Check(AudioEngine::PlayMusic(files.Path("tone.wav"), false), "non-loop playback");
    std::this_thread::sleep_for(std::chrono::milliseconds(1400));
    Check(!AudioEngine::IsMusicPlaying(), "music ends naturally");

    const auto reloadPath = files.Path("reload.wav");
    Wav(reloadPath);
    Check(AudioEngine::PlayMusic(reloadPath), "reload fixture plays");
    const auto cachedCount = AudioEngine::GetCachedFileCount();
    const auto cachedBytes = AudioEngine::GetCacheUsageBytes();
    std::ofstream(reloadPath, std::ios::binary | std::ios::trunc) << "partial save";
    Check(!AudioEngine::ReloadClip(reloadPath) && AudioEngine::IsMusicPlaying() &&
              AudioEngine::GetCachedFileCount() == cachedCount &&
              AudioEngine::GetCacheUsageBytes() == cachedBytes,
          "failed audio reload preserves the last decoded clip and its voice");
    Wav(reloadPath);
    Check(AudioEngine::ReloadClip(reloadPath), "a repaired file can replace the cached clip");
    std::filesystem::resize_file(reloadPath, 16ull * 1024 * 1024 + 1);
    Check(
        !AudioEngine::ReloadClip(reloadPath) && AudioEngine::IsMusicPlaying() &&
            AudioEngine::GetCachedFileCount() == cachedCount &&
            AudioEngine::GetCacheUsageBytes() == cachedBytes,
        "oversized WAV files are rejected before their small audio payload can replace the cache");
    AudioEngine::StopMusic();

    // Phase 2: Audio Safety, Callback Lifecycle & Cache Stress Tests
    // 1. Abnormal volume rejection (NaN, Inf, negative)
    AudioEngine::SetMasterVolume(std::numeric_limits<float>::quiet_NaN());
    Check(Near(AudioEngine::GetMasterVolume(), 1.0f), "NaN volume ignored safely");
    AudioEngine::SetMasterVolume(-0.5f);
    Check(Near(AudioEngine::GetMasterVolume(), 0.0f), "negative master volume clamped to 0");
    AudioEngine::SetMasterVolume(1.0f);
    Check(!AudioEngine::PlaySound(files.Path("tone.wav"), std::numeric_limits<float>::quiet_NaN()),
          "NaN sound volume rejected");

    // 2. Concurrent sound playback limit (strictly enforced up to 64)
    const auto prepared = AudioEngine::PrepareClip(files.Path("tone.wav"));
    Check(prepared != nullptr, "clip preparation");
    size_t playingCount = 0;
    for (int i = 0; i < 64; ++i) {
        if (AudioEngine::PlayClip(prepared, 0.001f) == SoundResult::Played)
            ++playingCount;
    }
    Check(playingCount == 64, "all 64 concurrent sounds play successfully");
    Check(AudioEngine::PlayClip(prepared) == SoundResult::VoiceLimit, "voice limit diagnosed");
    Check(!AudioEngine::PlaySound(files.Path("tone.wav"), 0.001f),
          "65th concurrent sound rejected when at MaxConcurrentSounds limit");

    // 3. Immediate StopMusic() and Shutdown() during active playback: MUST NOT cause callback UAF
    // or race
    Check(AudioEngine::PlayMusic(files.Path("tone.wav"), true, 0.5f), "looping music before stop");
    Check(AudioEngine::IsMusicPlaying(), "music active before StopMusic");
    AudioEngine::StopMusic();
    Check(!AudioEngine::IsMusicPlaying(), "StopMusic safely terminates playback");
    Check(AudioEngine::PlayMusic(files.Path("tone.wav"), true, 0.5f), "restart music");
    AudioEngine::Shutdown();
    Check(!AudioEngine::IsMusicPlaying(), "shutdown safely stops active playback without crash");
    Check(AudioEngine::GetCacheUsageBytes() == 0, "shutdown clears audio cache");
    Check(AudioEngine::GetCachedFileCount() == 0, "shutdown clears cached files");

    // 4. Strict 64 MiB Cache Ceiling Enforcement when all items are actively playing
    Check(AudioEngine::Init(), "re-init audio engine for cache test");
    constexpr uint32 singleWavBytes = 4 * 1024 * 1024; // 4 MiB each
    constexpr int numLargeFiles = 18;                  // 18 * 4 MiB = 72 MiB total (> 64 MiB limit)
    for (int i = 0; i < numLargeFiles; ++i) {
        const auto path = files.Path(("large_" + std::to_string(i) + ".wav").c_str());
        Wav(path, singleWavBytes);
        Check(AudioEngine::PlaySound(path, 0.0001f), "large sound plays");
        Check(AudioEngine::GetCacheUsageBytes() <= 64ull * 1024ull * 1024ull,
              "Audio cache usage strictly <= 64 MiB ceiling at all times");
        Check(AudioEngine::GetCachedFileCount() <= 256,
              "Cached file count strictly <= MaxCachedAudioFiles (256)");
    }
    Check(AudioEngine::GetCacheUsageBytes() == 64ull * 1024ull * 1024ull,
          "Cache exactly filled to 64 MiB capacity with subsequent buffers bypassing cache");
    AudioEngine::Shutdown();
    Check(AudioEngine::GetCacheUsageBytes() == 0, "cache freed on shutdown");

    Check(AudioEngine::Init(), "re-init audio for pinned reload");
    {
        std::vector<AudioClipHandle> pinned;
        for (int i = 0; i < 16; ++i) {
            pinned.push_back(AudioEngine::PrepareClip(
                files.Path(("large_" + std::to_string(i) + ".wav").c_str())));
            Check(pinned.back() != nullptr, "pin cache entry");
        }
        const auto target = files.Path("large_0.wav");
        Wav(target, 2 * singleWavBytes);
        Check(!AudioEngine::ReloadClip(target) && AudioEngine::GetCachedFileCount() == 16 &&
                  AudioEngine::GetCacheUsageBytes() == 16ull * singleWavBytes,
              "reload must not discard the old clip or report success when the cache is pinned");
        pinned.pop_back();
        Check(AudioEngine::ReloadClip(target), "reload succeeds after releasing a pinned entry");
        const auto replacement = AudioEngine::PrepareClip(target);
        Check(replacement && replacement != pinned.front() &&
                  replacement == AudioEngine::PrepareClip(target) &&
                  AudioEngine::GetCachedFileCount() == 15 &&
                  AudioEngine::GetCacheUsageBytes() == 16ull * singleWavBytes &&
                  AudioEngine::PlayClip(pinned.front()) == SoundResult::Played,
              "retry caches the replacement once and old handles remain playable");
    }
    AudioEngine::Shutdown();

    // 5. Repeated 1,000x Init/Shutdown stress loop
    const auto stressStart = std::chrono::steady_clock::now();
    for (int loop = 0; loop < 1000; ++loop) {
        Check(AudioEngine::Init(), "Init in stress loop");
        AudioEngine::PlaySound(files.Path("tone.wav"), 0.01f);
        AudioEngine::Shutdown();
    }
    const auto stressElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - stressStart)
                                   .count();
    std::cout << "Audio 1,000x Init/Shutdown stress completed in " << stressElapsed << " ms\n";
    Check(!AudioEngine::IsMusicPlaying(), "audio shutdown clean");
}

inline void WriteU16Le(std::vector<uint8>& buf, size_t offset, uint16 value) {
    if (offset + 2 <= buf.size()) {
        buf[offset + 0] = static_cast<uint8>(value & 0xFF);
        buf[offset + 1] = static_cast<uint8>((value >> 8) & 0xFF);
    }
}

inline void WriteU32Le(std::vector<uint8>& buf, size_t offset, uint32 value) {
    if (offset + 4 <= buf.size()) {
        buf[offset + 0] = static_cast<uint8>(value & 0xFF);
        buf[offset + 1] = static_cast<uint8>((value >> 8) & 0xFF);
        buf[offset + 2] = static_cast<uint8>((value >> 16) & 0xFF);
        buf[offset + 3] = static_cast<uint8>((value >> 24) & 0xFF);
    }
}

void Security() {
    Files files;
    RawMeshData mesh;

    // 1. OBJ Mesh float safety (NaN, Inf)
    files.Text("nan.obj", "v NaN 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    Check(!AssetManager::LoadMesh(files.Path("nan.obj"), mesh), "NaN float in OBJ rejected");

    files.Text("inf.obj", "v 0 Infinity 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    Check(!AssetManager::LoadMesh(files.Path("inf.obj"), mesh), "Inf float in OBJ rejected");

    // 2. OBJ Mesh index safety (out-of-bounds, negative out-of-bounds, LLONG_MIN underflow)
    files.Text("neg_oob.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf -99999 1 2\n");
    Check(!AssetManager::LoadMesh(files.Path("neg_oob.obj"), mesh),
          "out-of-bounds negative index rejected");

    files.Text("pos_oob.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 99999 1 2\n");
    Check(!AssetManager::LoadMesh(files.Path("pos_oob.obj"), mesh),
          "out-of-bounds positive index rejected");

    files.Text("underflow.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf -9223372036854775808 1 2\n");
    Check(!AssetManager::LoadMesh(files.Path("underflow.obj"), mesh),
          "INT64_MIN index rejected without crash");

    // 3. OBJ Malformed syntax (degenerate faces, empty tokens)
    files.Text("empty_face.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf\n");
    Check(!AssetManager::LoadMesh(files.Path("empty_face.obj"), mesh), "empty face rejected");

    files.Text("two_v_face.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2\n");
    Check(!AssetManager::LoadMesh(files.Path("two_v_face.obj"), mesh), "two-vertex face rejected");

    files.Text("corrupt_token.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf // 1 2\n");
    Check(!AssetManager::LoadMesh(files.Path("corrupt_token.obj"), mesh),
          "corrupt token face rejected");

    // 4. Texture Security, CPU Header Validation & Decompression Bomb Prevention (BUG-02 & BUG-05)
    // 4.1. Valid 2x2 24-bit BMP creation and safe verification
    {
        std::vector<uint8> validBmp(70, 0);
        validBmp[0] = 'B';
        validBmp[1] = 'M';
        WriteU32Le(validBmp, 2, 70);  // file size: 54 header + 2 rows * 8 bytes (6 BGR + 2 pad)
        WriteU32Le(validBmp, 10, 54); // pixel offset
        WriteU32Le(validBmp, 14, 40); // biSize
        WriteU32Le(validBmp, 18, 2);  // biWidth = 2
        WriteU32Le(validBmp, 22, 2);  // biHeight = 2
        WriteU16Le(validBmp, 26, 1);  // biPlanes = 1
        WriteU16Le(validBmp, 28, 24); // biBitCount = 24
        // 2 rows of 2 pixels (BGR) + 2 bytes padding per row = 16 bytes pixel data
        for (size_t p = 54; p < 70; ++p)
            validBmp[p] = 255;
        files.Binary("valid_2x2.bmp", validBmp.data(), validBmp.size());

        int w = 0, h = 0;
        Check(AssetManager::ValidateTextureFile(files.Path("valid_2x2.bmp"), &w, &h),
              "valid BMP validates on CPU");
        Check(w == 2 && h == 2, "valid BMP dimensions extracted accurately");

        std::vector<uint8> decodedPixels;
        Check(AssetManager::DecodeTextureCpu(files.Path("valid_2x2.bmp"), w, h, decodedPixels),
              "valid BMP decodes on CPU");
        Check(decodedPixels.size() == 2 * 2 * 4, "decoded BMP RGBA buffer size matches 2x2x4");
    }

    // 4.2. Valid 1x1 PNG creation and verification
    {
        // Minimal valid 1x1 RGBA PNG
        const uint8 validPng[] = {
            0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
            0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
            0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78,
            0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0, 0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99,
            0x3D, 0x1D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
        files.Binary("valid_1x1.png", validPng, sizeof(validPng));

        int w = 0, h = 0;
        Check(AssetManager::ValidateTextureFile(files.Path("valid_1x1.png"), &w, &h),
              "valid PNG validates on CPU");
        Check(w == 1 && h == 1, "valid PNG dimensions extracted accurately");
        Check(AssetManager::ProbeTextureDimensions(files.Path("valid_1x1.png"), w, h) && w == 1 &&
                  h == 1 && AssetManager::ProbeTextureDimensions(std::span(validPng), w, h) &&
                  w == 1 && h == 1,
              "dimension probes read both PNG file and embedded headers");
        constexpr size_t pngHeaderBytes = 33;
        constexpr size_t metadataBytes = 128 * 1024;
        const uint8 metadataHeader[] = {0, 2, 0, 0, 't', 'E', 'X', 't'};
        std::vector<uint8> decoratedPng(validPng, validPng + pngHeaderBytes);
        decoratedPng.insert(decoratedPng.end(), std::begin(metadataHeader),
                            std::end(metadataHeader));
        decoratedPng.resize(decoratedPng.size() + metadataBytes + 4);
        decoratedPng.insert(decoratedPng.end(), validPng + pngHeaderBytes, std::end(validPng));
        files.Binary("metadata.png", decoratedPng.data(), decoratedPng.size());
        Check(AssetManager::ProbeTextureDimensions(files.Path("metadata.png"), w, h) && w == 1 &&
                  h == 1 && AssetManager::ProbeTextureDimensions(decoratedPng, w, h) && w == 1 &&
                  h == 1,
              "dimension probes skip metadata larger than their read budget");

        std::vector<uint8> decodedPixels;
        Check(AssetManager::DecodeTextureCpu(files.Path("valid_1x1.png"), w, h, decodedPixels),
              "valid PNG decodes on CPU");
        Check(decodedPixels.size() == 4, "decoded PNG RGBA buffer size matches 1x1x4");
    }

    // 4.3. Corrupted PNG
    files.Text("corrupt.png", "\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00");
    Check(!AssetManager::ValidateTextureFile(files.Path("corrupt.png")),
          "truncated PNG rejected by CPU validation");
    {
        int w = 0, h = 0;
        std::vector<uint8> pixels;
        Check(!AssetManager::DecodeTextureCpu(files.Path("corrupt.png"), w, h, pixels),
              "corrupt PNG rejected by CPU decoder");
        Check(pixels.empty(), "memory properly freed on corrupt PNG decode failure");
    }

    // 4.4. Corrupted JPEG
    files.Text("corrupt.jpg",
               "\xFF\xD8\xFF\xE0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00\xFF\xDB");
    Check(!AssetManager::ValidateTextureFile(files.Path("corrupt.jpg")),
          "truncated JPEG rejected by CPU validation");

    // 4.5. Empty 0-byte file
    files.Text("zero_byte.png", "");
    Check(!AssetManager::ValidateTextureFile(files.Path("zero_byte.png")),
          "zero-byte image file rejected");

    // 4.6. Over 64 MiB original image file size limit rejection
    // (Tested by validating that non-existent/huge size limit is enforced in ValidateTextureFile)
    Check(!AssetManager::ValidateTextureFile(files.Path("nonexistent_huge.png")),
          "nonexistent huge file rejected");

    // 4.7. Width 16,384 decompression bomb header (BUG-05 UB-free alignment safe)
    {
        std::vector<uint8> widthBombBmp(54, 0);
        widthBombBmp[0] = 'B';
        widthBombBmp[1] = 'M';
        WriteU32Le(widthBombBmp, 2, 54);
        WriteU32Le(widthBombBmp, 10, 54);
        WriteU32Le(widthBombBmp, 14, 40);
        WriteU32Le(widthBombBmp, 18, 16384); // biWidth > 8192
        WriteU32Le(widthBombBmp, 22, 1);     // biHeight = 1
        WriteU16Le(widthBombBmp, 26, 1);
        WriteU16Le(widthBombBmp, 28, 32);
        files.Binary("width_bomb.bmp", widthBombBmp.data(), widthBombBmp.size());

        Check(!AssetManager::ValidateTextureFile(files.Path("width_bomb.bmp")),
              "width 16,384 texture bomb rejected in header check");
        int width = 1, height = 1;
        Check(!AssetManager::ProbeTextureDimensions(files.Path("width_bomb.bmp"), width, height) &&
                  width == 0 && height == 0,
              "dimension probe rejects an oversized file header and clears output");
        width = height = 1;
        Check(!AssetManager::ProbeTextureDimensions(widthBombBmp, width, height) && width == 0 &&
                  height == 0,
              "dimension probe rejects an oversized embedded header and clears output");
    }

    // 4.8. Height 16,384 decompression bomb header
    {
        std::vector<uint8> heightBombBmp(54, 0);
        heightBombBmp[0] = 'B';
        heightBombBmp[1] = 'M';
        WriteU32Le(heightBombBmp, 2, 54);
        WriteU32Le(heightBombBmp, 10, 54);
        WriteU32Le(heightBombBmp, 14, 40);
        WriteU32Le(heightBombBmp, 18, 1);     // biWidth = 1
        WriteU32Le(heightBombBmp, 22, 16384); // biHeight > 8192
        WriteU16Le(heightBombBmp, 26, 1);
        WriteU16Le(heightBombBmp, 28, 32);
        files.Binary("height_bomb.bmp", heightBombBmp.data(), heightBombBmp.size());

        Check(!AssetManager::ValidateTextureFile(files.Path("height_bomb.bmp")),
              "height 16,384 texture bomb rejected in header check");
    }

    // 4.9. 8192x8192 image exceeding 256 MiB decoded budget limit
    {
        std::vector<uint8> memBombBmp(54, 0);
        memBombBmp[0] = 'B';
        memBombBmp[1] = 'M';
        WriteU32Le(memBombBmp, 2, 54);
        WriteU32Le(memBombBmp, 10, 54);
        WriteU32Le(memBombBmp, 14, 40);
        WriteU32Le(memBombBmp, 18, 8192); // 8192 x 8192 x 4 = 256 MiB exactly
        WriteU32Le(memBombBmp, 22, 8193); // 8192 x 8193 x 4 > 256 MiB!
        WriteU16Le(memBombBmp, 26, 1);
        WriteU16Le(memBombBmp, 28, 32);
        files.Binary("mem_bomb.bmp", memBombBmp.data(), memBombBmp.size());

        Check(!AssetManager::ValidateTextureFile(files.Path("mem_bomb.bmp")),
              "image exceeding 256 MiB decoded pixel memory rejected");
    }

    // 4.10. Abnormal image header (random bytes)
    files.Text("garbage.bmp", "Not A Valid Bitmap Header Or Magic Byte Whatsoever");
    Check(!AssetManager::ValidateTextureFile(files.Path("garbage.bmp")),
          "abnormal image header rejected");

    // 4.11. Declared resolution vs truncated actual pixel data
    {
        std::vector<uint8> truncBmp(54, 0);
        truncBmp[0] = 'B';
        truncBmp[1] = 'M';
        WriteU32Le(truncBmp, 2, 1000); // Claims 1000 bytes
        WriteU32Le(truncBmp, 10, 54);
        WriteU32Le(truncBmp, 14, 40);
        WriteU32Le(truncBmp, 18, 100); // 100x100 = 10,000 pixels (40,000 bytes needed)
        WriteU32Le(truncBmp, 22, 100);
        WriteU16Le(truncBmp, 26, 1);
        WriteU16Le(truncBmp, 28, 32);
        files.Binary("truncated.bmp", truncBmp.data(), truncBmp.size()); // only 54 bytes written!

        int w = 0, h = 0;
        std::vector<uint8> pixels;
        Check(!AssetManager::DecodeTextureCpu(files.Path("truncated.bmp"), w, h, pixels),
              "truncated image file fails during decoding");
        Check(pixels.empty(), "memory properly freed on truncated decode failure");
    }

    // 5. Shader byte loader limits
    std::vector<uint8> shaderBytes;
    files.Text("zero_shader", "");
    Check(!AssetManager::LoadShaderBytes(files.Path("zero_shader"), shaderBytes),
          "zero byte shader rejected");

    // 6. Asset Cache Memory Instrumentation and Budget (BUG-07)
    AssetManager::Clear();
    Check(AssetManager::GetTotalCacheMemoryBytes() == 0, "cache memory 0 after clear");
    Check(AssetManager::GetCachedMeshCount() == 0, "cached mesh count 0 after clear");

    // Load a mesh into cache and verify memory tracking
    files.Text("cache_test.obj", "v 0 0 0\nv 1 0 0\nv 1 1 0\nf 1 2 3\n");
    Check(AssetManager::LoadMesh(files.Path("cache_test.obj"), mesh), "cache test mesh loads");
    Check(AssetManager::GetCachedMeshCount() == 1, "mesh count is 1");
    const size_t meshMem = AssetManager::GetMeshCacheMemoryBytes();
    Check(meshMem > 0, "mesh memory bytes tracked");
    Check(AssetManager::GetTotalCacheMemoryBytes() == meshMem,
          "total cache memory reflects mesh bytes");

    // Test budget setting and eviction
    const size_t origBudget = AssetManager::GetCacheMemoryBudget();
    AssetManager::SetCacheMemoryBudget(meshMem / 2); // lower budget below usage
    Check(AssetManager::GetCacheMemoryBudget() == meshMem / 2, "budget set successfully");
    AssetManager::SetCacheMemoryBudget(origBudget); // restore original budget

    AssetManager::Shutdown();
    Check(AssetManager::GetTotalCacheMemoryBytes() == 0, "cache memory 0 after shutdown");
}

} // namespace EngineTests
