#pragma once

#include <LuxEngine/Core/Core.hpp>

namespace LuxEngine::Testing {
enum class SaveFault {
    None,
    TempWriteFailure,
    DiskFull,
    ReplaceAccessDenied,
    ReplaceFailedAfterBackup,
    BackupRestoreFailure
};
LUX_API void InjectSaveFault(SaveFault fault, uint32 count = 1);
LUX_API void ClearSaveFaults();
} // namespace LuxEngine::Testing
