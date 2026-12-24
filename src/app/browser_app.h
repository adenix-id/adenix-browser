#pragma once

#include "../utils/platform_compat.h"
#include <filesystem>
#include <memory>
#include <string>

namespace adenix {

class MainWindow;

class BrowserApp {
public:
#ifdef _WIN32
    BrowserApp(HINSTANCE hInstance);
    int Run(int nCmdShow = SW_SHOW, const std::wstring& cmdLine = L"");
#else
    BrowserApp(int argc = 0, char** argv = nullptr);
    int Run(int nCmdShow = 1, const std::wstring& cmdLine = L"");
#endif
    ~BrowserApp();

    std::filesystem::path GetUserDataDir() const { return userDataDir_; }

private:
    bool InitializeDirectories(bool isIsolatedMode, const std::string& profileId);

#ifdef _WIN32
    HINSTANCE hInstance_;
    bool comInitialized_ = false;
#else
    int argc_ = 0;
    char** argv_ = nullptr;
#endif
    std::filesystem::path userDataDir_;
    std::unique_ptr<MainWindow> mainWindow_;
};

} // namespace adenix
