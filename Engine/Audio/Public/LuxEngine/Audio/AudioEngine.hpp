#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <string>

namespace LuxEngine {

struct AudioClip;
using AudioClipHandle = Ref<const AudioClip>;
enum class SoundResult {
    Played,
    Unavailable,
    InvalidVolume,
    ClipLoadFailed,
    VoiceLimit,
    StreamFailed
};

class LUX_API AudioEngine {
public:
    static bool Init();
    static void Shutdown();

    static void SetMasterVolume(float volume);
    static float GetMasterVolume();

    static AudioClipHandle PrepareClip(const std::string& file);
    static SoundResult PlayClip(AudioClipHandle clip, float volume = 1.0f);
    static SoundResult TryPlaySound(const std::string& soundName, float volume = 1.0f);
    static bool ReloadClip(const std::string& file);
    static bool PlaySound(const std::string& soundName, float volume = 1.0f);
    static bool PlayMusic(const std::string& musicName, bool loop = true, float volume = 1.0f);
    static void StopMusic();
    static bool IsMusicPlaying();

    static uint64 GetCacheUsageBytes();
    static size_t GetCachedFileCount();
};

} // namespace LuxEngine
