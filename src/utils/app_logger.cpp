#include "app_logger.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <dbghelp.h>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace adenix {

namespace {

std::mutex g_logMutex;
std::filesystem::path g_logsDir;
std::filesystem::path g_mainLogPath;
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_handlersInstalled{false};
std::atomic<bool> g_crashGuard{false};

constexpr DWORDLONG kMaxLogBytes = 2ULL * 1024ULL * 1024ULL; // 2 MB rotation cap

std::wstring ResolveDefaultLogsDir() {
    PWSTR localAppData = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        dir = std::filesystem::path(localAppData) / L"Adenix" / L"AdenixBrowser" / L"Logs";
        CoTaskMemFree(localAppData);
    } else {
        wchar_t tempBuf[MAX_PATH] = {0};
        DWORD n = GetTempPathW(MAX_PATH, tempBuf);
        if (n > 0 && n < MAX_PATH) {
            dir = std::filesystem::path(tempBuf) / L"AdenixBrowser_Logs";
        } else {
            dir = L"Logs";
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.wstring();
}

std::string WideToUtf8Safe(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring SanitizeSingleLine(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch == L'\r' || ch == L'\n') ch = L' ';
    }
    return s;
}

void AppendRawLineToFile(const wchar_t* path, const char* data, size_t len) {
    if (!path || !data || len == 0) return;
    HANDLE hFile = CreateFileW(
        path,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER fileSize{};
    if (GetFileSizeEx(hFile, &fileSize) && static_cast<DWORDLONG>(fileSize.QuadPart) > kMaxLogBytes) {
        CloseHandle(hFile);
        std::wstring prevPath = std::wstring(path) + L".prev";
        MoveFileExW(path, prevPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        hFile = CreateFileW(
            path,
            FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return;
    }

    DWORD written = 0;
    WriteFile(hFile, data, static_cast<DWORD>(len), &written, nullptr);
    CloseHandle(hFile);
}

void WriteLogEntry(const wchar_t* level, const std::wstring& category, const std::wstring& message) {
    if (!g_initialized.load()) {
        AppLogger::Initialize();
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    DWORD pid = GetCurrentProcessId();
    DWORD tid = GetCurrentThreadId();

    std::wstring cleanCat = SanitizeSingleLine(category);
    std::wstring cleanMsg = SanitizeSingleLine(message);
    if (cleanMsg.size() > 4096) {
        cleanMsg.resize(4096);
        cleanMsg += L"...";
    }

    wchar_t header[160] = {0};
    swprintf_s(
        header,
        L"[%04u-%02u-%02u %02u:%02u:%02u.%03u][%ls][pid=%lu tid=%lu][%ls] ",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        level ? level : L"INFO",
        static_cast<unsigned long>(pid),
        static_cast<unsigned long>(tid),
        cleanCat.empty() ? L"Core" : cleanCat.c_str());

    std::wstring fullWide = std::wstring(header) + cleanMsg + L"\r\n";
#ifdef _DEBUG
    OutputDebugStringW((L"[Adenix] " + cleanMsg + L"\n").c_str());
#endif
    std::string utf8 = WideToUtf8Safe(fullWide);
    if (utf8.empty()) return;

    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_mainLogPath.empty()) {
        AppendRawLineToFile(g_mainLogPath.c_str(), utf8.data(), utf8.size());
    }
}

const char* ExceptionCodeName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "EXCEPTION_ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_BREAKPOINT: return "EXCEPTION_BREAKPOINT";
        case EXCEPTION_DATATYPE_MISALIGNMENT: return "EXCEPTION_DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "EXCEPTION_ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR: return "EXCEPTION_IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
        case EXCEPTION_PRIV_INSTRUCTION: return "EXCEPTION_PRIV_INSTRUCTION";
        case EXCEPTION_STACK_OVERFLOW: return "EXCEPTION_STACK_OVERFLOW";
        case 0x40000015: return "STATUS_FATAL_APP_EXIT";
        case 0xE06D7363: return "CPP_UNHANDLED_EXCEPTION";
        default: return "UNKNOWN_EXCEPTION";
    }
}

void WriteStackTraceToHandle(HANDLE hFile, PCONTEXT optCtx) {
    void* frames[32] = {0};
    USHORT frameCount = 0;

    if (optCtx) {
        SymInitializeW(GetCurrentProcess(), nullptr, TRUE);
        CONTEXT ctxCopy = *optCtx;
        STACKFRAME64 sf{};
#if defined(_M_AMD64)
        DWORD mach = IMAGE_FILE_MACHINE_AMD64;
        sf.AddrPC.Offset = ctxCopy.Rip;
        sf.AddrFrame.Offset = ctxCopy.Rbp;
        sf.AddrStack.Offset = ctxCopy.Rsp;
#elif defined(_M_ARM64)
        DWORD mach = IMAGE_FILE_MACHINE_ARM64;
        sf.AddrPC.Offset = ctxCopy.Pc;
        sf.AddrFrame.Offset = ctxCopy.Fp;
        sf.AddrStack.Offset = ctxCopy.Sp;
#else
        DWORD mach = IMAGE_FILE_MACHINE_I386;
        sf.AddrPC.Offset = ctxCopy.Eip;
        sf.AddrFrame.Offset = ctxCopy.Ebp;
        sf.AddrStack.Offset = ctxCopy.Esp;
#endif
        sf.AddrPC.Mode = AddrModeFlat;
        sf.AddrFrame.Mode = AddrModeFlat;
        sf.AddrStack.Mode = AddrModeFlat;

        for (int i = 0; i < 32; ++i) {
            if (!StackWalk64(mach, GetCurrentProcess(), GetCurrentThread(), &sf, &ctxCopy,
                             nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
                sf.AddrPC.Offset == 0) {
                break;
            }
            DWORD64 pc = sf.AddrPC.Offset;
            HMODULE hMod = nullptr;
            char modName[MAX_PATH] = "unknown";
            DWORD64 base = 0;
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(pc)), &hMod) && hMod) {
                base = reinterpret_cast<DWORD64>(hMod);
                GetModuleFileNameA(hMod, modName, MAX_PATH);
                const char* slash = strrchr(modName, '\\');
                if (slash) memmove(modName, slash + 1, strlen(slash + 1) + 1);
            }
            char symBuf[sizeof(SYMBOL_INFO) + 256] = {0};
            PSYMBOL_INFO pSym = reinterpret_cast<PSYMBOL_INFO>(symBuf);
            pSym->SizeOfStruct = sizeof(SYMBOL_INFO);
            pSym->MaxNameLen = 255;
            DWORD64 disp = 0;
            const char* symName = SymFromAddr(GetCurrentProcess(), pc, &disp, pSym)
                ? pSym->Name : "?";
            char line[512] = {0};
            int ln = sprintf_s(line, "  #%02d 0x%llX (%s+0x%llX) %s+0x%llX\r\n",
                               i, static_cast<unsigned long long>(pc),
                               modName, static_cast<unsigned long long>(pc - base),
                               symName, static_cast<unsigned long long>(disp));
            if (ln > 0) {
                DWORD w = 0;
                WriteFile(hFile, line, static_cast<DWORD>(ln), &w, nullptr);
            }
        }
        return;
    }

