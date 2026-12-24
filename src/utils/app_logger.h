#pragma once

#include <filesystem>
#include <string>

namespace adenix {

class AppLogger {
public:
    static void Initialize(const std::filesystem::path& logsDirOverride = {});
    static void InstallFatalHandlers();

    static void LogInfo(const std::wstring& category, const std::wstring& message);
    static void LogWarning(const std::wstring& category, const std::wstring& message);
    static void LogError(const std::wstring& category, const std::wstring& message);

    static std::filesystem::path GetLogsDirectory();
    static std::filesystem::path GetMainLogPath();
};

} // namespace adenix
