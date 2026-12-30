#ifdef _WIN32
#include "shell_dialog_helper.h"
#include "../utils/app_logger.h"

#include <commdlg.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace adenix::shell_dialogs {

namespace {

std::atomic<int> g_modalDialogDepth{0};

struct ScopedHandle {
  HANDLE h = nullptr;
  ~ScopedHandle() { Reset(); }
  void Reset(HANDLE next = nullptr) {
    if (h && h != INVALID_HANDLE_VALUE) {
      CloseHandle(h);
    }
    h = next;
  }
  bool Valid() const { return h != nullptr && h != INVALID_HANDLE_VALUE; }
};

struct ScopedOleInit {
  HRESULT hr = E_FAIL;
  ScopedOleInit() { hr = OleInitialize(nullptr); }
  ~ScopedOleInit() {
    if (hr == S_OK || hr == S_FALSE) {
      OleUninitialize();
    }
  }
};

struct ScopedModalOwnerGuard {
  HWND owner = nullptr;
  bool reenableOnExit = false;

  explicit ScopedModalOwnerGuard(HWND target) : owner(target) {
    g_modalDialogDepth.fetch_add(1, std::memory_order_acq_rel);
    if (owner && IsWindow(owner) && IsWindowEnabled(owner)) {
      EnableWindow(owner, FALSE);
      reenableOnExit = true;
    }
  }

  ~ScopedModalOwnerGuard() {
    if (owner && IsWindow(owner) && reenableOnExit) {
      EnableWindow(owner, TRUE);
      if (IsWindowVisible(owner) && !IsIconic(owner)) {
        SetForegroundWindow(owner);
      }
    }
    int remaining = g_modalDialogDepth.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remaining <= 0) {
      g_modalDialogDepth.store(0, std::memory_order_release);
      if (owner && IsWindow(owner)) {
        PostMessageW(owner, kMsgFlushModalDeferred, 0, 0);
      }
    }
  }
};