    frameCount = CaptureStackBackTrace(1, 32, frames, nullptr);
    for (USHORT i = 0; i < frameCount; ++i) {
        uintptr_t pc = reinterpret_cast<uintptr_t>(frames[i]);
        HMODULE hMod = nullptr;
        char modName[MAX_PATH] = "unknown";
        uintptr_t base = 0;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(pc), &hMod) && hMod) {
            base = reinterpret_cast<uintptr_t>(hMod);
            GetModuleFileNameA(hMod, modName, MAX_PATH);
            const char* slash = strrchr(modName, '\\');
            if (slash) memmove(modName, slash + 1, strlen(slash + 1) + 1);
        }
        char line[320] = {0};
        int ln = sprintf_s(line, "  #%02u 0x%llX (%s+0x%llX)\r\n",
                           static_cast<unsigned>(i),
                           static_cast<unsigned long long>(pc),
                           modName,
                           static_cast<unsigned long long>(pc - base));
        if (ln > 0) {
            DWORD w = 0;
            WriteFile(hFile, line, static_cast<DWORD>(ln), &w, nullptr);
        }
    }
}

void WriteCrashReportAndDump(const char* kind,
                             DWORD exceptionCode,
                             uintptr_t exceptionAddr,
                             const char* extraDetail,
                             EXCEPTION_POINTERS* pExceptionPointers) {
    if (g_crashGuard.exchange(true)) {
        return;
    }

    SYSTEMTIME st{};
    GetSystemTime(&st);
    DWORD pid = GetCurrentProcessId();
    DWORD tid = GetCurrentThreadId();

    wchar_t baseDir[MAX_PATH] = {0};
    if (!g_logsDir.empty() && g_logsDir.wstring().size() < MAX_PATH - 64) {
        wcscpy_s(baseDir, g_logsDir.c_str());
    } else {
        PWSTR localApp = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
            swprintf_s(baseDir, L"%s\\Adenix\\AdenixBrowser\\Logs", localApp);
            CoTaskMemFree(localApp);
            CreateDirectoryW(baseDir, nullptr);
        } else {
            GetTempPathW(MAX_PATH, baseDir);
        }
    }

    wchar_t crashLogPath[MAX_PATH] = {0};
    swprintf_s(crashLogPath, L"%s\\crash_%04u%02u%02u_%02u%02u%02u_pid%lu.log",
               baseDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               static_cast<unsigned long>(pid));

    char summary[768] = {0};
    int sn = sprintf_s(
        summary,
        "=== ADENIX BROWSER CRASH REPORT ===\r\n"
        "TimestampUtc: %04u-%02u-%02uT%02u:%02u:%02uZ\r\n"
        "Kind: %s\r\n"
        "PID: %lu, TID: %lu\r\n"
        "ExceptionCode: 0x%08lX (%s)\r\n"
        "ExceptionAddress: 0x%llX\r\n"
        "Detail: %s\r\n"
        "StackBacktrace:\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        kind ? kind : "CRASH",
        static_cast<unsigned long>(pid),
        static_cast<unsigned long>(tid),
        static_cast<unsigned long>(exceptionCode),
        ExceptionCodeName(exceptionCode),
        static_cast<unsigned long long>(exceptionAddr),
        (extraDetail && extraDetail[0]) ? extraDetail : "(none)");

    HANDLE hCrash = CreateFileW(crashLogPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                                OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hCrash != INVALID_HANDLE_VALUE) {
        if (sn > 0) {
            DWORD w = 0;
            WriteFile(hCrash, summary, static_cast<DWORD>(sn), &w, nullptr);
        }
        WriteStackTraceToHandle(hCrash, pExceptionPointers ? pExceptionPointers->ContextRecord : nullptr);
        CloseHandle(hCrash);
    }

    // Mirror short entry into main adenix.log as well
    if (!g_mainLogPath.empty()) {
        char shortLine[512] = {0};
        int sl = sprintf_s(
            shortLine,
            "[%04u-%02u-%02uT%02u:%02u:%02uZ][FATAL][pid=%lu tid=%lu] %s code=0x%08lX addr=0x%llX detail=%s (report=%ls)\r\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            static_cast<unsigned long>(pid),
            static_cast<unsigned long>(tid),
            kind ? kind : "CRASH",
            static_cast<unsigned long>(exceptionCode),
            static_cast<unsigned long long>(exceptionAddr),
            (extraDetail && extraDetail[0]) ? extraDetail : "(none)",
            crashLogPath);
        if (sl > 0) {
            AppendRawLineToFile(g_mainLogPath.c_str(), shortLine, static_cast<size_t>(sl));
        }
    }

    // Also mirror emergency log in %TEMP%
    wchar_t tempPath[MAX_PATH] = {0};
    DWORD tlen = GetTempPathW(MAX_PATH, tempPath);
    if (tlen > 0 && tlen < MAX_PATH - 48) {
        wchar_t tempCrash[MAX_PATH] = {0};
        swprintf_s(tempCrash, L"%sAdenix_Crash_%lu.log", tempPath, static_cast<unsigned long>(pid));
        if (sn > 0) {
            AppendRawLineToFile(tempCrash, summary, static_cast<size_t>(sn));
        }
    }

    // Write MiniDump (.dmp) directly via dbghelp
    if (pExceptionPointers) {
        wchar_t dmpPath[MAX_PATH] = {0};
        swprintf_s(dmpPath, L"%s\\crash_%04u%02u%02u_%02u%02u%02u_pid%lu.dmp",
                   baseDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                   static_cast<unsigned long>(pid));
        HANDLE hDmp = CreateFileW(dmpPath, GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hDmp != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei{};
            mei.ThreadId = tid;
            mei.ExceptionPointers = pExceptionPointers;
            mei.ClientPointers = FALSE;
            MiniDumpWriteDump(GetCurrentProcess(), pid, hDmp, MiniDumpNormal, &mei, nullptr, nullptr);
            CloseHandle(hDmp);
        }
    }
}

