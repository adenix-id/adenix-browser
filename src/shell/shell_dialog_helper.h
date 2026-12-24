#pragma once

#ifdef _WIN32
#include <windows.h>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace adenix::shell_dialogs {

enum class DialogKind {
  OpenFile = 0,
  SaveFile = 1,
  PickFolder = 2,
};

struct FileFilter {
  std::wstring name;
  std::wstring spec;
};

struct FileDialogOptions {
  HWND owner = nullptr;
  std::wstring title;
  std::wstring initialDir;
  std::wstring defaultFileName;
  std::wstring defaultExt;
  std::vector<FileFilter> filters;
  bool allowSubprocessIsolation = true;
};

struct DialogRequest {
  DialogKind kind = DialogKind::OpenFile;
  bool legacyMode = false;
  RECT ownerRect{0, 0, 0, 0};
  std::wstring title;
  std::wstring initialDir;
  std::wstring defaultFileName;
  std::wstring defaultExt;
  std::vector<FileFilter> filters;
};

// Opens a file picker dialog isolated in a short-lived helper subprocess when possible,
// so corrupt third-party Explorer shell extensions/previewers cannot terminate the browser.
std::wstring PickOpenFile(const FileDialogOptions &opts);
std::wstring PickSaveFile(const FileDialogOptions &opts);
std::wstring PickFolder(HWND owner, const std::wstring &title,
                        const std::wstring &initialFolder = L"");

// Reveals a file (selecting it) or opens a folder via an out-of-process explorer.exe launch,
// falling back safely to the directory without running shell extensions inside the UI process.
bool OpenPathInExplorerSelect(const std::filesystem::path &targetPath,
                              const std::filesystem::path &fallbackDir = {});

// Executes a shell open verb off the browser UI thread with SEE_MASK_FLAG_NO_UI & OLE init.
bool OpenWithShellSafe(const std::filesystem::path &targetPath,
                       const std::wstring &operation = L"open");

// Subprocess worker entrypoint triggered by "--internal-shell-dialog" in wWinMain.
bool IsInternalDialogHelperCmdLine(const wchar_t *cmdLine);
int RunInternalDialogHelperMain(const wchar_t *cmdLine);

// Unit-testable helpers for serialization, path quoting, filter building, and validation.
std::string SerializeDialogRequest(const DialogRequest &req);
bool ParseDialogRequest(const std::string &payload, DialogRequest *outReq);
std::string SerializeDialogResponse(bool cancelled, const std::wstring &selectedPath);
bool ParseDialogResponse(const std::string &payload, bool *outCancelled,
                         std::wstring *outSelectedPath);
std::wstring BuildExplorerSelectCommandLine(const std::wstring &explorerExePath,
                                            const std::filesystem::path &targetPath,
                                            bool selectItem);
std::vector<wchar_t> BuildOpenFileNameFilterBuffer(const std::vector<FileFilter> &filters);

// Modal dialog depth guard queryable by MainWindow::WndProc to avoid tearing down
// a window while a nested modal dialog frame is active on the UI thread.
inline constexpr UINT kMsgFlushModalDeferred = WM_APP + 108;
int GetActiveModalDialogDepth();
void RegisterModalDialogObserver(HWND owner, bool entering);

// Executes a dialog request directly in-process (used by the isolated subprocess or tests/fallback).
bool RunDialogInProcess(const DialogRequest &req, HWND owner, std::wstring *outPath);

} // namespace adenix::shell_dialogs
#endif // _WIN32