std::string WideToUtf8(const std::wstring &w) {
  if (w.empty()) return {};
  int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                                   nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return {};
  std::string out(static_cast<size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring Utf8ToWide(const std::string &s) {
  if (s.empty()) return {};
  int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                                   nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                      out.data(), needed);
  return out;
}

std::string HexEncodeUtf8(const std::wstring &w) {
  std::string utf8 = WideToUtf8(w);
  static const char kHex[] = "0123456789ABCDEF";
  std::string hex;
  hex.reserve(utf8.size() * 2);
  for (unsigned char c : utf8) {
    hex.push_back(kHex[(c >> 4) & 0x0F]);
    hex.push_back(kHex[c & 0x0F]);
  }
  return hex;
}

bool HexDecodeUtf8(const std::string &hex, std::wstring *outWide) {
  if (!outWide) return false;
  if ((hex.size() % 2) != 0) return false;
  std::string utf8;
  utf8.reserve(hex.size() / 2);
  auto hexVal = [](char ch) -> int {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = hexVal(hex[i]);
    int lo = hexVal(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    utf8.push_back(static_cast<char>((hi << 4) | lo));
  }
  *outWide = Utf8ToWide(utf8);
  return true;
}

std::filesystem::path ResolveHelperExecutablePath() {
  std::vector<wchar_t> buf(32768, L'\0');
  DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
  if (len == 0 || len >= buf.size()) return {};
  std::filesystem::path selfPath(std::wstring(buf.data(), len));
  std::wstring fileLower = selfPath.filename().wstring();
  std::transform(fileLower.begin(), fileLower.end(), fileLower.begin(), ::towlower);
  if (fileLower == L"adenixbrowser.exe") {
    return selfPath;
  }
  std::filesystem::path sibling = selfPath.parent_path() / L"AdenixBrowser.exe";
  std::error_code ec;
  if (std::filesystem::exists(sibling, ec) && !ec &&
      !std::filesystem::is_directory(sibling, ec)) {
    return sibling;
  }
  return {};
}

bool DirectoryExistsSafe(const std::wstring &dir) {
  if (dir.empty()) return false;
  std::error_code ec;
  return std::filesystem::exists(std::filesystem::path(dir), ec) && !ec &&
         std::filesystem::is_directory(std::filesystem::path(dir), ec);
}

std::wstring GetExistingDirOrEmpty(const std::wstring &dir) {
  return DirectoryExistsSafe(dir) ? dir : L"";
}

bool RunCommonItemDialogInProcess(const DialogRequest &req, HWND owner,
                                  std::wstring *outPath) {
  if (!outPath) return false;
  outPath->clear();

  HRESULT hr = S_OK;
  if (req.kind == DialogKind::SaveFile) {
    ComPtr<IFileSaveDialog> dlg;
    hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) return false;

    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
      dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR |
                      FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
    }
    if (!req.title.empty()) dlg->SetTitle(req.title.c_str());
    if (!req.defaultFileName.empty()) dlg->SetFileName(req.defaultFileName.c_str());
    if (!req.defaultExt.empty()) dlg->SetDefaultExtension(req.defaultExt.c_str());

    if (!req.filters.empty()) {
      std::vector<COMDLG_FILTERSPEC> specs;
      specs.reserve(req.filters.size());
      for (const auto &f : req.filters) {
        specs.push_back({f.name.c_str(), f.spec.c_str()});
      }
      dlg->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
      dlg->SetFileTypeIndex(1);
    }

    std::wstring validDir = GetExistingDirOrEmpty(req.initialDir);
    if (!validDir.empty()) {
      ComPtr<IShellItem> folderItem;
      if (SUCCEEDED(SHCreateItemFromParsingName(validDir.c_str(), nullptr,
                                               IID_PPV_ARGS(&folderItem))) &&
          folderItem) {
        dlg->SetFolder(folderItem.Get());
      }
    }

    hr = dlg->Show(owner);
    if (SUCCEEDED(hr)) {
      ComPtr<IShellItem> item;
      if (SUCCEEDED(dlg->GetResult(&item)) && item) {
        PWSTR pszPath = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
          *outPath = pszPath;
          CoTaskMemFree(pszPath);
        }
      }
      return true;
    }
    return (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED));
  }

  ComPtr<IFileOpenDialog> dlg;
  hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&dlg));
  if (FAILED(hr) || !dlg) return false;

  DWORD opts = 0;
  if (SUCCEEDED(dlg->GetOptions(&opts))) {
    DWORD flags = opts | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT;
    if (req.kind == DialogKind::PickFolder) {
      flags |= FOS_PICKFOLDERS | FOS_PATHMUSTEXIST;
    } else {
      flags |= FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST;
    }
    dlg->SetOptions(flags);
  }
  if (!req.title.empty()) dlg->SetTitle(req.title.c_str());

  if (req.kind != DialogKind::PickFolder) {
    if (!req.defaultFileName.empty()) dlg->SetFileName(req.defaultFileName.c_str());
    if (!req.defaultExt.empty()) dlg->SetDefaultExtension(req.defaultExt.c_str());
    if (!req.filters.empty()) {
      std::vector<COMDLG_FILTERSPEC> specs;
      specs.reserve(req.filters.size());
      for (const auto &f : req.filters) {
        specs.push_back({f.name.c_str(), f.spec.c_str()});
      }
      dlg->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
      dlg->SetFileTypeIndex(1);
    }
  }

  std::wstring validDir = GetExistingDirOrEmpty(req.initialDir);
  if (!validDir.empty()) {
    ComPtr<IShellItem> folderItem;
    if (SUCCEEDED(SHCreateItemFromParsingName(validDir.c_str(), nullptr,
                                             IID_PPV_ARGS(&folderItem))) &&
        folderItem) {
      dlg->SetFolder(folderItem.Get());
    }
  }

  hr = dlg->Show(owner);
  if (SUCCEEDED(hr)) {
    ComPtr<IShellItem> item;
    if (SUCCEEDED(dlg->GetResult(&item)) && item) {
      PWSTR pszPath = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
        *outPath = pszPath;
        CoTaskMemFree(pszPath);
      }
    }
    return true;
  }
  return (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED));
}