LONG WINAPI AdenixUnhandledExceptionFilter(EXCEPTION_POINTERS* pExceptionPointers) {
    DWORD code = (pExceptionPointers && pExceptionPointers->ExceptionRecord)
        ? pExceptionPointers->ExceptionRecord->ExceptionCode : 0;
    uintptr_t addr = (pExceptionPointers && pExceptionPointers->ExceptionRecord)
        ? reinterpret_cast<uintptr_t>(pExceptionPointers->ExceptionRecord->ExceptionAddress) : 0;
    WriteCrashReportAndDump("SEH_UNHANDLED_EXCEPTION", code, addr, "Unhandled Win32 Structured Exception", pExceptionPointers);
    return EXCEPTION_EXECUTE_HANDLER;
}

void AdenixTerminateHandler() {
    char detail[384] = "std::terminate invoked (no active C++ exception)";
    try {
        std::exception_ptr eptr = std::current_exception();
        if (eptr) {
            std::rethrow_exception(eptr);
        }
    } catch (const std::exception& ex) {
        sprintf_s(detail, "Uncaught std::exception: %.320s", ex.what() ? ex.what() : "(empty)");
    } catch (...) {
        sprintf_s(detail, "Uncaught unknown C++ exception (...)");
    }
    WriteCrashReportAndDump("CPP_TERMINATE", 0xE06D7363, 0, detail, nullptr);
    std::_Exit(3);
}

