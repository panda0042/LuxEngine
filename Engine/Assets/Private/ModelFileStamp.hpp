#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace LuxEngine::ModelFiles {
namespace fs = std::filesystem;

struct FileStamp {
    fs::path requested;
    fs::path resolved;
    fs::file_time_type modified;
    uintmax_t size = 0;
#if defined(_WIN32)
    struct NativeIdentity {
        uint64_t written;
        uint64_t fileIndex;
        uint32_t volume;
        bool operator==(const NativeIdentity&) const = default;
    };

    std::optional<NativeIdentity> native;
#elif defined(__unix__) || defined(__APPLE__)
    std::uintmax_t device = 0;
    std::uintmax_t inode = 0;
#endif
};

#if defined(_WIN32)
inline std::optional<FileStamp> ProbeWindowsFile(const fs::path& path) {
    const auto raw = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return std::nullopt;
    const std::unique_ptr<void, decltype(&CloseHandle)> file(raw, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)))
        return std::nullopt;
    std::array<wchar_t, 512> local{};
    const auto canonicalName = [&](wchar_t* output, DWORD capacity) {
        return GetFinalPathNameByHandleW(file.get(), output, capacity,
                                         FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    };
    const auto length = canonicalName(local.data(), static_cast<DWORD>(local.size()));
    if (!length)
        return std::nullopt;
    std::wstring large;
    std::wstring_view name;
    if (length < local.size()) {
        name = {local.data(), length};
    } else {
        large.resize(length);
        const auto written = canonicalName(large.data(), length);
        if (!written || written >= length)
            return std::nullopt;
        name = {large.data(), written};
    }
    fs::path resolved;
    if (name.starts_with(L"\\\\?\\UNC\\")) {
        resolved = std::wstring(L"\\\\") + std::wstring(name.substr(8));
    } else if (name.starts_with(L"\\\\?\\") && name.size() >= 7 && name[5] == L':' &&
               name[6] == L'\\') {
        resolved = name.substr(4);
    } else {
        return std::nullopt;
    }
    const auto combine = [](DWORD high, DWORD low) { return (uint64_t{high} << 32) | low; };
    return FileStamp{path,
                     std::move(resolved),
                     {},
                     combine(info.nFileSizeHigh, info.nFileSizeLow),
                     FileStamp::NativeIdentity{combine(info.ftLastWriteTime.dwHighDateTime,
                                                       info.ftLastWriteTime.dwLowDateTime),
                                               combine(info.nFileIndexHigh, info.nFileIndexLow),
                                               info.dwVolumeSerialNumber}};
}
#endif

inline std::optional<FileStamp> ProbeFile(const fs::path& path) {
#if defined(_WIN32)
    if (auto native = ProbeWindowsFile(path))
        return native;
#endif
    std::error_code error;
    auto resolved = fs::canonical(path, error);
    if (error)
        return std::nullopt;
    const fs::directory_entry entry(resolved, error);
    if (error || !entry.is_regular_file(error) || error)
        return std::nullopt;
    const auto size = entry.file_size(error);
    if (error)
        return std::nullopt;
    const auto modified = entry.last_write_time(error);
    if (error)
        return std::nullopt;
    FileStamp result{path, std::move(resolved), modified, size};
#if defined(__unix__) || defined(__APPLE__)
    struct stat identity{};
    if (::stat(result.resolved.c_str(), &identity) != 0 || !S_ISREG(identity.st_mode))
        return std::nullopt;
    result.device = static_cast<std::uintmax_t>(identity.st_dev);
    result.inode = static_cast<std::uintmax_t>(identity.st_ino);
#endif
    return result;
}

inline bool SameFileStamp(const FileStamp& expected, const FileStamp& actual) {
    if (actual.resolved != expected.resolved || actual.size != expected.size)
        return false;
#if defined(_WIN32)
    if (expected.native || actual.native)
        return expected.native == actual.native;
#elif defined(__unix__) || defined(__APPLE__)
    if (expected.device != actual.device || expected.inode != actual.inode)
        return false;
#endif
    return expected.modified == actual.modified;
}

inline bool Current(const FileStamp& stamp) {
    const auto actual = ProbeFile(stamp.requested);
    return actual && SameFileStamp(stamp, *actual);
}

} // namespace LuxEngine::ModelFiles