bool RunLegacyDialogInProcess(const DialogRequest &req, HWND owner,
                              std::wstring *outPath) {
  if (!outPath) return false;
  outPath->clear();

  if (req.kind == DialogKind::PickFolder) {
    std::wstring validDir = GetExistingDirOrEmpty(req.initialDir);
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = req.title.empty() ? L"Select Folder" : req.title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    bi.lpfn = [](HWND hwnd, UINT uMsg, LPARAM, LPARAM lpData) -> int {
      if (uMsg == BFFM_INITIALIZED && lpData != 0) {
        const auto *initDir = reinterpret_cast<const wchar_t *>(lpData);
        if (initDir && *initDir) {
          SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE,
                       reinterpret_cast<LPARAM>(initDir));
        }
      }
      return 0;
    };
    bi.lParam = validDir.empty() ? 0 : reinterpret_cast<LPARAM>(validDir.c_str());
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
      std::vector<wchar_t> pathBuf(32768, L'\0');
      if (SHGetPathFromIDListW(pidl, pathBuf.data())) {
        *outPath = pathBuf.data();
      }
      CoTaskMemFree(pidl);
    }
    return true;
  }

  std::vector<wchar_t> fileBuf(32768, L'\0');
  if (!req.defaultFileName.empty() && req.defaultFileName.size() + 1 < fileBuf.size()) {
    std::copy(req.defaultFileName.begin(), req.defaultFileName.end(), fileBuf.begin());
  }

  std::vector<wchar_t> filterBuf = BuildOpenFileNameFilterBuffer(req.filters);
  std::wstring validDir = GetExistingDirOrEmpty(req.initialDir);

  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = owner;
  ofn.lpstrFile = fileBuf.data();
  ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
  if (!filterBuf.empty()) {
    ofn.lpstrFilter = filterBuf.data();
    ofn.nFilterIndex = 1;
  }
  if (!req.title.empty()) ofn.lpstrTitle = req.title.c_str();
  if (!validDir.empty()) ofn.lpstrInitialDir = validDir.c_str();
  if (!req.defaultExt.empty()) ofn.lpstrDefExt = req.defaultExt.c_str();

  if (req.kind == DialogKind::SaveFile) {
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                OFN_DONTADDTORECENT | OFN_ENABLESIZING;
    if (GetSaveFileNameW(&ofn) == TRUE) {
      *outPath = fileBuf.data();
      return true;
    }
  } else {
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                OFN_DONTADDTORECENT | OFN_ENABLESIZING;
    if (GetOpenFileNameW(&ofn) == TRUE) {
      *outPath = fileBuf.data();
      return true;
    }
  }

  DWORD err = CommDlgExtendedError();
  if (err != 0) {
    AppLogger::LogWarning(L"ShellDialog",
                          L"GetOpen/SaveFileNameW returned error=" + std::to_wstring(err));
    return false;
  }
  return true; // User cancelled cleanly
}

std::atomic<uint64_t> g_dialogIpcSeq{1};

std::filesystem::path ResolveDialogIpcDir() {
  PWSTR localAppData = nullptr;
  std::filesystem::path dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) &&
      localAppData) {
    dir = std::filesystem::path(localAppData) / L"Adenix" / L"AdenixBrowser" / L"Temp";
    CoTaskMemFree(localAppData);
  } else {
    wchar_t tmp[MAX_PATH] = {0};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    dir = (n > 0 && n < MAX_PATH) ? (std::filesystem::path(tmp) / L"AdenixDialogTmp")
                                  : std::filesystem::path(L"Temp");
  }
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