void AdenixPurecallHandler() {
    WriteCrashReportAndDump("CRT_PURECALL", 0xC0000005, 0, "Pure virtual function call (_purecall)", nullptr);
    std::_Exit(4);
}

void AdenixInvalidParameterHandler(const wchar_t* expr,
                                   const wchar_t* func,
                                   const wchar_t* file,
                                   unsigned int line,
                                   uintptr_t /*reserved*/) {
    char detail[512] = {0};
    sprintf_s(detail, "CRT invalid parameter: expr=%ls func=%ls file=%ls line=%u",
              expr ? expr : L"?", func ? func : L"?", file ? file : L"?", line);
    WriteCrashReportAndDump("CRT_INVALID_PARAMETER", 0xC000000D, 0, detail, nullptr);
    std::_Exit(5);
}

void AdenixSignalHandler(int sig) {
    WriteCrashReportAndDump(sig == SIGABRT ? "SIGNAL_SIGABRT" : "SIGNAL_FATAL",
                            static_cast<DWORD>(sig), 0,
                            sig == SIGABRT ? "POSIX/CRT SIGABRT abort()" : "POSIX/CRT fatal signal",
                            nullptr);
    std::_Exit(6);
}

} // namespace

void AppLogger::Initialize(const std::filesystem::path& logsDirOverride) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!logsDirOverride.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(logsDirOverride, ec);
        g_logsDir = logsDirOverride;
        g_mainLogPath = g_logsDir / L"adenix.log";
        g_initialized.store(true);
        return;
    }
    if (g_initialized.load()) return;

    g_logsDir = ResolveDefaultLogsDir();
    g_mainLogPath = g_logsDir / L"adenix.log";
    g_initialized.store(true);
}

