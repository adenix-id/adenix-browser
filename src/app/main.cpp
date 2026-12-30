#include "browser_app.h"
#ifdef _WIN32
#include "../shell/shell_dialog_helper.h"
#include "../utils/app_logger.h"
#include <windows.h>
#include <sal.h>
#include <shobjidl.h>
#include <string>

namespace {
std::wstring Utf8ToWideSafe(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n > 1) {
        std::wstring w(static_cast<size_t>(n - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
        return w;
    }
    int acp = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    if (acp > 1) {
        std::wstring w(static_cast<size_t>(acp - 1), L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), acp);
        return w;
    }
    std::wstring w;
    w.reserve(s.size());
    for (unsigned char c : s) {
        w.push_back(static_cast<wchar_t>(c));
    }
    return w;
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE hInstance,
                    _In_opt_ HINSTANCE hPrevInstance,
                    _In_ PWSTR pCmdLine,
                    _In_ int nCmdShow) {
    UNREFERENCED_PARAMETER(hPrevInstance);
    adenix::AppLogger::Initialize();
    adenix::AppLogger::InstallFatalHandlers();
    adenix::AppLogger::LogInfo(L"Startup", L"Adenix Browser Windows launching.");

    SetCurrentProcessExplicitAppUserModelID(L"Adenix.Browser.App.1.0");

    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) &&
        !SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE)) {
        SetProcessDPIAware();
    }

    if (adenix::shell_dialogs::IsInternalDialogHelperCmdLine(pCmdLine)) {
        return adenix::shell_dialogs::RunInternalDialogHelperMain(pCmdLine);
    }

    try {
        adenix::BrowserApp app(hInstance);
        int code = app.Run(nCmdShow, pCmdLine ? pCmdLine : L"");
        adenix::AppLogger::LogInfo(L"Shutdown", L"Adenix Browser exited cleanly with code=" + std::to_wstring(code));
        return code;
    } catch (const std::exception& ex) {
        std::wstring werr = Utf8ToWideSafe(ex.what());
        adenix::AppLogger::LogError(L"Startup", L"Unhandled std::exception in wWinMain: " + werr);
        MessageBoxW(nullptr, (L"Terjadi kesalahan pada Adenix Browser:\n" + werr).c_str(),
                    L"Adenix Browser - Error", MB_ICONERROR | MB_OK);
        return 1;
    } catch (...) {
        adenix::AppLogger::LogError(L"Startup", L"Unhandled unknown exception in wWinMain");
        MessageBoxW(nullptr, L"Terjadi kesalahan kritis yang tidak diketahui pada Adenix Browser.",
                    L"Adenix Browser - Error", MB_ICONERROR | MB_OK);
        return 1;
    }
}
#else
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    // WebKitGTK 2.52+ on Linux X11 + integrated GPUs (e.g. AMD Radeon Vega / Intel):
    // 1. WEBKIT_DISABLE_DMABUF_RENDERER=1 triggers a WebKitGTK 2.52 SIGSEGV in DrawingAreaProxy.
    // 2. Per-tab Mesa/EGL accelerated compositing contexts exhaust iGPU VRAM/GTT with 5+ tabs
    //    ("MESA: error: amdgpu: Failed to allocate a buffer"), causing tabs to render blank.
    // Combining WEBKIT_DMABUF_RENDERER_FORCE_SHM=1 + WEBKIT_DISABLE_COMPOSITING_MODE=1 keeps
    // DrawingAreaProxy crash-free while eliminating GPU VRAM exhaustion & blank tabs completely.
    ::unsetenv("WEBKIT_DISABLE_DMABUF_RENDERER");
    ::setenv("WEBKIT_DMABUF_RENDERER_FORCE_SHM", "1", 0);
    ::setenv("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 0);
    try {
        adenix::BrowserApp app(argc, argv);
        return app.Run();
    } catch (const std::exception& ex) {
        std::cerr << "[AdenixBrowser] Fatal error: " << ex.what() << std::endl;
        return 1;
    } catch (...) {
        std::cerr << "[AdenixBrowser] Unknown fatal error." << std::endl;
        return 1;
    }
}
#endif