bool IsSafeDialogToken(const std::wstring &id) {
  if (id.empty() || id.size() > 64) return false;
  for (wchar_t ch : id) {
    bool ok = (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') ||
              (ch >= L'A' && ch <= L'Z') || ch == L'_';
    if (!ok) return false;
  }
  return true;
}

std::wstring ExtractDialogTokenFromCmdLine(const wchar_t *cmdLine) {
  if (!cmdLine) return {};
  const wchar_t *flag = L"--internal-shell-dialog-id=";
  const wchar_t *pos = wcsstr(cmdLine, flag);
  if (!pos) return {};
  pos += wcslen(flag);
  std::wstring token;
  while (*pos && *pos != L' ' && *pos != L'\t' && *pos != L'\"') {
    token.push_back(*pos++);
  }
  return IsSafeDialogToken(token) ? token : L"";
}

bool LaunchIsolatedDialogOnce(const DialogRequest &req, HWND owner,
                              std::wstring *outPath, DWORD *outExitCode) {
  if (outPath) outPath->clear();
  if (outExitCode) *outExitCode = 0;

  std::filesystem::path helperExe = ResolveHelperExecutablePath();
  if (helperExe.empty()) return false;

  std::filesystem::path ipcDir = ResolveDialogIpcDir();
  uint64_t seq = g_dialogIpcSeq.fetch_add(1, std::memory_order_relaxed);
  std::wstring token = std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(seq);
  std::filesystem::path reqPath = ipcDir / (L"dlg_" + token + L".req");
  std::filesystem::path respPath = ipcDir / (L"dlg_" + token + L".resp");

  struct TempFileCleanup {
    std::filesystem::path p1;
    std::filesystem::path p2;
    ~TempFileCleanup() {
      std::error_code ec;
      if (!p1.empty()) std::filesystem::remove(p1, ec);
      if (!p2.empty()) std::filesystem::remove(p2, ec);
    }
  } tempGuard{reqPath, respPath};

  std::string payload = SerializeDialogRequest(req);
  {
    std::ofstream reqOut(reqPath, std::ios::binary | std::ios::trunc);
    if (!reqOut.is_open()) return false;
    reqOut.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    reqOut.flush();
    if (!reqOut.good()) return false;
  }

  std::wstring cmdLine = L"\"" + helperExe.wstring() + L"\" " +
                         (req.legacyMode ? L"--internal-shell-dialog-legacy "
                                         : L"--internal-shell-dialog ") +
                         L"--internal-shell-dialog-id=" + token;
  std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
  cmdBuf.push_back(L'\0');

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_FORCEOFFFEEDBACK;

  PROCESS_INFORMATION pi{};
  BOOL created = CreateProcessW(
      helperExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
      CREATE_UNICODE_ENVIRONMENT, nullptr, helperExe.parent_path().c_str(),
      &si, &pi);
  if (!created) {
    return false;
  }

  ScopedHandle hProc{pi.hProcess};
  ScopedHandle hThread{pi.hThread};
  AllowSetForegroundWindow(pi.dwProcessId);

  ScopedModalOwnerGuard modalGuard(owner);

  // Pump UI messages smoothly while waiting for the isolated dialog subprocess
  bool sawQuit = false;
  int quitExitCode = 0;
  for (;;) {
    if (sawQuit) {
      DWORD w = WaitForSingleObject(hProc.h, 250);
      if (w == WAIT_OBJECT_0 || w == WAIT_FAILED) break;
      continue;
    }
    HANDLE waitHandles[1] = {hProc.h};
    DWORD waitRes = MsgWaitForMultipleObjects(1, waitHandles, FALSE, 250, QS_ALLINPUT);
    if (waitRes == WAIT_OBJECT_0) {
      break;
    }
    if (waitRes == WAIT_OBJECT_0 + 1) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
          sawQuit = true;
          quitExitCode = static_cast<int>(msg.wParam);
          break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    } else if (waitRes == WAIT_FAILED) {
      break;
    }
  }
  if (sawQuit) {
    PostQuitMessage(quitExitCode);
  }

  DWORD exitCode = 1;
  GetExitCodeProcess(hProc.h, &exitCode);
  if (outExitCode) *outExitCode = exitCode;

  if (exitCode != 0) {
    return false;
  }

  std::ifstream respIn(respPath, std::ios::binary);
  if (!respIn.is_open()) {
    return false;
  }
  std::string response((std::istreambuf_iterator<char>(respIn)),
                       std::istreambuf_iterator<char>());
  if (response.size() > 1024 * 1024) {
    return false;
  }

  bool cancelled = false;
  std::wstring parsedPath;
  if (!ParseDialogResponse(response, &cancelled, &parsedPath)) {
    return false;
  }
  if (!cancelled && outPath) {
    *outPath = std::move(parsedPath);
  }
  return true;
}

std::wstring ExecuteDialogWithIsolation(const FileDialogOptions &opts,
                                        DialogKind kind) {
  DialogRequest req;
  req.kind = kind;
  req.legacyMode = false;
  if (opts.owner && IsWindow(opts.owner)) {
    GetWindowRect(opts.owner, &req.ownerRect);
  }
  req.title = opts.title;
  req.initialDir = opts.initialDir;
  req.defaultFileName = opts.defaultFileName;
  req.defaultExt = opts.defaultExt;
  req.filters = opts.filters;

  std::wstring selectedPath;
  if (opts.allowSubprocessIsolation && !ResolveHelperExecutablePath().empty()) {
    DWORD exitCode = 0;
    if (LaunchIsolatedDialogOnce(req, opts.owner, &selectedPath, &exitCode)) {
      return selectedPath;
    }

    AppLogger::LogWarning(
        L"ShellDialog",
        L"Isolated modern shell dialog exited abnormally (exitCode=" +
            std::to_wstring(exitCode) +
            L"); retrying with legacy isolated dialog mode.");

    req.legacyMode = true;
    exitCode = 0;
    if (LaunchIsolatedDialogOnce(req, opts.owner, &selectedPath, &exitCode)) {
      return selectedPath;
    }

    AppLogger::LogError(
        L"ShellDialog",
        L"Legacy isolated shell dialog also terminated abnormally (exitCode=" +
            std::to_wstring(exitCode) +
            L"); aborting file/folder picker safely without closing browser.");
    return L"";
  }

  ScopedModalOwnerGuard modalGuard(opts.owner);
  ScopedOleInit ole;
  if (!RunDialogInProcess(req, opts.owner, &selectedPath)) {
    req.legacyMode = true;
    RunDialogInProcess(req, opts.owner, &selectedPath);
  }
  return selectedPath;
}

} // namespace