void AppLogger::InstallFatalHandlers() {
    if (!g_initialized.load()) {
        Initialize();
    }
    // Guarantee 64 KB stack reserve for exception handling even on this thread, and suppress
    // OS critical/file hard-error boxes that can abort drive/folder lookups.
    ULONG stackGuarantee = 65536;
    SetThreadStackGuarantee(&stackGuarantee);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    if (g_handlersInstalled.exchange(true)) return;

    SetUnhandledExceptionFilter(AdenixUnhandledExceptionFilter);
    std::set_terminate(AdenixTerminateHandler);
    _set_purecall_handler(AdenixPurecallHandler);
    _set_invalid_parameter_handler(AdenixInvalidParameterHandler);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, AdenixSignalHandler);
    std::signal(SIGSEGV, AdenixSignalHandler);
}

void AppLogger::LogInfo(const std::wstring& category, const std::wstring& message) {
    WriteLogEntry(L"INFO", category, message);
}

void AppLogger::LogWarning(const std::wstring& category, const std::wstring& message) {
    WriteLogEntry(L"WARN", category, message);
}

void AppLogger::LogError(const std::wstring& category, const std::wstring& message) {
    WriteLogEntry(L"ERROR", category, message);
}

std::filesystem::path AppLogger::GetLogsDirectory() {
    if (!g_initialized.load()) {
        Initialize();
    }
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_logsDir;
}

std::filesystem::path AppLogger::GetMainLogPath() {
    if (!g_initialized.load()) {
        Initialize();
    }
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_mainLogPath;
}

} // namespace adenix
#else
#include <atomic>
#include <chrono>
#include <csignal>
#include <signal.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <execinfo.h>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include "platform_utils.h"

