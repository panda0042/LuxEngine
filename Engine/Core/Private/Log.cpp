#include <LuxEngine/Core/Log.hpp>
#include <SDL3/SDL_log.h>
#include <algorithm>
#include <deque>
#include <mutex>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace LuxEngine {
namespace {
std::mutex logMutex;
std::deque<LogEntry> history;
uint64_t nextSequence = 0;
} // namespace

uint64_t Log::LatestSequence() {
    std::lock_guard lock(logMutex);
    return nextSequence;
}

std::vector<LogEntry> Log::ReadAfter(uint64_t sequence) {
    std::lock_guard lock(logMutex);
    if (sequence >= nextSequence || history.empty())
        return {};
    const auto count = std::min<uint64_t>(nextSequence - sequence, history.size());
    return {history.end() - static_cast<std::ptrdiff_t>(count), history.end()};
}

void Log::ConfigureUtf8Output() noexcept {
#ifdef _WIN32
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
#endif
}

void Log::Init() {
    ConfigureUtf8Output();
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[LuxEngine::Log] Initialized logger.");
}

void Log::Shutdown() {
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[LuxEngine::Log] Shutdown logger.");
}

void Log::Print(LogLevel level, std::string_view message) {
    {
        std::lock_guard lock(logMutex);
        history.push_back({++nextSequence, level, std::string(message.substr(0, 16384))});
        while (history.size() > 2000)
            history.pop_front();
    }
    const char* msgStr = message.empty() ? "" : message.data();
    const int msgLen = static_cast<int>(message.length());

    switch (level) {
    case LogLevel::Trace:
    case LogLevel::Info:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[LuxEngine] %.*s", msgLen, msgStr);
        break;
    case LogLevel::Warn:
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[LuxEngine WARN] %.*s", msgLen, msgStr);
        break;
    case LogLevel::Error:
    case LogLevel::Fatal:
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[LuxEngine ERROR] %.*s", msgLen, msgStr);
        break;
    }
}

void Log::Info(std::string_view message) {
    Print(LogLevel::Info, message);
}

void Log::Warn(std::string_view message) {
    Print(LogLevel::Warn, message);
}

void Log::Error(std::string_view message) {
    Print(LogLevel::Error, message);
}

} // namespace LuxEngine