std::wstring PickOpenFile(const FileDialogOptions &opts) {
  return ExecuteDialogWithIsolation(opts, DialogKind::OpenFile);
}

std::wstring PickSaveFile(const FileDialogOptions &opts) {
  return ExecuteDialogWithIsolation(opts, DialogKind::SaveFile);
}

std::wstring PickFolder(HWND owner, const std::wstring &title,
                        const std::wstring &initialFolder) {
  FileDialogOptions opts;
  opts.owner = owner;
  opts.title = title;
  opts.initialDir = initialFolder;
  return ExecuteDialogWithIsolation(opts, DialogKind::PickFolder);
}

std::wstring BuildExplorerSelectCommandLine(const std::wstring &explorerExePath,
                                            const std::filesystem::path &targetPath,
                                            bool selectItem) {
  std::wstring exe = explorerExePath.empty() ? L"C:\\Windows\\explorer.exe" : explorerExePath;
  std::wstring norm = targetPath.lexically_normal().wstring();
  // Strip embedded quotes safely so command-line parsing cannot split arguments
  norm.erase(std::remove(norm.begin(), norm.end(), L'\"'), norm.end());
  if (selectItem) {
    return L"\"" + exe + L"\" /select,\"" + norm + L"\"";
  }
  return L"\"" + exe + L"\" \"" + norm + L"\"";
}

bool OpenPathInExplorerSelect(const std::filesystem::path &targetPath,
                              const std::filesystem::path &fallbackDir) {
  std::error_code ec;
  std::filesystem::path effectiveTarget = targetPath;
  bool hasFile = false;
  bool hasDir = false;

  if (!effectiveTarget.empty()) {
    auto canon = std::filesystem::weakly_canonical(effectiveTarget, ec);
    if (!ec) effectiveTarget = canon;
    if (std::filesystem::exists(effectiveTarget, ec) && !ec) {
      hasDir = std::filesystem::is_directory(effectiveTarget, ec);
      hasFile = !hasDir;
    }
  }

  if (!hasFile && !hasDir && !fallbackDir.empty()) {
    auto canonFallback = std::filesystem::weakly_canonical(fallbackDir, ec);
    effectiveTarget = ec ? fallbackDir : canonFallback;
    if (std::filesystem::exists(effectiveTarget, ec) && !ec) {
      hasDir = std::filesystem::is_directory(effectiveTarget, ec);
      hasFile = !hasDir;
    }
  }

  if (!hasFile && !hasDir) {
    AppLogger::LogWarning(L"ShellDialog",
                          L"OpenPathInExplorerSelect: target and fallback path do not exist.");
    return false;
  }

  wchar_t winDir[MAX_PATH] = {0};
  UINT winLen = GetWindowsDirectoryW(winDir, MAX_PATH);
  if (winLen == 0 || winLen >= MAX_PATH) {
    return false;
  }
  std::wstring explorerExe = std::wstring(winDir) + L"\\explorer.exe";
  std::wstring cmdLine =
      BuildExplorerSelectCommandLine(explorerExe, effectiveTarget, hasFile);

  std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
  cmdBuf.push_back(L'\0');

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(explorerExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                     0, nullptr, nullptr, &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
  }

  AppLogger::LogWarning(L"ShellDialog",
                        L"CreateProcessW explorer.exe failed err=" +
                            std::to_wstring(GetLastError()));
  return false;
}