namespace adenix {

namespace {

std::mutex g_logMutex;
std::filesystem::path g_logsDir;
std::filesystem::path g_mainLogPath;
char g_crashLogPathUtf8[1024] = {0};
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_handlersInstalled{false};
std::atomic<bool> g_crashGuard{false};

constexpr uint64_t kMaxLogBytes = 2ULL * 1024ULL * 1024ULL; // 2 MB rotation cap

std::filesystem::path ResolveDefaultLogsDir() {
    std::filesystem::path dir = platform::GetUserDataRootDir() / "Logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string SanitizeSingleLineUtf8(std::string s) {
    for (char& ch : s) {
        if (ch == '\r' || ch == '\n') ch = ' ';
    }
    return s;
}

void AppendRawBytesToFile(const std::filesystem::path& path, const char* data, size_t len) {
    if (path.empty() || !data || len == 0) return;
    std::string pStr = path.string();
    struct stat st{};
    if (stat(pStr.c_str(), &st) == 0 && static_cast<uint64_t>(st.st_size) > kMaxLogBytes) {
        std::string prev = pStr + ".prev";
        rename(pStr.c_str(), prev.c_str());
    }
    int fd = open(pStr.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) break;
        off += static_cast<size_t>(w);
    }
    close(fd);
}

void WriteLogEntry(const char* level, const std::wstring& category, const std::wstring& message) {
    if (!g_initialized.load()) {
        AppLogger::Initialize();
    }

    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmNow{};
    localtime_r(&tt, &tmNow);

    std::string cleanCat = SanitizeSingleLineUtf8(platform::WideToUtf8(category));
    std::string cleanMsg = SanitizeSingleLineUtf8(platform::WideToUtf8(message));
    if (cleanMsg.size() > 4096) {
        cleanMsg.resize(4096);
        cleanMsg += "...";
    }

    char header[256] = {0};
    std::snprintf(
        header, sizeof(header),
        "[%04d-%02d-%02d %02d:%02d:%02d.%03lld][%s][pid=%ld][%s] ",
        tmNow.tm_year + 1900, tmNow.tm_mon + 1, tmNow.tm_mday,
        tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec,
        static_cast<long long>(ms.count()),
        level ? level : "INFO",
        static_cast<long>(getpid()),
        cleanCat.c_str());

    std::string line = std::string(header) + cleanMsg + "\n";

    std::lock_guard<std::mutex> lock(g_logMutex);
    AppendRawBytesToFile(g_mainLogPath, line.data(), line.size());
}

void AdenixPosixCrashHandler(int sig) {
    if (!g_crashGuard.exchange(true) && g_crashLogPathUtf8[0] != '\0') {
        int fd = open(g_crashLogPathUtf8, O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (fd >= 0) {
            const char* hdr = "\n=== ADENIX FATAL SIGNAL HANDLER ===\n";
            ssize_t r1 = write(fd, hdr, std::strlen(hdr));
            (void)r1;
            char sigLine[64] = {0};
            int n = std::snprintf(sigLine, sizeof(sigLine), "Signal: %d (pid=%ld)\n", sig, static_cast<long>(getpid()));
            if (n > 0) {
                ssize_t r2 = write(fd, sigLine, static_cast<size_t>(n));
                (void)r2;
            }
            void* frames[48];
            int count = backtrace(frames, 48);
            if (count > 0) {
                backtrace_symbols_fd(frames, count, fd);
            }
            close(fd);
        }
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void AdenixTerminateHandler() {
    AppLogger::LogError(L"FATAL", L"std::terminate() invoked cleanly");
    std::abort();
}

} // namespace

void AppLogger::Initialize(const std::filesystem::path& logsDirOverride) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!logsDirOverride.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(logsDirOverride, ec);
        g_logsDir = logsDirOverride;
        g_mainLogPath = g_logsDir / "adenix.log";
        std::string pStr = g_mainLogPath.string();
        std::snprintf(g_crashLogPathUtf8, sizeof(g_crashLogPathUtf8), "%s", pStr.c_str());
        g_initialized.store(true);
        return;
    }
    if (g_initialized.load()) return;

    g_logsDir = ResolveDefaultLogsDir();
    g_mainLogPath = g_logsDir / "adenix.log";
    std::string pStr = g_mainLogPath.string();
    std::snprintf(g_crashLogPathUtf8, sizeof(g_crashLogPathUtf8), "%s", pStr.c_str());
    g_initialized.store(true);
}

void AppLogger::InstallFatalHandlers() {
    if (!g_initialized.load()) {
        Initialize();
    }
    if (g_handlersInstalled.exchange(true)) return;

    std::set_terminate(AdenixTerminateHandler);
    struct sigaction sa{};
    sa.sa_handler = AdenixPosixCrashHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGABRT, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
    sigaction(SIGFPE, &sa, nullptr);
    sigaction(SIGILL, &sa, nullptr);
}

void AppLogger::LogInfo(const std::wstring& category, const std::wstring& message) {
    WriteLogEntry("INFO", category, message);
}

void AppLogger::LogWarning(const std::wstring& category, const std::wstring& message) {
    WriteLogEntry("WARN", category, message);
}

void AppLogger::LogError(const std::wstring& category, const std::wstring& message) {
    WriteLogEntry("ERROR", category, message);
}

std::filesystem::path AppLogger::GetLogsDirectory() {
    if (!g_initialized.load()) Initialize();
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_logsDir;
}

std::filesystem::path AppLogger::GetMainLogPath() {
    if (!g_initialized.load()) Initialize();
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_mainLogPath;
}

} // namespace adenix
#endif