bool OpenWithShellSafe(const std::filesystem::path &targetPath,
                       const std::wstring &operation) {
  std::error_code ec;
  if (targetPath.empty() || !std::filesystem::exists(targetPath, ec) || ec) {
    return false;
  }

  std::wstring pathStr = targetPath.wstring();
  std::wstring opStr = operation.empty() ? L"open" : operation;

  // Execute off the browser UI thread with isolated STA OLE init & SEE_MASK_FLAG_NO_UI
  // so corrupt file-association shell handlers cannot crash or stall the UI loop.
  try {
    std::thread([pathStr, opStr]() {
      ScopedOleInit ole;
      SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
      SHELLEXECUTEINFOW sei{};
      sei.cbSize = sizeof(sei);
      sei.fMask = SEE_MASK_FLAG_NO_UI;
      sei.hwnd = nullptr;
      sei.lpVerb = opStr.c_str();
      sei.lpFile = pathStr.c_str();
      sei.nShow = SW_SHOWNORMAL;
      if (!ShellExecuteExW(&sei)) {
        AppLogger::LogWarning(L"ShellDialog",
                              L"ShellExecuteExW failed err=" +
                                  std::to_wstring(GetLastError()));
      }
    }).detach();
    return true;
  } catch (const std::exception &ex) {
    AppLogger::LogError(L"ShellDialog",
                        L"Failed to spawn shell open worker: " +
                            Utf8ToWide(ex.what()));
    return false;
  }
}

std::string SerializeDialogRequest(const DialogRequest &req) {
  std::ostringstream oss;
  oss << "ADENIX_DLG_REQ_V1\n"
      << "kind=" << static_cast<int>(req.kind) << "\n"
      << "legacy=" << (req.legacyMode ? 1 : 0) << "\n"
      << "rect=" << req.ownerRect.left << "," << req.ownerRect.top << ","
      << req.ownerRect.right << "," << req.ownerRect.bottom << "\n"
      << "title=" << HexEncodeUtf8(req.title) << "\n"
      << "dir=" << HexEncodeUtf8(req.initialDir) << "\n"
      << "file=" << HexEncodeUtf8(req.defaultFileName) << "\n"
      << "ext=" << HexEncodeUtf8(req.defaultExt) << "\n"
      << "filters=" << req.filters.size() << "\n";
  for (const auto &f : req.filters) {
    oss << "filter=" << HexEncodeUtf8(f.name) << ":" << HexEncodeUtf8(f.spec) << "\n";
  }
  return oss.str();
}

bool ParseDialogRequest(const std::string &payload, DialogRequest *outReq) {
  if (!outReq) return false;
  *outReq = DialogRequest{};

  std::istringstream iss(payload);
  std::string line;
  if (!std::getline(iss, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line != "ADENIX_DLG_REQ_V1") return false;

  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq);
    std::string v = line.substr(eq + 1);
    if (k == "kind") {
      try {
        int val = std::stoi(v);
        if (val >= 0 && val <= 2) {
          outReq->kind = static_cast<DialogKind>(val);
        }
      } catch (...) {
        return false;
      }
    } else if (k == "legacy") {
      outReq->legacyMode = (v == "1");
    } else if (k == "rect") {
      std::istringstream riss(v);
      char c1 = 0, c2 = 0, c3 = 0;
      long l = 0, t = 0, r = 0, b = 0;
      if (riss >> l >> c1 >> t >> c2 >> r >> c3 >> b) {
        outReq->ownerRect = RECT{l, t, r, b};
      }
    } else if (k == "title") {
      if (!HexDecodeUtf8(v, &outReq->title)) return false;
    } else if (k == "dir") {
      if (!HexDecodeUtf8(v, &outReq->initialDir)) return false;
    } else if (k == "file") {
      if (!HexDecodeUtf8(v, &outReq->defaultFileName)) return false;
    } else if (k == "ext") {
      if (!HexDecodeUtf8(v, &outReq->defaultExt)) return false;
    } else if (k == "filter") {
      size_t col = v.find(':');
      if (col == std::string::npos) return false;
      FileFilter f;
      if (!HexDecodeUtf8(v.substr(0, col), &f.name)) return false;
      if (!HexDecodeUtf8(v.substr(col + 1), &f.spec)) return false;
      outReq->filters.push_back(std::move(f));
    }
  }
  return true;
}

std::string SerializeDialogResponse(bool cancelled, const std::wstring &selectedPath) {
  std::ostringstream oss;
  oss << "ADENIX_DLG_RESP_V1\n"
      << "status=" << (cancelled ? "CANCEL" : "OK") << "\n"
      << "path=" << HexEncodeUtf8(selectedPath) << "\n";
  return oss.str();
}

bool ParseDialogResponse(const std::string &payload, bool *outCancelled,
                         std::wstring *outSelectedPath) {
  if (!outCancelled || !outSelectedPath) return false;
  *outCancelled = true;
  outSelectedPath->clear();

  std::istringstream iss(payload);
  std::string line;
  if (!std::getline(iss, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line != "ADENIX_DLG_RESP_V1") return false;

  bool sawStatus = false;
  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq);
    std::string v = line.substr(eq + 1);
    if (k == "status") {
      sawStatus = true;
      *outCancelled = (v != "OK");
    } else if (k == "path") {
      if (!HexDecodeUtf8(v, outSelectedPath)) return false;
    }
  }
  return sawStatus;
}

std::vector<wchar_t> BuildOpenFileNameFilterBuffer(const std::vector<FileFilter> &filters) {
  std::vector<wchar_t> buf;
  if (filters.empty()) return buf;
  for (const auto &f : filters) {
    buf.insert(buf.end(), f.name.begin(), f.name.end());
    buf.push_back(L'\0');
    buf.insert(buf.end(), f.spec.begin(), f.spec.end());
    buf.push_back(L'\0');
  }
  buf.push_back(L'\0');
  return buf;
}

int GetActiveModalDialogDepth() {
  return g_modalDialogDepth.load(std::memory_order_acquire);
}

void RegisterModalDialogObserver(HWND owner, bool entering) {
  if (entering) {
    g_modalDialogDepth.fetch_add(1, std::memory_order_acq_rel);
  } else {
    int remaining = g_modalDialogDepth.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remaining <= 0) {
      g_modalDialogDepth.store(0, std::memory_order_release);
      if (owner && IsWindow(owner)) {
        PostMessageW(owner, kMsgFlushModalDeferred, 0, 0);
      }
    }
  }
}

bool RunDialogInProcess(const DialogRequest &req, HWND owner, std::wstring *outPath) {
  if (req.legacyMode) {
    return RunLegacyDialogInProcess(req, owner, outPath);
  }
  return RunCommonItemDialogInProcess(req, owner, outPath);
}

bool IsInternalDialogHelperCmdLine(const wchar_t *cmdLine) {
  if (!cmdLine) return false;
  return wcsstr(cmdLine, L"--internal-shell-dialog") != nullptr;
}

int RunInternalDialogHelperMain(const wchar_t *cmdLine) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  ScopedOleInit ole;

  std::wstring token = ExtractDialogTokenFromCmdLine(cmdLine);
  if (token.empty()) {
    return 2;
  }

  std::filesystem::path ipcDir = ResolveDialogIpcDir();
  std::filesystem::path reqPath = ipcDir / (L"dlg_" + token + L".req");
  std::filesystem::path respPath = ipcDir / (L"dlg_" + token + L".resp");

  std::ifstream reqIn(reqPath, std::ios::binary);
  if (!reqIn.is_open()) {
    return 2;
  }
  std::string payload((std::istreambuf_iterator<char>(reqIn)),
                      std::istreambuf_iterator<char>());
  reqIn.close();
  if (payload.empty() || payload.size() > 1024 * 1024) {
    return 2;
  }

  DialogRequest req;
  if (!ParseDialogRequest(payload, &req)) {
    return 2;
  }
  if (cmdLine && wcsstr(cmdLine, L"--internal-shell-dialog-legacy") != nullptr) {
    req.legacyMode = true;
  }

  std::wstring selectedPath;
  bool ok = RunDialogInProcess(req, nullptr, &selectedPath);
  if (!ok && !req.legacyMode) {
    req.legacyMode = true;
    ok = RunDialogInProcess(req, nullptr, &selectedPath);
  }

  if (!ok) {
    return 3;
  }

  std::string resp = SerializeDialogResponse(selectedPath.empty(), selectedPath);
  std::ofstream respOut(respPath, std::ios::binary | std::ios::trunc);
  if (!respOut.is_open()) {
    return 3;
  }
  respOut.write(resp.data(), static_cast<std::streamsize>(resp.size()));
  respOut.flush();
  return respOut.good() ? 0 : 3;
}

} // namespace adenix::shell_dialogs
#endif // _WIN32
