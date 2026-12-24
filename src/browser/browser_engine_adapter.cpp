#include "browser_engine_adapter.h"
#include "../downloads/download_manager.h"
#include "../integrations/nexafect/nexafect_client.h"
#include "../shields/shields_engine.h"
#include "../storage/database_manager.h"
#include "../utils/app_logger.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <unknwn.h>
#include <objbase.h>
#include <wrl.h>
#include <bcrypt.h>
#include <dxgi.h>

#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <cmath>
#include <fstream>
#include <iostream>
#include <locale>
#include <mutex>
#include <shlobj.h>
#include <shlwapi.h>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winhttp.lib")

using namespace Microsoft::WRL;

namespace adenix {

namespace {
std::wstring WidenAscii(const std::string &s);
std::wstring ToLowerAscii(std::wstring s);
std::wstring ExtractSchemeAndOrigin(const std::wstring &url);

struct ScopedWinHttpHandle {
  HINTERNET handle = nullptr;
  ScopedWinHttpHandle() = default;
  explicit ScopedWinHttpHandle(HINTERNET h) : handle(h) {}
  ~ScopedWinHttpHandle() { reset(); }
  ScopedWinHttpHandle(const ScopedWinHttpHandle &) = delete;
  ScopedWinHttpHandle &operator=(const ScopedWinHttpHandle &) = delete;
  void reset(HINTERNET h = nullptr) {
    if (handle) {
      WinHttpCloseHandle(handle);
    }
    handle = h;
  }
  explicit operator bool() const { return handle != nullptr; }
};

struct ScopedWin32Handle {
  HANDLE handle = INVALID_HANDLE_VALUE;
  ScopedWin32Handle() = default;
  explicit ScopedWin32Handle(HANDLE h) : handle(h) {}
  ~ScopedWin32Handle() { reset(); }
  ScopedWin32Handle(const ScopedWin32Handle &) = delete;
  ScopedWin32Handle &operator=(const ScopedWin32Handle &) = delete;
  void reset(HANDLE h = INVALID_HANDLE_VALUE) {
    if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
      CloseHandle(handle);
    }
    handle = h;
  }
  explicit operator bool() const {
    return handle != INVALID_HANDLE_VALUE && handle != nullptr;
  }
};

// Returns true for file extensions that Chromium's DownloadTargetDeterminer marks as
// dangerous on PAGE_TRANSITION_LINK without an interactive embedder Keep/Delete dialog.
bool IsChromiumDangerPromptExtension(const std::filesystem::path &path) {
  if (DownloadManager::IsPotentiallyDangerousExtension(path)) {
    return true;
  }
  std::wstring name = path.filename().wstring();
  while (!name.empty() && (name.back() == L' ' || name.back() == L'\t' || name.back() == L'.')) {
    name.pop_back();
  }
  size_t lastDot = name.rfind(L'.');
  if (lastDot == std::wstring::npos) {
    return false;
  }
  std::wstring ext = ToLowerAscii(name.substr(lastDot));
  static const wchar_t *kExtraInstallerExts[] = {
      L".apk", L".aab", L".msixbundle", L".appx", L".appxbundle",
      L".dmg", L".pkg", L".deb", L".rpm", L".cab", L".crx"};
  for (const wchar_t *candidate : kExtraInstallerExts) {
    if (ext == candidate) {
      return true;
    }
  }
  return false;
}

bool IsExecutableMimeType(const std::wstring &mimeType) {
  std::wstring m = ToLowerAscii(mimeType);
  size_t semi = m.find(L';');
  if (semi != std::wstring::npos) {
    m = m.substr(0, semi);
  }
  while (!m.empty() && (m.back() == L' ' || m.back() == L'\t')) {
    m.pop_back();
  }
  return (m == L"application/x-msdownload" ||
          m == L"application/x-msdos-program" ||
          m == L"application/x-msi" ||
          m == L"application/vnd.microsoft.portable-executable" ||
          m == L"application/vnd.android.package-archive");
}

std::wstring ResolveHttpRedirectUrl(const std::wstring &baseUrl, const std::wstring &location) {
  if (location.empty()) {
    return L"";
  }
  DWORD bufLen = 4096;
  std::wstring out(bufLen, L'\0');
  HRESULT hr = UrlCombineW(baseUrl.c_str(), location.c_str(), out.data(), &bufLen, URL_ESCAPE_UNSAFE);
  if (hr == E_POINTER && bufLen > 0 && bufLen < 65536) {
    out.resize(bufLen + 1, L'\0');
    hr = UrlCombineW(baseUrl.c_str(), location.c_str(), out.data(), &bufLen, URL_ESCAPE_UNSAFE);
  }
  if (FAILED(hr)) {
    return L"";
  }
  out.resize(wcslen(out.c_str()));
  std::wstring lower = ToLowerAscii(out);
  if (lower.rfind(L"http://", 0) != 0 && lower.rfind(L"https://", 0) != 0) {
    return L"";
  }
  return out;
}

struct DirectHttpDownloadState {
  std::atomic<int64_t> receivedBytes{0};
  std::atomic<int64_t> totalBytes{0};
  std::atomic<bool> acceptsRanges{false};
  std::atomic<bool> pauseRequested{false};
  std::atomic<bool> cancelRequested{false};
  std::atomic<bool> paused{false};
  std::atomic<bool> finished{false};
  std::atomic<bool> succeeded{false};
  std::atomic<bool> cancelled{false};
  std::atomic<bool> reportedFinal{false};
  std::atomic<bool> activeCountDecremented{false};
  std::atomic<uint64_t> runGen{1};

  uint64_t dlId = 0;
  std::wstring url;
  std::wstring initialOrigin;
  std::wstring referrer;
  std::wstring cookieHeader;
  std::wstring userAgent;
  std::filesystem::path targetPath;
  std::filesystem::path partPath;
  std::filesystem::path allowedBaseDir;
  std::shared_ptr<std::atomic<bool>> engineAlive;
  std::mutex workerMutex;
  std::mutex pathMutex;
};

// Executes direct HTTP(S) download with full TLS validation, redirect safety, Range resume,
// and atomic .adenixpart -> targetPath finalization off the UI thread.
void RunDirectHttpDownloadWorker(const std::shared_ptr<DirectHttpDownloadState> &state,
                                 uint64_t gen, bool isResume) {
  std::lock_guard<std::mutex> workerLock(state->workerMutex);
  if (!state || state->cancelRequested.load() || state->pauseRequested.load() ||
      gen != state->runGen.load() ||
      (state->engineAlive && !state->engineAlive->load())) {
    return;
  }

  auto failOrCancel = [&](bool asCancel) {
    bool keepPartial = !asCancel && state->acceptsRanges.load() &&
                       (state->receivedBytes.load() > 0);
    if (!keepPartial) {
      std::error_code ec;
      std::filesystem::remove(state->partPath, ec);
    }
    state->cancelled.store(asCancel);
    state->succeeded.store(false);
    state->finished.store(true);
  };

  const std::wstring ua = state->userAgent.empty() ? L"AdenixBrowser/1.0" : state->userAgent;
  ScopedWinHttpHandle hSession(WinHttpOpen(
      ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
  if (!hSession) {
    failOrCancel(false);
    return;
  }
  WinHttpSetTimeouts(hSession.handle, 15000, 15000, 15000, 20000);

  int64_t resumeOffset = 0;
  if (isResume) {
    std::error_code ec;
    if (std::filesystem::exists(state->partPath, ec) && !ec) {
      uintmax_t sz = std::filesystem::file_size(state->partPath, ec);
      if (!ec && sz > 0) {
        resumeOffset = static_cast<int64_t>(sz);
      }
    }
  }

  std::wstring currentUrl = state->url;
  const bool initialWasHttps = (ToLowerAscii(currentUrl).rfind(L"https://", 0) == 0);
  ScopedWinHttpHandle hConnect;
  ScopedWinHttpHandle hRequest;
  DWORD statusCode = 0;
  int64_t expectedBodyBytes = -1;
  bool appendMode = false;

  for (int hop = 0; hop < 10; ++hop) {
    if (state->cancelRequested.load() || state->pauseRequested.load() ||
        gen != state->runGen.load() ||
        (state->engineAlive && !state->engineAlive->load())) {
      if (state->cancelRequested.load() || (state->engineAlive && !state->engineAlive->load())) {
        failOrCancel(true);
      }
      return;
    }

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[512] = {0};
    wchar_t pathBuf[4096] = {0};
    wchar_t extraBuf[4096] = {0};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(_countof(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(_countof(pathBuf));
    uc.lpszExtraInfo = extraBuf;
    uc.dwExtraInfoLength = static_cast<DWORD>(_countof(extraBuf));
    if (!WinHttpCrackUrl(currentUrl.c_str(), 0, 0, &uc) ||
        (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) ||
        uc.dwHostNameLength == 0) {
      failOrCancel(false);
      return;
    }
    if (initialWasHttps && uc.nScheme != INTERNET_SCHEME_HTTPS) {
      failOrCancel(false);
      return;
    }

    std::wstring pathAndQuery = std::wstring(pathBuf) + std::wstring(extraBuf);
    if (pathAndQuery.empty()) {
      pathAndQuery = L"/";
    }

    hRequest.reset();
    hConnect.reset(WinHttpConnect(hSession.handle, hostBuf, uc.nPort, 0));
    if (!hConnect) {
      failOrCancel(false);
      return;
    }

    DWORD openFlags = WINHTTP_FLAG_REFRESH |
                      ((uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0);
    hRequest.reset(WinHttpOpenRequest(hConnect.handle, L"GET", pathAndQuery.c_str(),
                                      nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, openFlags));
    if (!hRequest) {
      failOrCancel(false);
      return;
    }

    DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(hRequest.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy));

    std::wstring headers = L"Accept: */*\r\nAccept-Encoding: identity\r\n";
    if (!state->referrer.empty()) {
      std::wstring refLow = ToLowerAscii(state->referrer);
      if (refLow.rfind(L"http://", 0) == 0 || refLow.rfind(L"https://", 0) == 0) {
        headers += L"Referer: " + state->referrer + L"\r\n";
      }
    }
    if (!state->cookieHeader.empty() &&
        ExtractSchemeAndOrigin(currentUrl) == state->initialOrigin) {
      headers += L"Cookie: " + state->cookieHeader + L"\r\n";
    }
    if (resumeOffset > 0) {
      headers += L"Range: bytes=" + std::to_wstring(resumeOffset) + L"-\r\n";
    }

    if (!WinHttpSendRequest(hRequest.handle, headers.c_str(),
                            static_cast<DWORD>(headers.size()),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest.handle, nullptr)) {
      if (state->pauseRequested.load()) {
        state->paused.store(true);
        return;
      }
      failOrCancel(state->cancelRequested.load());
      return;
    }

    statusCode = 0;
    DWORD scSz = sizeof(statusCode);
    if (!WinHttpQueryHeaders(hRequest.handle,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &scSz,
                             WINHTTP_NO_HEADER_INDEX)) {
      failOrCancel(false);
      return;
    }

    if (statusCode == 301 || statusCode == 302 || statusCode == 303 ||
        statusCode == 307 || statusCode == 308) {
      wchar_t locBuf[4096] = {0};
      DWORD locSz = sizeof(locBuf);
      if (!WinHttpQueryHeaders(hRequest.handle, WINHTTP_QUERY_LOCATION,
                               WINHTTP_HEADER_NAME_BY_INDEX, locBuf, &locSz,
                               WINHTTP_NO_HEADER_INDEX)) {
        failOrCancel(false);
        return;
      }
      std::wstring nextUrl = ResolveHttpRedirectUrl(currentUrl, locBuf);
      if (nextUrl.empty()) {
        failOrCancel(false);
        return;
      }
      currentUrl = std::move(nextUrl);
      continue;
    }

    if (statusCode == 206 && resumeOffset > 0) {
      appendMode = true;
      state->acceptsRanges.store(true);
      wchar_t clBuf[64] = {0};
      DWORD clSz = sizeof(clBuf);
      if (WinHttpQueryHeaders(hRequest.handle, WINHTTP_QUERY_CONTENT_LENGTH,
                              WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSz,
                              WINHTTP_NO_HEADER_INDEX)) {
        try {
          int64_t rem = std::stoll(clBuf);
          if (rem >= 0) {
            expectedBodyBytes = resumeOffset + rem;
            state->totalBytes.store(expectedBodyBytes);
          }
        } catch (...) {}
      }
    } else if (statusCode == 200) {
      appendMode = false;
      resumeOffset = 0;
      wchar_t clBuf[64] = {0};
      DWORD clSz = sizeof(clBuf);
      if (WinHttpQueryHeaders(hRequest.handle, WINHTTP_QUERY_CONTENT_LENGTH,
                              WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSz,
                              WINHTTP_NO_HEADER_INDEX)) {
        try {
          int64_t len = std::stoll(clBuf);
          if (len > 0) {
            expectedBodyBytes = len;
            state->totalBytes.store(len);
          }
        } catch (...) {}
      }
      wchar_t arBuf[128] = {0};
      DWORD arSz = sizeof(arBuf);
      if (WinHttpQueryHeaders(hRequest.handle, WINHTTP_QUERY_ACCEPT_RANGES,
                              WINHTTP_HEADER_NAME_BY_INDEX, arBuf, &arSz,
                              WINHTTP_NO_HEADER_INDEX)) {
        if (ToLowerAscii(arBuf).find(L"bytes") != std::wstring::npos) {
          state->acceptsRanges.store(true);
        }
      }
    } else {
      failOrCancel(false);
      return;
    }
    break;
  }

  if (statusCode != 200 && statusCode != 206) {
    failOrCancel(false);
    return;
  }

  if (!state->allowedBaseDir.empty() &&
      (!DownloadManager::IsSafePath(state->targetPath, state->allowedBaseDir) ||
       !DownloadManager::IsSafePath(state->partPath, state->allowedBaseDir))) {
    failOrCancel(false);
    return;
  }

  {
    std::error_code dirEc;
    std::filesystem::create_directories(state->partPath.parent_path(), dirEc);
  }

  ScopedWin32Handle hFile(CreateFileW(
      state->partPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
      appendMode ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!hFile) {
    failOrCancel(false);
    return;
  }

  if (appendMode && resumeOffset > 0) {
    LARGE_INTEGER li{};
    li.QuadPart = resumeOffset;
    if (!SetFilePointerEx(hFile.handle, li, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(hFile.handle)) {
      hFile.reset();
      failOrCancel(false);
      return;
    }
  }

  int64_t writtenTotal = resumeOffset;
  state->receivedBytes.store(writtenTotal);
  std::vector<uint8_t> buf(65536);
  bool writeError = false;
  bool eofReached = false;

  while (true) {
    if (state->cancelRequested.load() || state->pauseRequested.load() ||
        gen != state->runGen.load() ||
        (state->engineAlive && !state->engineAlive->load())) {
      break;
    }
    DWORD bytesRead = 0;
    if (!WinHttpReadData(hRequest.handle, buf.data(),
                         static_cast<DWORD>(buf.size()), &bytesRead)) {
      if (!state->pauseRequested.load() && !state->cancelRequested.load()) {
        writeError = true;
      }
      break;
    }
    if (bytesRead == 0) {
      eofReached = true;
      break;
    }
    DWORD bytesWritten = 0;
    if (!WriteFile(hFile.handle, buf.data(), bytesRead, &bytesWritten, nullptr) ||
        bytesWritten != bytesRead) {
      writeError = true;
      break;
    }
    writtenTotal += bytesWritten;
    state->receivedBytes.store(writtenTotal);
  }

  if (state->cancelRequested.load() ||
      (state->engineAlive && !state->engineAlive->load())) {
    hFile.reset();
    failOrCancel(true);
    return;
  }

  if (state->pauseRequested.load() || gen != state->runGen.load()) {
    FlushFileBuffers(hFile.handle);
    hFile.reset();
    state->paused.store(true);
    return;
  }

  if (writeError || !eofReached ||
      (expectedBodyBytes > 0 && writtenTotal < expectedBodyBytes)) {
    FlushFileBuffers(hFile.handle);
    hFile.reset();
    failOrCancel(false);
    return;
  }

  FlushFileBuffers(hFile.handle);
  hFile.reset();

  std::filesystem::path finalTarget;
  {
    std::lock_guard<std::mutex> pLock(state->pathMutex);
    std::error_code ec;
    if (std::filesystem::exists(state->targetPath, ec) && !ec) {
      state->targetPath = DownloadManager::SanitizeAndDeduplicate(
          state->targetPath.parent_path(), state->targetPath.filename().wstring());
    }
    finalTarget = state->targetPath;
  }

  if (!MoveFileExW(state->partPath.c_str(), finalTarget.c_str(), MOVEFILE_WRITE_THROUGH)) {
    failOrCancel(false);
    return;
  }

  if (state->totalBytes.load() <= 0) {
    state->totalBytes.store(writtenTotal);
  }
  state->succeeded.store(true);
  state->finished.store(true);
}
void SaveAnycastBypassRule(const std::wstring &host,
                           const std::string &healthyIp);
bool ProbeVercelAnycastFallback(const std::wstring &host,
                                std::string &outBlockedIp,
                                std::string &outHealthyIp);
bool TryGetCachedAnycastFallback(const std::wstring &host,
                                 std::string &outBlockedIp,
                                 std::string &outHealthyIp);
void QueueAsyncAnycastProbe(const std::wstring &host);

std::mutex g_trustedCertHostsMutex;
std::unordered_set<std::wstring> g_trustedCertHosts;
std::unordered_set<std::wstring> g_sessionTrustedCertPins;
bool g_trustedCertHostsLoaded = false;

std::wstring GenerateHexNonceW(size_t numBytes = 16) {
  std::vector<uint8_t> buf(numBytes, 0);
  if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, buf.data(),
                                      static_cast<ULONG>(buf.size()),
                                      BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
    return L"nonce_fallback_" +
           std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
  }
  static const wchar_t kHex[] = L"0123456789abcdef";
  std::wstring out;
  out.reserve(numBytes * 2);
  for (uint8_t b : buf) {
    out.push_back(kHex[(b >> 4) & 0xF]);
    out.push_back(kHex[b & 0xF]);
  }
  return out;
}

std::wstring ComputeSha256HexFromWide(const std::wstring &data) {
  if (data.empty()) return L"";
  int len = WideCharToMultiByte(CP_UTF8, 0, data.data(), static_cast<int>(data.size()),
                                nullptr, 0, nullptr, nullptr);
  if (len <= 0) return L"";
  std::string utf8(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, data.data(), static_cast<int>(data.size()),
                      utf8.data(), len, nullptr, nullptr);

  BCRYPT_ALG_HANDLE hAlg = nullptr;
  BCRYPT_HASH_HANDLE hHash = nullptr;
  std::wstring hexOut;
  if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
    if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0))) {
      std::vector<uint8_t> digest(32, 0);
      if (BCRYPT_SUCCESS(BCryptHashData(hHash, reinterpret_cast<PUCHAR>(utf8.data()),
                                        static_cast<ULONG>(utf8.size()), 0)) &&
          BCRYPT_SUCCESS(BCryptFinishHash(hHash, digest.data(), 32, 0))) {
        static const wchar_t kHex[] = L"0123456789abcdef";
        hexOut.reserve(64);
        for (uint8_t b : digest) {
          hexOut.push_back(kHex[(b >> 4) & 0xF]);
          hexOut.push_back(kHex[b & 0xF]);
        }
      }
      BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
  }
  return hexOut;
}

std::wstring NormalizeCertPinEntry(const std::wstring &urlOrHost, const std::wstring &pinHex) {
  std::wstring host = (urlOrHost.find(L"://") != std::wstring::npos)
                          ? ShieldsEngine::ExtractHost(urlOrHost)
                          : urlOrHost;
  std::transform(host.begin(), host.end(), host.begin(), ::towlower);
  if (host.empty()) return L"";
  std::wstring pin = pinHex;
  std::transform(pin.begin(), pin.end(), pin.begin(), ::towlower);
  if (pin.empty()) return host;
  return host + L"|" + pin;
}

bool IsPrivateLanHost(const std::wstring &host) {
  if (host.empty())
    return false;
  std::wstring h = host;
  std::transform(h.begin(), h.end(), h.begin(), ::towlower);
  while (!h.empty() && h.back() == L'.')
    h.pop_back();
  if (h == L"localhost" || h == L"[::1]" || h == L"::1" ||
      h.ends_with(L".local") || h.ends_with(L".lan") ||
      h.ends_with(L".internal")) {
    return true;
  }
  // Strictly parse IPv4 / IPv6 literals via InetPtonW so domains like "10.attacker.com" are NEVER misclassified
  std::wstring addrStr = h;
  if (addrStr.size() >= 2 && addrStr.front() == L'[' && addrStr.back() == L']') {
    addrStr = addrStr.substr(1, addrStr.size() - 2);
  }
  IN_ADDR v4{};
  if (InetPtonW(AF_INET, addrStr.c_str(), &v4) == 1) {
    const uint32_t ip = ntohl(v4.S_un.S_addr);
    const uint8_t b0 = static_cast<uint8_t>((ip >> 24) & 0xFF);
    const uint8_t b1 = static_cast<uint8_t>((ip >> 16) & 0xFF);
    if (b0 == 127 || b0 == 10 || b0 == 0)
      return true;
    if (b0 == 192 && b1 == 168)
      return true;
    if (b0 == 172 && b1 >= 16 && b1 <= 31)
      return true;
    if (b0 == 169 && b1 == 254)
      return true;
    return false;
  }
  IN6_ADDR v6{};
  if (InetPtonW(AF_INET6, addrStr.c_str(), &v6) == 1) {
    bool isLoopback = true;
    for (int i = 0; i < 15; ++i)
      if (v6.u.Byte[i] != 0) isLoopback = false;
    if (isLoopback && v6.u.Byte[15] == 1)
      return true;
    if ((v6.u.Byte[0] & 0xFE) == 0xFC)
      return true;
    if (v6.u.Byte[0] == 0xFE && (v6.u.Byte[1] & 0xC0) == 0x80)
      return true;
    bool isV4Mapped = true;
    for (int i = 0; i < 10; ++i) if (v6.u.Byte[i] != 0) isV4Mapped = false;
    if (isV4Mapped && v6.u.Byte[10] == 0xFF && v6.u.Byte[11] == 0xFF) {
      uint8_t b0 = v6.u.Byte[12], b1 = v6.u.Byte[13];
      if (b0 == 127 || b0 == 10 || (b0 == 192 && b1 == 168) ||
          (b0 == 172 && b1 >= 16 && b1 <= 31) || (b0 == 169 && b1 == 254))
        return true;
    }
  }
  return false;
}

void EnsureTrustedCertHostsLoadedLocked() {
  if (g_trustedCertHostsLoaded || !DatabaseManager::Instance().IsOpen())
    return;
  g_trustedCertHostsLoaded = true;
  std::string raw =
      DatabaseManager::Instance().GetSetting("trusted_cert_pins", "");
  if (raw.empty()) {
    // Do NOT silently auto-trust old unpinned host entries across unknown certs; require explicit re-pin on thumbprint
    return;
  }
  std::stringstream ss(raw);
  std::string item;
  while (std::getline(ss, item, ';')) {
    std::string clean;
    for (char c : item) {
      if (c > 32 && c < 127)
        clean.push_back(static_cast<char>(::tolower(static_cast<unsigned char>(c))));
    }
    if (!clean.empty() && clean.find('|') != std::string::npos) {
      g_trustedCertHosts.insert(std::wstring(clean.begin(), clean.end()));
    }
  }
}

bool IsTrustedCertificateHost(const std::wstring &urlOrHost,
                              const std::wstring &pinHex,
                              bool isPrivateOrProxyContext) {
  if (pinHex.empty())
    return false;
  std::wstring key = NormalizeCertPinEntry(urlOrHost, pinHex);
  if (key.empty())
    return false;
  std::lock_guard<std::mutex> lock(g_trustedCertHostsMutex);
  const std::wstring sessKey =
      (isPrivateOrProxyContext ? L"P:" : L"N:") + key;
  if (g_sessionTrustedCertPins.contains(sessKey))
    return true;
  if (isPrivateOrProxyContext)
    return false;
  EnsureTrustedCertHostsLoadedLocked();
  if (g_trustedCertHosts.contains(key))
    return true;
  if (DatabaseManager::Instance().IsOpen()) {
    g_trustedCertHostsLoaded = false;
    EnsureTrustedCertHostsLoadedLocked();
    return g_trustedCertHosts.contains(key);
  }
  return false;
}

void TrustCertificateHost(const std::wstring &urlOrHost,
                          const std::wstring &pinHex,
                          bool isPrivateOrProxyContext) {
  std::wstring cleanKey = NormalizeCertPinEntry(urlOrHost, pinHex);
  if (cleanKey.empty())
    return;
  std::string asciiKey;
  for (wchar_t ch : cleanKey) {
    if (ch > 32 && ch < 127 && ch != ';' && ch != '"' && ch != '\'') {
      asciiKey.push_back(static_cast<char>(ch));
    }
  }
  if (asciiKey.empty())
    return;
  std::wstring sanitized(asciiKey.begin(), asciiKey.end());
  {
    std::lock_guard<std::mutex> lock(g_trustedCertHostsMutex);
    // In Private/Tor mode, pin certificate ONLY in memory scoped to Private context (zero disk or Normal leakage!)
    if (isPrivateOrProxyContext) {
      g_sessionTrustedCertPins.insert(L"P:" + sanitized);
      return;
    }
    g_sessionTrustedCertPins.insert(L"N:" + sanitized);
    EnsureTrustedCertHostsLoadedLocked();
    g_trustedCertHosts.insert(sanitized);
    if (DatabaseManager::Instance().IsOpen() && !DatabaseManager::Instance().IsPrivateIsolation()) {
      std::ostringstream out;
      size_t count = 0;
      for (const auto &h : g_trustedCertHosts) {
        if (count >= 64)
          break;
        if (count > 0)
          out << ';';
        for (wchar_t ch : h) {
          if (ch > 32 && ch < 127)
            out << static_cast<char>(ch);
        }
        ++count;
      }
      DatabaseManager::Instance().SetSetting("trusted_cert_pins", out.str());
    }
  }
}

void LogDebug(const std::wstring &msg) {
  if (msg.find(L"ProcessFailed") != std::wstring::npos ||
      msg.find(L"failed") != std::wstring::npos ||
      msg.find(L"ServerCertificateError") != std::wstring::npos) {
    AppLogger::LogWarning(L"WebView2", msg);
  } else {
#ifdef _DEBUG
    OutputDebugStringW((L"[Adenix] " + msg + L"\n").c_str());
#endif
  }
  static const bool logStderr = ([]() {
    const char *v = std::getenv("ADENIX_DEBUG_LOG");
    return v && v[0] == '1';
  })();
  if (logStderr) {
    std::wcerr << L"[Adenix] " << msg << std::endl;
  }
}

std::wstring EscapeHtml(const std::wstring &data) {
  std::wstring buffer;
  buffer.reserve(data.size());
  for (size_t pos = 0; pos != data.size(); ++pos) {
    switch (data[pos]) {
    case L'&':
      buffer.append(L"&amp;");
      break;
    case L'\"':
      buffer.append(L"&quot;");
      break;
    case L'\'':
      buffer.append(L"&#39;");
      break;
    case L'<':
      buffer.append(L"&lt;");
      break;
    case L'>':
      buffer.append(L"&gt;");
      break;
    default:
      buffer.append(1, data[pos]);
      break;
    }
  }
  return buffer;
}

std::wstring EscapeJs(const std::wstring &data) {
  std::wstring buffer;
  buffer.reserve(data.size() + 16);
  for (wchar_t c : data) {
    if (c == L'\\')
      buffer.append(L"\\\\");
    else if (c == L'\'')
      buffer.append(L"\\\'");
    else if (c == L'\"')
      buffer.append(L"\\\"");
    else if (c == L'<')
      buffer.append(L"\\x3c");
    else if (c == L'>')
      buffer.append(L"\\x3e");
    else if (c == L'\n')
      buffer.append(L"\\n");
    else if (c == L'\r')
      buffer.append(L"\\r");
    else
      buffer.append(1, c);
  }
  return buffer;
}

std::wstring EscapeJsonString(const std::wstring &data) {
  std::wstring buffer;
  buffer.reserve(data.size() + 16);
  for (wchar_t c : data) {
    if (c == L'\\')
      buffer.append(L"\\\\");
    else if (c == L'\"')
      buffer.append(L"\\\"");
    else if (c == L'\n')
      buffer.append(L"\\n");
    else if (c == L'\r')
      buffer.append(L"\\r");
    else if (c == L'\t')
      buffer.append(L"\\t");
    else if (c >= 0x20)
      buffer.append(1, c);
  }
  return buffer;
}

std::wstring ToLowerAscii(std::wstring s) {
  for (auto &c : s) {
    if (c >= L'A' && c <= L'Z')
      c = static_cast<wchar_t>(c + (L'a' - L'A'));
    else
      c = static_cast<wchar_t>(::towlower(c));
  }
  return s;
}

std::wstring PercentDecodeUri(const std::wstring &s) {
  std::string utf8Bytes;
  utf8Bytes.reserve(s.size());
  auto hexVal = [](wchar_t c) -> int {
    if (c >= L'0' && c <= L'9')
      return c - L'0';
    if (c >= L'a' && c <= L'f')
      return c - L'a' + 10;
    if (c >= L'A' && c <= L'F')
      return c - L'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == L'%' && i + 2 < s.size()) {
      int h1 = hexVal(s[i + 1]);
      int h2 = hexVal(s[i + 2]);
      if (h1 >= 0 && h2 >= 0) {
        utf8Bytes.push_back(static_cast<char>((h1 << 4) | h2));
        i += 2;
        continue;
      }
    }
    wchar_t ch = s[i];
    if (ch < 0x80) {
      utf8Bytes.push_back(static_cast<char>(ch));
    } else {
      char tmp[8];
      int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, tmp, sizeof(tmp), nullptr,
                                  nullptr);
      if (n > 0)
        utf8Bytes.append(tmp, tmp + n);
    }
  }
  if (utf8Bytes.empty())
    return L"";
  int wlen =
      MultiByteToWideChar(CP_UTF8, 0, utf8Bytes.data(),
                          static_cast<int>(utf8Bytes.size()), nullptr, 0);
  if (wlen <= 0)
    return s;
  std::wstring out(static_cast<size_t>(wlen), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8Bytes.data(),
                      static_cast<int>(utf8Bytes.size()), out.data(), wlen);
  return out;
}

const std::vector<std::wstring> &GetTrustedPagesBaseUrisLower() {
  static std::vector<std::wstring> s_bases;
  if (!s_bases.empty())
    return s_bases;
  wchar_t exePath[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, exePath, MAX_PATH);
  std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
  std::vector<std::filesystem::path> candidates = {
      exeDir / "resources" / "pages"
#ifdef _DEBUG
      , exeDir.parent_path().parent_path() / "resources" / "pages"
#endif
  };
  for (const auto &pagesDir : candidates) {
    std::error_code ec;
    if (!std::filesystem::exists(pagesDir, ec) || ec)
      continue;
    auto canon = std::filesystem::weakly_canonical(pagesDir, ec);
    std::wstring p = (!ec && !canon.empty()) ? canon.generic_wstring()
                                             : pagesDir.generic_wstring();
    if (!p.empty() && p.back() != L'/')
      p.push_back(L'/');
    std::wstring uri = ToLowerAscii(L"file:///" + p);
    if (std::find(s_bases.begin(), s_bases.end(), uri) == s_bases.end()) {
      s_bases.push_back(uri);
    }
  }
  return s_bases;
}

bool MapTrustedFileUrlToAdenix(const std::wstring &url,
                               std::wstring *outAdenixUrl = nullptr) {
  std::wstring lowerOrig = ToLowerAscii(url);
  if (lowerOrig.rfind(L"adenix://", 0) == 0) {
    if (outAdenixUrl)
      *outAdenixUrl = url;
    return true;
  }

  size_t cut = url.find_first_of(L"?#");
  std::wstring pathPart =
      (cut != std::wstring::npos) ? url.substr(0, cut) : url;
  std::wstring suffix = (cut != std::wstring::npos) ? url.substr(cut) : L"";
  std::wstring decodedLower = ToLowerAscii(PercentDecodeUri(pathPart));
  std::replace(decodedLower.begin(), decodedLower.end(), L'\\', L'/');

  std::wstring filePart;
  const auto &bases = GetTrustedPagesBaseUrisLower();
  bool matchedBase = false;
  for (const auto &base : bases) {
    if (!base.empty() && decodedLower.rfind(base, 0) == 0) {
      filePart = decodedLower.substr(base.size());
      matchedBase = true;
      break;
    }
  }
  if (!matchedBase)
    return false;

  std::wstring mapped;
  if (filePart == L"newtab.html")
    mapped = L"adenix://newtab";
  else if (filePart == L"history.html")
    mapped = L"adenix://history";
  else if (filePart == L"bookmarks.html")
    mapped = L"adenix://bookmarks";
  else if (filePart == L"downloads.html")
    mapped = L"adenix://downloads";
  else if (filePart == L"downloads_popup.html")
    mapped = L"adenix://downloads-popup";
  else if (filePart == L"extensions.html")
    mapped = L"adenix://extensions";
  else if (filePart == L"extensions_menu.html")
    mapped = L"adenix://extensions-menu";
  else if (filePart == L"settings.html")
    mapped = L"adenix://settings";
  else if (filePart == L"passwords.html")
    mapped = L"adenix://passwords";
  else if (filePart == L"ai.html")
    mapped = L"adenix://ai";
  else if (filePart == L"error.html")
    mapped = L"adenix://error";
  else if (filePart == L"tor.html")
    mapped = L"adenix://tor";
  else if (filePart == L"profiles.html")
    mapped = L"adenix://profiles";
  else if (filePart == L"permission_prompt.html")
    mapped = L"adenix://permission-prompt";
  else if (filePart == L"help.html")
    mapped = L"adenix://help";
  else
    return false;

  if (outAdenixUrl) {
    *outAdenixUrl = (filePart == L"error.html") ? mapped : (mapped + suffix);
  }
  return true;
}

bool TryAutoAllowTrustedInternalPermission(
    ICoreWebView2 *webview, ICoreWebView2PermissionRequestedEventArgs *args,
    const std::wstring &origin, const std::wstring &currentUrl) {
  if (!args)
    return false;
  std::wstring mappedTrusted;
  bool trusted = MapTrustedFileUrlToAdenix(origin, &mappedTrusted);
  if (!trusted) {
    std::wstring lowerOrigin = ToLowerAscii(origin);
    if (lowerOrigin == L"file://" || lowerOrigin == L"file:///" ||
        lowerOrigin == L"file://localhost" || lowerOrigin == L"null") {
      if (webview) {
        PWSTR srcUri = nullptr;
        if (SUCCEEDED(webview->get_Source(&srcUri)) && srcUri) {
          std::wstring src(srcUri);
          CoTaskMemFree(srcUri);
          trusted = MapTrustedFileUrlToAdenix(src, &mappedTrusted);
        }
      }
      if (!trusted && !currentUrl.empty()) {
        trusted = MapTrustedFileUrlToAdenix(currentUrl, &mappedTrusted);
      }
    }
  }
  if (!trusted)
    return false;

  ComPtr<ICoreWebView2PermissionRequestedEventArgs2> args2;
  if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
    args2->put_Handled(TRUE);
  }
  args->put_State(COREWEBVIEW2_PERMISSION_STATE_ALLOW);
  return true;
}

std::wstring NormalizeDisplayedUrl(const std::wstring &uri) {
  std::wstring mapped;
  if (MapTrustedFileUrlToAdenix(uri, &mapped))
    return mapped;
  return uri;
}

static bool IsInternalDarkSurfaceUrl(const std::wstring &url) {
  if (url.empty() || url == L"about:blank")
    return true;
  std::wstring disp = NormalizeDisplayedUrl(url);
  return (disp.rfind(L"adenix://", 0) == 0);
}

std::wstring ExtractSchemeAndOrigin(const std::wstring &uri) {
  size_t schemePos = uri.find(L"://");
  if (schemePos == std::wstring::npos)
    return uri;
  size_t hostStart = schemePos + 3;
  size_t pathStart = uri.find_first_of(L"/?#", hostStart);
  return (pathStart != std::wstring::npos) ? uri.substr(0, pathStart) : uri;
}

const wchar_t *DEFAULT_BROWSER_UA =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, "
    L"like Gecko) Chrome/131.0.0.0 Safari/537.36 Edg/131.0.0.0";

std::wstring ResolveUrlToNavigable(const std::wstring &url) {
  if (url.empty() || url.rfind(L"adenix://", 0) == 0) {
    std::wstring pageName = L"newtab.html";
    std::wstring extra;
    size_t q = url.find(L'?');
    size_t h = url.find(L'#');
    size_t cut = (std::min)(q, h);
    std::wstring base = (cut != std::wstring::npos) ? url.substr(0, cut) : url;
    if (cut != std::wstring::npos) {
      extra = url.substr(cut);
    }

    if (base == L"adenix://history") {
      pageName = L"history.html";
    } else if (base == L"adenix://bookmarks") {
      pageName = L"bookmarks.html";
    } else if (base == L"adenix://downloads") {
      pageName = L"downloads.html";
    } else if (base == L"adenix://downloads-popup") {
      pageName = L"downloads_popup.html";
    } else if (base == L"adenix://extensions") {
      pageName = L"extensions.html";
    } else if (base == L"adenix://extensions-menu") {
      pageName = L"extensions_menu.html";
    } else if (base == L"adenix://settings") {
      pageName = L"settings.html";
    } else if (base == L"adenix://passwords") {
      pageName = L"passwords.html";
    } else if (base == L"adenix://ai") {
      pageName = L"ai.html";
    } else if (base == L"adenix://error") {
      pageName = L"error.html";
    } else if (base == L"adenix://tor") {
      pageName = L"tor.html";
    } else if (base == L"adenix://profiles") {
      pageName = L"profiles.html";
    } else if (base == L"adenix://permission-prompt") {
      pageName = L"permission_prompt.html";
    } else if (base == L"adenix://help") {
      pageName = L"help.html";
    }

    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
    std::filesystem::path pagePath = exeDir / "resources" / "pages" / pageName;
    std::error_code ec;
    if (!std::filesystem::exists(pagePath, ec) || ec) {
      pagePath =
          exeDir.parent_path().parent_path() / "resources" / "pages" / pageName;
    }
    if (std::filesystem::exists(pagePath, ec) && !ec) {
      auto canon = std::filesystem::canonical(pagePath, ec);
      if (!ec) {
        return L"file:///" + canon.generic_wstring() + extra;
      }
      return L"file:///" + pagePath.generic_wstring() + extra;
    }
  }
  // Ensure raw local paths (e.g. C:\...) are converted to valid file:/// URIs; block UNC SMB leaks
  if (url.length() >= 3 && iswalpha(url[0]) && url[1] == L':' &&
      (url[2] == L'\\' || url[2] == L'/')) {
    std::wstring clean = url;
    std::replace(clean.begin(), clean.end(), L'\\', L'/');
    return L"file:///" + clean;
  }
  if (url.rfind(L"\\\\", 0) == 0) {
    return L"adenix://newtab";
  }
  return url;
}
} // namespace

class WebView2BrowserView : public IBrowserView {
public:
  WebView2BrowserView(ComPtr<ICoreWebView2Environment> env,
                      ComPtr<ICoreWebView2Controller> controller,
                      ComPtr<ICoreWebView2> webview)
      : env_(env), controller_(controller), webview_(webview) {
    if (controller_) {
      ComPtr<ICoreWebView2Controller3> ctrl3;
      if (SUCCEEDED(controller_.As(&ctrl3)) && ctrl3) {
        ctrl3->put_ShouldDetectMonitorScaleChanges(TRUE);
        ctrl3->put_BoundsMode(COREWEBVIEW2_BOUNDS_MODE_USE_RAW_PIXELS);
      }
    }
    RegisterEventHandlers();
  }

  ~WebView2BrowserView() override { Close(); }

  void Navigate(const std::wstring &url) override {
    LogDebug(L"Navigate requested: " + url);
    currentUrl_ = url;
    pendingNavUrl_ = url;
    UpdateDefaultBackgroundColor(url);
    if (webview_) {
      std::wstring navigable = ResolveUrlToNavigable(url);
      webview_->Navigate(navigable.c_str());
    }
  }

  void GoBack() override {
    if (webview_ && CanGoBack()) {
      webview_->GoBack();
    }
  }

  void GoForward() override {
    if (webview_ && CanGoForward()) {
      webview_->GoForward();
    }
  }

  void Reload() override {
    if (webview_) {
      if (isShowingErrorPage_ &&
          (currentUrl_.rfind(L"https://", 0) == 0 ||
           currentUrl_.rfind(L"http://", 0) == 0)) {
        Navigate(currentUrl_);
        return;
      }
      webview_->Reload();
    }
  }

  void ReloadBypassingCache() override {
    if (webview_) {
      if (isShowingErrorPage_ &&
          (currentUrl_.rfind(L"https://", 0) == 0 ||
           currentUrl_.rfind(L"http://", 0) == 0)) {
        Navigate(currentUrl_);
        return;
      }
      webview_->CallDevToolsProtocolMethod(L"Page.reload",
                                           L"{\"ignoreCache\":true}", nullptr);
    }
  }

  void Stop() override {
    if (webview_) {
      webview_->Stop();
    }
  }

  bool CanGoBack() const override {
    BOOL canGoBack = FALSE;
    if (webview_) {
      webview_->get_CanGoBack(&canGoBack);
    }
    return canGoBack == TRUE;
  }

  bool CanGoForward() const override {
    BOOL canGoForward = FALSE;
    if (webview_) {
      webview_->get_CanGoForward(&canGoForward);
    }
    return canGoForward == TRUE;
  }

  bool Suspend() override {
    if (!webview_ || isVisible_ || isSuspended_ || HasActiveNativeDownload())
      return false;
    SetLowMemoryTarget(true);
    Microsoft::WRL::ComPtr<ICoreWebView2_3> webview3;
    if (SUCCEEDED(webview_->QueryInterface(IID_PPV_ARGS(&webview3))) &&
        webview3) {
      auto alive = alive_;
      uint64_t expectedGen = ++suspendGen_;
      HRESULT hr = webview3->TrySuspend(
          Microsoft::WRL::Callback<ICoreWebView2TrySuspendCompletedHandler>(
              [this, alive, expectedGen](HRESULT hrCb, BOOL isSuccessful) -> HRESULT {
                if (alive && alive->load()) {
                  if (expectedGen != suspendGen_ || isVisible_) {
                    // Tab became visible while TrySuspend was in flight; undo immediately so it never blanks.
                    isSuspended_ = false;
                    SetLowMemoryTarget(false);
                    Microsoft::WRL::ComPtr<ICoreWebView2_3> wv3;
                    if (webview_ && SUCCEEDED(webview_.As(&wv3)) && wv3) {
                      wv3->Resume();
                    }
                    if (controller_ && isVisible_) {
                      controller_->put_IsVisible(TRUE);
                      controller_->NotifyParentWindowPositionChanged();
                    }
                  } else if (SUCCEEDED(hrCb) && isSuccessful) {
                    isSuspended_ = true;
                  } else {
                    SetLowMemoryTarget(false);
                  }
                }
                return S_OK;
              })
              .Get());
      return SUCCEEDED(hr);
    }
    return true;
  }

  bool Resume() override {
    if (!webview_)
      return false;
    ++suspendGen_;
    SetLowMemoryTarget(false);
    isSuspended_ = false;
    Microsoft::WRL::ComPtr<ICoreWebView2_3> webview3;
    if (SUCCEEDED(webview_->QueryInterface(IID_PPV_ARGS(&webview3))) &&
        webview3) {
      webview3->Resume();
    }
    if (isVisible_ && controller_) {
      controller_->put_IsVisible(TRUE);
      controller_->NotifyParentWindowPositionChanged();
    }
    return true;
  }

  bool IsSuspended() const override { return isSuspended_; }

  void SetLowMemoryTarget(bool low) override {
    if (!webview_)
      return;
    ComPtr<ICoreWebView2_19> webview19;
    if (SUCCEEDED(webview_.As(&webview19)) && webview19) {
      webview19->put_MemoryUsageTargetLevel(
          low ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW
              : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
    }
  }

  void SetMuted(bool muted) override {
    isMuted_ = muted;
    if (!webview_)
      return;
    ComPtr<ICoreWebView2_8> webview8;
    if (SUCCEEDED(webview_.As(&webview8)) && webview8) {
      webview8->put_IsMuted(muted ? TRUE : FALSE);
    }
  }

  bool IsMuted() const override {
    if (webview_) {
      ComPtr<ICoreWebView2_8> webview8;
      if (SUCCEEDED(webview_.As(&webview8)) && webview8) {
        BOOL muted = FALSE;
        if (SUCCEEDED(webview8->get_IsMuted(&muted))) {
          return muted == TRUE;
        }
      }
    }
    return isMuted_;
  }

  void SetBounds(const RECT &bounds) override {
    if (bounds.right > bounds.left && bounds.bottom > bounds.top) {
      lastBounds_ = bounds;
      if (controller_) {
        controller_->put_Bounds(bounds);
      }
    }
  }

  void SetVisible(bool visible) override {
    isVisible_ = visible;
    if (visible) {
      ++suspendGen_;
      isSuspended_ = false;
      SetLowMemoryTarget(false);
    }
    if (controller_) {
      if (visible && lastBounds_.right > lastBounds_.left &&
          lastBounds_.bottom > lastBounds_.top) {
        controller_->put_Bounds(lastBounds_);
      }
      controller_->put_IsVisible(visible ? TRUE : FALSE);
      if (visible) {
        ComPtr<ICoreWebView2Controller3> ctrl3;
        if (SUCCEEDED(controller_.As(&ctrl3)) && ctrl3) {
          ctrl3->put_ShouldDetectMonitorScaleChanges(TRUE);
        }
        controller_->NotifyParentWindowPositionChanged();
      }
    }
    if (webview_ && visible) {
      Microsoft::WRL::ComPtr<ICoreWebView2_3> webview3;
      if (SUCCEEDED(webview_->QueryInterface(IID_PPV_ARGS(&webview3))) &&
          webview3) {
        BOOL isSuspended = FALSE;
        if (SUCCEEDED(webview3->get_IsSuspended(&isSuspended)) && isSuspended) {
          webview3->Resume();
        }
      }
    } else if (webview_ && !visible) {
      SetLowMemoryTarget(!HasActiveNativeDownload());
    }
  }

  void ForceRepaint() override {
    if (!controller_ || !isVisible_) {
      return;
    }
    ComPtr<ICoreWebView2Controller3> ctrl3;
    if (SUCCEEDED(controller_.As(&ctrl3)) && ctrl3) {
      ctrl3->put_ShouldDetectMonitorScaleChanges(TRUE);
    }
    controller_->put_IsVisible(TRUE);
    RECT rc{};
    if (FAILED(controller_->get_Bounds(&rc)) ||
        rc.right <= rc.left || rc.bottom <= rc.top) {
      rc = lastBounds_;
    }
    // 1px width nudge + immediate restore forces WebView2/DComp to re-bind its swapchain
    // across cross-adapter monitor moves (e.g. Intel iGPU -> NVIDIA dGPU) or GPU resets.
    if (rc.right - rc.left > 2 && rc.bottom > rc.top) {
      RECT nudge = rc;
      nudge.right -= 1;
      controller_->put_Bounds(nudge);
      controller_->put_Bounds(rc);
      lastBounds_ = rc;
    }
    controller_->NotifyParentWindowPositionChanged();
    if (webview_) {
      ComPtr<ICoreWebView2_3> webview3;
      if (SUCCEEDED(webview_.As(&webview3)) && webview3) {
        BOOL isSuspended = FALSE;
        if (SUCCEEDED(webview3->get_IsSuspended(&isSuspended)) && isSuspended) {
          webview3->Resume();
        }
      }
    }
  }

  void NotifyParentPositionChanged() override {
    if (controller_) {
      controller_->NotifyParentWindowPositionChanged();
    }
  }

  void Close() override {
    if (alive_) {
      alive_->store(false);
    }
    for (auto &dc : downloadCleanupCallbacks_) {
      if (dc) {
        dc();
      }
    }
    downloadCleanupCallbacks_.clear();
    for (auto &ft : framePermissionTokens_) {
      if (ft.first && ft.second.value) {
        ft.first->remove_PermissionRequested(ft.second);
        ft.second.value = 0;
      }
    }
    framePermissionTokens_.clear();
    for (auto &fdt : frameDestroyedTokens_) {
      if (fdt.first && fdt.second.value) {
        fdt.first->remove_Destroyed(fdt.second);
        fdt.second.value = 0;
      }
    }
    frameDestroyedTokens_.clear();
    if (webview_) {
      if (tokenWebResourceRequested_.value) {
        webview_->remove_WebResourceRequested(tokenWebResourceRequested_);
        tokenWebResourceRequested_.value = 0;
      }
      if (tokenWebMessageReceived_.value) {
        webview_->remove_WebMessageReceived(tokenWebMessageReceived_);
        tokenWebMessageReceived_.value = 0;
      }
      if (tokenSourceChanged_.value) {
        webview_->remove_SourceChanged(tokenSourceChanged_);
        tokenSourceChanged_.value = 0;
      }
      if (tokenNavigationStarting_.value) {
        webview_->remove_NavigationStarting(tokenNavigationStarting_);
        tokenNavigationStarting_.value = 0;
      }
      if (tokenNavigationCompleted_.value) {
        webview_->remove_NavigationCompleted(tokenNavigationCompleted_);
        tokenNavigationCompleted_.value = 0;
      }
      if (tokenTitleChanged_.value) {
        webview_->remove_DocumentTitleChanged(tokenTitleChanged_);
        tokenTitleChanged_.value = 0;
      }
      if (tokenNewWindowRequested_.value) {
        webview_->remove_NewWindowRequested(tokenNewWindowRequested_);
        tokenNewWindowRequested_.value = 0;
      }
      if (tokenProcessFailed_.value) {
        webview_->remove_ProcessFailed(tokenProcessFailed_);
        tokenProcessFailed_.value = 0;
      }
      if (tokenFullScreenChanged_.value) {
        webview_->remove_ContainsFullScreenElementChanged(tokenFullScreenChanged_);
        tokenFullScreenChanged_.value = 0;
      }
      if (tokenPermissionRequested_.value) {
        webview_->remove_PermissionRequested(tokenPermissionRequested_);
        tokenPermissionRequested_.value = 0;
      }
      if (tokenWindowCloseRequested_.value) {
        webview_->remove_WindowCloseRequested(tokenWindowCloseRequested_);
        tokenWindowCloseRequested_.value = 0;
      }

      ComPtr<ICoreWebView2_4> v4;
      if (SUCCEEDED(webview_.As(&v4)) && v4) {
        if (tokenDownloadStarting_.value) {
          v4->remove_DownloadStarting(tokenDownloadStarting_);
          tokenDownloadStarting_.value = 0;
        }
        if (tokenFrameCreated_.value) {
          v4->remove_FrameCreated(tokenFrameCreated_);
          tokenFrameCreated_.value = 0;
        }
      }
      if (activeNativeDownloadCount_) {
        activeNativeDownloadCount_->store(0);
      }
      ComPtr<ICoreWebView2_8> v8;
      if (SUCCEEDED(webview_.As(&v8)) && v8 && tokenAudioChanged_.value) {
        v8->remove_IsDocumentPlayingAudioChanged(tokenAudioChanged_);
        tokenAudioChanged_.value = 0;
      }
      ComPtr<ICoreWebView2_9> v9;
      if (SUCCEEDED(webview_.As(&v9)) && v9 && tokenDefaultDownloadDialog_.value) {
        v9->remove_IsDefaultDownloadDialogOpenChanged(tokenDefaultDownloadDialog_);
        tokenDefaultDownloadDialog_.value = 0;
      }
      ComPtr<ICoreWebView2_10> v10;
      if (SUCCEEDED(webview_.As(&v10)) && v10 &&
          tokenBasicAuthRequested_.value) {
        v10->remove_BasicAuthenticationRequested(tokenBasicAuthRequested_);
        tokenBasicAuthRequested_.value = 0;
      }
      ComPtr<ICoreWebView2_11> v11;
      if (SUCCEEDED(webview_.As(&v11)) && v11 &&
          tokenContextMenuRequested_.value) {
        v11->remove_ContextMenuRequested(tokenContextMenuRequested_);
        tokenContextMenuRequested_.value = 0;
      }
      ComPtr<ICoreWebView2_12> v12;
      if (SUCCEEDED(webview_.As(&v12)) && v12 && tokenStatusBarChanged_.value) {
        v12->remove_StatusBarTextChanged(tokenStatusBarChanged_);
        tokenStatusBarChanged_.value = 0;
      }
      ComPtr<ICoreWebView2_14> v14;
      if (SUCCEEDED(webview_.As(&v14)) && v14 && tokenServerCertError_.value) {
        v14->remove_ServerCertificateErrorDetected(tokenServerCertError_);
        tokenServerCertError_.value = 0;
      }
      ComPtr<ICoreWebView2_15> v15;
      if (SUCCEEDED(webview_.As(&v15)) && v15 && tokenFaviconChanged_.value) {
        v15->remove_FaviconChanged(tokenFaviconChanged_);
        tokenFaviconChanged_.value = 0;
      }
      if (deleteProfileOnClose_) {
        ComPtr<ICoreWebView2_13> v13;
        if (SUCCEEDED(webview_.As(&v13)) && v13) {
          ComPtr<ICoreWebView2Profile> prof;
          if (SUCCEEDED(v13->get_Profile(&prof)) && prof) {
            ComPtr<ICoreWebView2Profile8> prof8;
            if (SUCCEEDED(prof.As(&prof8)) && prof8) {
              prof8->Delete();
            }
          }
        }
      }
    }
    if (controller_) {
      if (tokenAcceleratorKey_.value) {
        controller_->remove_AcceleratorKeyPressed(tokenAcceleratorKey_);
        tokenAcceleratorKey_.value = 0;
      }
      if (tokenZoomFactorChanged_.value) {
        controller_->remove_ZoomFactorChanged(tokenZoomFactorChanged_);
        tokenZoomFactorChanged_.value = 0;
      }
      controller_->Close();
      controller_ = nullptr;
    }
    webview_ = nullptr;
    env_ = nullptr;

    // Break any shared_ptr cycles captured inside host callbacks immediately on
    // Close()
    onNavigationStarting_ = nullptr;
    onNavigationCompleted_ = nullptr;
    onTitleChanged_ = nullptr;
    onSourceChanged_ = nullptr;
    onLoadingChanged_ = nullptr;
    onFaviconReceived_ = nullptr;
    onTrackerBlocked_ = nullptr;
    onAcceleratorKey_ = nullptr;
    onDownloadStarting_ = nullptr;
    onDownloadStartingWithContext_ = nullptr;
    onDownloadUpdated_ = nullptr;
    onWebMessageReceived_ = nullptr;
    onCreatePopupTab_ = nullptr;
    onNewWindowRequested_ = nullptr;
    onOpenLinkInNewTab_ = nullptr;
    onOpenLinkInNewWindow_ = nullptr;
    onOpenLinkInNewPrivateWindow_ = nullptr;
    onFullScreenChanged_ = nullptr;
    onAudioStateChanged_ = nullptr;
    onTranslatePage_ = nullptr;
    onZoomChanged_ = nullptr;
    onPermissionRequested_ = nullptr;
    onBasicAuthenticationRequested_ = nullptr;
    onStatusBarTextChanged_ = nullptr;
    onWindowCloseRequested_ = nullptr;
  }

  // Shields & Privacy controls
  void SetShieldsEnabled(bool enabled) override {
    shieldsEnabled_ = enabled;
    if (webview_) {
      std::wstring script = enabled ? L"window.__ADENIX_SHIELDS_ON__ = true;"
                                    : L"window.__ADENIX_SHIELDS_ON__ = false;";
      webview_->ExecuteScript(script.c_str(), nullptr);
    }
  }

  bool IsShieldsEnabled() const override { return shieldsEnabled_; }

  void
  SetOnTrackerBlocked(std::function<void(const std::wstring &)> cb) override {
    onTrackerBlocked_ = cb;
  }

  void
  SetOnAcceleratorKey(std::function<bool(UINT, bool, bool, bool)> cb) override {
    onAcceleratorKey_ = cb;
  }

  void SetOnDownloadStarting(
      std::function<bool(const std::wstring &, const std::wstring &)> cb)
      override {
    onDownloadStarting_ = cb;
  }

  void SetOnDownloadStartingWithContext(
      std::function<bool(const std::wstring &, const std::wstring &,
                         const std::wstring &, const std::wstring &,
                         const std::wstring &)> cb) override {
    onDownloadStartingWithContext_ = cb;
  }

  void
  SetOnDownloadUpdated(std::function<void(uint64_t, bool, bool)> cb) override {
    onDownloadUpdated_ = cb;
  }

  void SetOnWebMessageReceived(
      std::function<void(const std::wstring &)> cb) override {
    onWebMessageReceived_ = cb;
  }

  void PostWebMessageJson(const std::wstring &messageJson) override {
    if (webview_) {
      HRESULT hr = webview_->PostWebMessageAsJson(messageJson.c_str());
      if (FAILED(hr)) {
        LogDebug(L"PostWebMessageAsJson failed: hr=" + std::to_wstring(hr));
      }
    }
  }

  ComPtr<ICoreWebView2Profile7> GetProfile7() const {
    if (!webview_)
      return nullptr;
    ComPtr<ICoreWebView2_13> webview13;
    if (FAILED(webview_.As(&webview13)) || !webview13)
      return nullptr;
    ComPtr<ICoreWebView2Profile> profile;
    if (FAILED(webview13->get_Profile(&profile)) || !profile)
      return nullptr;
    ComPtr<ICoreWebView2Profile7> profile7;
    if (FAILED(profile.As(&profile7)) || !profile7)
      return nullptr;
    return profile7;
  }

  void AddExtension(const std::wstring &folderPath,
                    std::function<void(bool success, const std::wstring &extId,
                                       const std::wstring &extName,
                                       const std::wstring &error)>
                        callback) override {
    auto profile7 = GetProfile7();
    if (!profile7) {
      if (callback)
        callback(false, L"", L"",
                 L"WebView2 profile does not support browser extensions.");
      return;
    }
    HRESULT hr = profile7->AddBrowserExtension(
        folderPath.c_str(),
        Callback<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler>(
            [callback](HRESULT errorCode,
                       ICoreWebView2BrowserExtension *extension) -> HRESULT {
              if (SUCCEEDED(errorCode) && extension) {
                LPWSTR rawId = nullptr;
                LPWSTR rawName = nullptr;
                std::wstring id, name;
                if (SUCCEEDED(extension->get_Id(&rawId)) && rawId) {
                  id = rawId;
                  CoTaskMemFree(rawId);
                }
                if (SUCCEEDED(extension->get_Name(&rawName)) && rawName) {
                  name = rawName;
                  CoTaskMemFree(rawName);
                }
                if (callback)
                  callback(true, id, name, L"");
              } else {
                std::wostringstream oss;
                oss << L"Gagal memasang ekstensi (HRESULT 0x" << std::hex
                    << errorCode << L")";
                if (callback)
                  callback(false, L"", L"", oss.str());
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr)) {
      std::wostringstream oss;
      oss << L"AddBrowserExtension call failed (0x" << std::hex << hr << L")";
      if (callback)
        callback(false, L"", L"", oss.str());
    }
  }

  void GetExtensions(
      std::function<void(bool success,
                         const std::vector<BrowserExtensionItem> &extensions)>
          callback) override {
    auto profile7 = GetProfile7();
    std::wstring profDirW;
    if (auto pBase = profile7) {
      PWSTR pPath = nullptr;
      if (SUCCEEDED(pBase->get_ProfilePath(&pPath)) && pPath) {
        profDirW = pPath;
        CoTaskMemFree(pPath);
      }
    }
    if (!profile7) {
      if (callback)
        callback(false, {});
      return;
    }
    HRESULT hr = profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [callback, profDirW](HRESULT errorCode,
                                 ICoreWebView2BrowserExtensionList *list) -> HRESULT {
              auto extractManifestMeta = [](const std::filesystem::path &manifestPath,
                                            std::wstring &outPopup,
                                            std::wstring &outIcon) {
                std::ifstream ifs(manifestPath, std::ios::binary);
                if (!ifs.is_open()) return;
                std::string json((std::istreambuf_iterator<char>(ifs)),
                                 std::istreambuf_iterator<char>());
                auto readJsonStringAt = [&json](size_t pos, std::string &out) -> bool {
                  while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
                  if (pos >= json.size() || json[pos] != '"') return false;
                  ++pos;
                  out.clear();
                  while (pos < json.size()) {
                    char ch = json[pos++];
                    if (ch == '"') return true;
                    if (ch == '\\' && pos < json.size()) {
                      char esc = json[pos++];
                      switch (esc) {
                        case '"': out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/': out.push_back('/'); break;
                        case 'n': out.push_back('\n'); break;
                        case 'r': out.push_back('\r'); break;
                        case 't': out.push_back('\t'); break;
                        default: out.push_back(esc); break;
                      }
                    } else {
                      out.push_back(ch);
                    }
                  }
                  return false;
                };
                auto findObjectBlock = [&json](const char *objKey, size_t &outStart, size_t &outEnd) -> bool {
                  std::string needle = std::string("\"") + objKey + "\"";
                  size_t p = json.find(needle);
                  while (p != std::string::npos) {
                    size_t colon = p + needle.size();
                    while (colon < json.size() && (json[colon] == ' ' || json[colon] == '\t' || json[colon] == '\r' || json[colon] == '\n')) ++colon;
                    if (colon < json.size() && json[colon] == ':') {
                      size_t brace = colon + 1;
                      while (brace < json.size() && (json[brace] == ' ' || json[brace] == '\t' || json[brace] == '\r' || json[brace] == '\n')) ++brace;
                      if (brace < json.size() && json[brace] == '{') {
                        int depth = 0;
                        bool inStr = false;
                        for (size_t i = brace; i < json.size(); ++i) {
                          char c = json[i];
                          if (inStr) {
                            if (c == '\\') { ++i; continue; }
                            if (c == '"') inStr = false;
                          } else {
                            if (c == '"') inStr = true;
                            else if (c == '{') ++depth;
                            else if (c == '}') {
                              --depth;
                              if (depth == 0) {
                                outStart = brace;
                                outEnd = i + 1;
                                return true;
                              }
                            }
                          }
                        }
                      }
                    }
                    p = json.find(needle, p + needle.size());
                  }
                  return false;
                };
                auto readKeyInRange = [&json, &readJsonStringAt](const char *key, size_t from, size_t to) -> std::string {
                  std::string needle = std::string("\"") + key + "\"";
                  size_t p = json.find(needle, from);
                  while (p != std::string::npos && p < to) {
                    size_t colon = p + needle.size();
                    while (colon < to && (json[colon] == ' ' || json[colon] == '\t' || json[colon] == '\r' || json[colon] == '\n')) ++colon;
                    if (colon < to && json[colon] == ':') {
                      std::string val;
                      if (readJsonStringAt(colon + 1, val)) return val;
                    }
                    p = json.find(needle, p + needle.size());
                  }
                  return "";
                };
                auto cleanRel = [](std::string rel) -> std::wstring {
                  while (!rel.empty() && (rel.front() == '/' || rel.front() == '\\')) rel.erase(rel.begin());
                  for (char &c : rel) { if (c == '\\') c = '/'; }
                  if (rel.empty()) return L"";
                  int len = MultiByteToWideChar(CP_UTF8, 0, rel.c_str(), static_cast<int>(rel.size()), nullptr, 0);
                  if (len <= 0) return L"";
                  std::wstring w(len, 0);
                  MultiByteToWideChar(CP_UTF8, 0, rel.c_str(), static_cast<int>(rel.size()), w.data(), len);
                  return w;
                };

                size_t bs = 0, be = 0;
                std::string pop;
                for (const char *actionObj : {"action", "browser_action", "page_action"}) {
                  if (findObjectBlock(actionObj, bs, be)) {
                    pop = readKeyInRange("default_popup", bs, be);
                    if (!pop.empty()) break;
                  }
                }
                if (pop.empty() && findObjectBlock("side_panel", bs, be)) {
                  pop = readKeyInRange("default_path", bs, be);
                }
                if (pop.empty() && findObjectBlock("options_ui", bs, be)) {
                  pop = readKeyInRange("page", bs, be);
                }
                if (pop.empty()) {
                  pop = readKeyInRange("options_page", 0, json.size());
                }
                if (pop.empty()) {
                  std::filesystem::path extDir = manifestPath.parent_path();
                  std::error_code fEc;
                  const char *candidates[] = {
                    "ui/popup/index.html", "popup.html", "ui/popup.html",
                    "sidepanel.html", "side_panel.html", "panel.html",
                    "options.html", "settings.html", "index.html"
                  };
                  for (const char *cand : candidates) {
                    if (std::filesystem::exists(extDir / cand, fEc) && !fEc) {
                      pop = cand;
                      break;
                    }
                  }
                }
                if (!pop.empty()) {
                  outPopup = cleanRel(pop);
                }

                size_t iconStart = 0, iconEnd = json.size();
                if (!findObjectBlock("icons", iconStart, iconEnd)) {
                  iconStart = 0;
                  iconEnd = json.size();
                }
                for (const char *sz : {"128", "64", "48", "32", "16"}) {
                  std::string ic = readKeyInRange(sz, iconStart, iconEnd);
                  if (!ic.empty() && (ic.find(".png") != std::string::npos ||
                                      ic.find(".svg") != std::string::npos ||
                                      ic.find(".webp") != std::string::npos ||
                                      ic.find(".ico") != std::string::npos)) {
                    outIcon = cleanRel(ic);
                    break;
                  }
                }
              };
              if (SUCCEEDED(errorCode) && list) {
                UINT count = 0;
                list->get_Count(&count);
                std::vector<BrowserExtensionItem> items;
                for (UINT i = 0; i < count; ++i) {
                  ComPtr<ICoreWebView2BrowserExtension> ext;
                  if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                    LPWSTR rawId = nullptr;
                    LPWSTR rawName = nullptr;
                    BOOL isEnabled = FALSE;
                    std::wstring id, name;
                    if (SUCCEEDED(ext->get_Id(&rawId)) && rawId) {
                      id = rawId;
                      CoTaskMemFree(rawId);
                    }
                    if (SUCCEEDED(ext->get_Name(&rawName)) && rawName) {
                      name = rawName;
                      CoTaskMemFree(rawName);
                    }
                    ext->get_IsEnabled(&isEnabled);
                    std::wstring popupRel, iconRel;
                    if (!profDirW.empty() && !id.empty()) {
                      std::filesystem::path extBase = std::filesystem::path(profDirW) / "Extensions" / id;
                      std::error_code ec;
                      if (std::filesystem::exists(extBase, ec) && !ec) {
                        std::filesystem::path mDirect = extBase / "manifest.json";
                        if (std::filesystem::exists(mDirect, ec)) {
                          extractManifestMeta(mDirect, popupRel, iconRel);
                        } else {
                          for (const auto &verEntry : std::filesystem::directory_iterator(extBase, ec)) {
                            if (verEntry.is_directory(ec)) {
                              std::filesystem::path mVer = verEntry.path() / "manifest.json";
                              if (std::filesystem::exists(mVer, ec)) {
                                extractManifestMeta(mVer, popupRel, iconRel);
                                break;
                              }
                            }
                          }
                        }
                      }
                    }
                    std::wstring popupUrl = popupRel.empty()
                        ? L""
                        : (L"chrome-extension://" + id + L"/" + popupRel);
                    std::wstring iconUrl = iconRel.empty()
                        ? L""
                        : (L"chrome-extension://" + id + L"/" + iconRel);
                    items.push_back(
                        {id, name, isEnabled == TRUE, popupUrl, iconUrl});
                  }
                }
                if (callback)
                  callback(true, items);
              } else {
                if (callback)
                  callback(false, {});
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr)) {
      if (callback)
        callback(false, {});
    }
  }

  void
  SetExtensionEnabled(const std::wstring &extId, bool enabled,
                      std::function<void(bool success)> callback) override {
    auto profile7 = GetProfile7();
    if (!profile7) {
      if (callback)
        callback(false);
      return;
    }
    HRESULT hr = profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [extId, enabled,
             callback](HRESULT errorCode,
                       ICoreWebView2BrowserExtensionList *list) -> HRESULT {
              if (SUCCEEDED(errorCode) && list) {
                UINT count = 0;
                list->get_Count(&count);
                std::wstring extIdLower = extId;
                std::transform(extIdLower.begin(), extIdLower.end(),
                               extIdLower.begin(), ::towlower);
                for (UINT i = 0; i < count; ++i) {
                  ComPtr<ICoreWebView2BrowserExtension> ext;
                  if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                    LPWSTR rawId = nullptr;
                    LPWSTR rawName = nullptr;
                    std::wstring id, name;
                    if (SUCCEEDED(ext->get_Id(&rawId)) && rawId) {
                      id = rawId;
                      CoTaskMemFree(rawId);
                    }
                    if (SUCCEEDED(ext->get_Name(&rawName)) && rawName) {
                      name = rawName;
                      CoTaskMemFree(rawName);
                    }
                    std::wstring idLower = id;
                    std::transform(idLower.begin(), idLower.end(),
                                   idLower.begin(), ::towlower);
                    if (id == extId || idLower == extIdLower ||
                        (!name.empty() && name == extId)) {
                      HRESULT hrEn = ext->Enable(
                          enabled ? TRUE : FALSE,
                          Callback<
                              ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                              [callback](HRESULT hrEnable) -> HRESULT {
                                if (callback)
                                  callback(SUCCEEDED(hrEnable));
                                return S_OK;
                              })
                              .Get());
                      if (FAILED(hrEn) && callback) {
                        callback(false);
                      }
                      return S_OK;
                    }
                  }
                }
              }
              if (callback)
                callback(false);
              return S_OK;
            })
            .Get());
    if (FAILED(hr)) {
      if (callback)
        callback(false);
    }
  }

  void RemoveExtension(const std::wstring &extId,
                       std::function<void(bool success)> callback) override {
    auto profile7 = GetProfile7();
    if (!profile7) {
      if (callback)
        callback(false);
      return;
    }
    HRESULT hr = profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [extId,
             callback](HRESULT errorCode,
                       ICoreWebView2BrowserExtensionList *list) -> HRESULT {
              if (SUCCEEDED(errorCode) && list) {
                UINT count = 0;
                list->get_Count(&count);
                std::wstring extIdLower = extId;
                std::transform(extIdLower.begin(), extIdLower.end(),
                               extIdLower.begin(), ::towlower);
                for (UINT i = 0; i < count; ++i) {
                  ComPtr<ICoreWebView2BrowserExtension> ext;
                  if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                    LPWSTR rawId = nullptr;
                    LPWSTR rawName = nullptr;
                    std::wstring id, name;
                    if (SUCCEEDED(ext->get_Id(&rawId)) && rawId) {
                      id = rawId;
                      CoTaskMemFree(rawId);
                    }
                    if (SUCCEEDED(ext->get_Name(&rawName)) && rawName) {
                      name = rawName;
                      CoTaskMemFree(rawName);
                    }
                    std::wstring idLower = id;
                    std::transform(idLower.begin(), idLower.end(),
                                   idLower.begin(), ::towlower);
                    if (id == extId || idLower == extIdLower ||
                        (!name.empty() && name == extId)) {
                      HRESULT hrRm = ext->Remove(
                          Callback<
                              ICoreWebView2BrowserExtensionRemoveCompletedHandler>(
                              [callback](HRESULT hrRemove) -> HRESULT {
                                if (callback)
                                  callback(SUCCEEDED(hrRemove));
                                return S_OK;
                              })
                              .Get());
                      if (FAILED(hrRm) && callback) {
                        callback(false);
                      }
                      return S_OK;
                    }
                  }
                }
              }
              if (callback)
                callback(false);
              return S_OK;
            })
            .Get());
    if (FAILED(hr)) {
      if (callback)
        callback(false);
    }
  }

  void Focus() override {
    if (controller_) {
      controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
  }

  static constexpr double ZOOM_LEVELS[] = {0.25, 0.33, 0.50, 0.67, 0.75, 0.80,
                                           0.90, 1.00, 1.10, 1.25, 1.50, 1.75,
                                           2.00, 2.50, 3.00, 4.00, 5.00};
  static constexpr size_t NUM_ZOOM_LEVELS =
      sizeof(ZOOM_LEVELS) / sizeof(ZOOM_LEVELS[0]);

  void ZoomIn() override {
    if (controller_) {
      double current = 1.0;
      if (SUCCEEDED(controller_->get_ZoomFactor(&current))) {
        double target = 5.0;
        for (size_t i = 0; i < NUM_ZOOM_LEVELS; ++i) {
          if (ZOOM_LEVELS[i] > current + 0.015) {
            target = ZOOM_LEVELS[i];
            break;
          }
        }
        controller_->put_ZoomFactor(target);
      }
    }
  }

  void ZoomOut() override {
    if (controller_) {
      double current = 1.0;
      if (SUCCEEDED(controller_->get_ZoomFactor(&current))) {
        double target = 0.25;
        for (int i = static_cast<int>(NUM_ZOOM_LEVELS) - 1; i >= 0; --i) {
          if (ZOOM_LEVELS[i] < current - 0.015) {
            target = ZOOM_LEVELS[i];
            break;
          }
        }
        controller_->put_ZoomFactor(target);
      }
    }
  }

  void ResetZoom() override {
    if (controller_) {
      controller_->put_ZoomFactor(1.0);
    }
  }

  void SetZoomFactor(double factor) override {
    if (controller_) {
      double clamped = (std::max)(0.25, (std::min)(5.0, factor));
      controller_->put_ZoomFactor(clamped);
    }
  }

  double GetZoomFactor() const override {
    double factor = 1.0;
    if (controller_) {
      controller_->get_ZoomFactor(&factor);
    }
    return factor;
  }

  void SetOnZoomChanged(std::function<void(double factor)> callback) override {
    onZoomChanged_ = std::move(callback);
  }

  void OpenDevTools() override {
    if (webview_) {
      webview_->OpenDevToolsWindow();
    }
  }

  void ShowPrintUI() override {
    if (!webview_)
      return;
    ComPtr<ICoreWebView2_16> webview16;
    if (SUCCEEDED(webview_.As(&webview16)) && webview16) {
      if (SUCCEEDED(
              webview16->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER))) {
        return;
      }
    }
    ExecuteScript(L"window.print();", nullptr);
  }

  void ShowSaveAsUI() override {
    if (!webview_)
      return;
    ComPtr<ICoreWebView2_25> webview25;
    if (SUCCEEDED(webview_.As(&webview25)) && webview25) {
      if (SUCCEEDED(webview25->ShowSaveAsUI(nullptr))) {
        return;
      }
    }
    ExecuteScript(
        L"(function(){ try { const a = document.createElement('a'); a.href = "
        L"window.location.href; a.download = (document.title || 'page') + "
        L"'.html'; document.body.appendChild(a); a.click(); a.remove(); } "
        L"catch(e){} })()",
        nullptr);
  }

  static bool IsLikelyPdfUrl(const std::wstring &url) {
    if (url.empty()) return false;
    std::wstring low = url;
    size_t q = low.find_first_of(L"?#");
    if (q != std::wstring::npos) low.resize(q);
    for (auto &c : low) c = static_cast<wchar_t>(::towlower(c));
    return low.size() >= 4 && low.compare(low.size() - 4, 4, L".pdf") == 0;
  }

  void SyncPdfAcceleratorMode(bool isPdf) {
    isPdfDocument_ = isPdf;
    if (!webview_) return;
    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
      ComPtr<ICoreWebView2Settings3> settings3;
      if (SUCCEEDED(settings.As(&settings3)) && settings3) {
        // Re-enable built-in WebView2 accelerator keys on PDF documents so Chromium's
        // native PDF viewer Find bar (Ctrl+F / F3 / Ctrl+G) works natively.
        settings3->put_AreBrowserAcceleratorKeysEnabled(isPdf ? TRUE : FALSE);
      }
    }
  }

  void ShowFindInPage() override {
    if (!webview_)
      return;
    if (isPdfDocument_ || IsLikelyPdfUrl(currentUrl_)) {
      // Focus the PDF viewer and post Ctrl+F so Edge's built-in PDF viewer Find bar opens
      if (controller_) {
        controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
      }
      SyncPdfAcceleratorMode(true);
      HWND hwndFocus = GetFocus();
      if (hwndFocus && IsWindow(hwndFocus)) {
        BYTE kbState[256] = {};
        if (GetKeyboardState(kbState)) {
          kbState[VK_CONTROL] |= 0x80;
          SetKeyboardState(kbState);
          PostMessageW(hwndFocus, WM_KEYDOWN, 'F', 0x00210001);
          PostMessageW(hwndFocus, WM_KEYUP, 'F', 0xC0210001);
          kbState[VK_CONTROL] &= static_cast<BYTE>(~0x80);
          SetKeyboardState(kbState);
        }
      }
      return;
    }
    const wchar_t *findBarScript = LR"JS((function() {
            const existing = document.getElementById('__adenix_find_bar__');
            if (existing) {
                const inp = document.getElementById('__adenix_find_input__');
                if (inp) { inp.focus(); inp.select(); }
                return;
            }
            const bar = document.createElement('div');
            bar.id = '__adenix_find_bar__';
            bar.style.cssText = 'position:fixed;top:12px;right:18px;z-index:2147483647;display:flex;align-items:center;gap:6px;background:#161923;color:#f8fafc;border:1px solid #334155;border-radius:10px;padding:6px 10px;box-shadow:0 10px 28px rgba(0,0,0,0.45);font-family:Segoe UI,system-ui,sans-serif;font-size:13px;';
            const inp = document.createElement('input');
            inp.id = '__adenix_find_input__';
            inp.type = 'text';
            inp.placeholder = 'Cari di halaman...';
            inp.autocomplete = 'off';
            inp.spellcheck = false;
            inp.style.cssText = 'background:#0f1117;color:#f8fafc;border:1px solid #334155;border-radius:6px;padding:4px 8px;width:190px;outline:none;font-size:13px;';
            const cntEl = document.createElement('span');
            cntEl.id = '__adenix_find_count__';
            cntEl.textContent = '0/0';
            cntEl.style.cssText = 'color:#94a3b8;font-size:12px;min-width:44px;text-align:center;user-select:none;';
            const caseBtn = document.createElement('button');
            caseBtn.id = '__adenix_find_case__';
            caseBtn.type = 'button';
            caseBtn.title = 'Cocokkan Huruf Besar/Kecil (Aa)';
            caseBtn.textContent = 'Aa';
            caseBtn.style.cssText = 'background:transparent;color:#94a3b8;border:1px solid transparent;border-radius:5px;padding:3px 6px;cursor:pointer;font-weight:700;font-size:12px;';
            const prevBtn = document.createElement('button');
            prevBtn.id = '__adenix_find_prev__';
            prevBtn.type = 'button';
            prevBtn.title = 'Sebelumnya (Shift+Enter)';
            prevBtn.textContent = '\u25B2';
            prevBtn.style.cssText = 'background:#1e293b;color:#f8fafc;border:none;border-radius:5px;padding:4px 8px;cursor:pointer;';
            const nextBtn = document.createElement('button');
            nextBtn.id = '__adenix_find_next__';
            nextBtn.type = 'button';
            nextBtn.title = 'Berikutnya (Enter)';
            nextBtn.textContent = '\u25BC';
            nextBtn.style.cssText = 'background:#1e293b;color:#f8fafc;border:none;border-radius:5px;padding:4px 8px;cursor:pointer;';
            const closeBtn = document.createElement('button');
            closeBtn.id = '__adenix_find_close__';
            closeBtn.type = 'button';
            closeBtn.title = 'Tutup (Esc)';
            closeBtn.textContent = '\u2715';
            closeBtn.style.cssText = 'background:transparent;color:#94a3b8;border:none;border-radius:5px;padding:4px 6px;cursor:pointer;font-size:14px;';
            bar.appendChild(inp);
            bar.appendChild(cntEl);
            bar.appendChild(caseBtn);
            bar.appendChild(prevBtn);
            bar.appendChild(nextBtn);
            bar.appendChild(closeBtn);
            (document.body || document.documentElement).appendChild(bar);

            const hasCssHl = (typeof CSS !== 'undefined' && CSS.highlights && typeof Highlight === 'function');
            let styleEl = document.getElementById('__adenix_find_style__');
            if (hasCssHl && !styleEl) {
                styleEl = document.createElement('style');
                styleEl.id = '__adenix_find_style__';
                styleEl.textContent = '::highlight(adenix-find-all){background-color:rgba(251,191,36,0.42);color:#0f172a;}::highlight(adenix-find-active){background-color:rgba(59,130,246,0.82);color:#ffffff;}';
                (document.head || document.documentElement).appendChild(styleEl);
            }

            let matchCase = false;
            let matches = [];
            let activeIdx = -1;
            let lastQuery = '';
            const SKIP_TAGS = { SCRIPT: 1, STYLE: 1, NOSCRIPT: 1, TEXTAREA: 1, INPUT: 1, SELECT: 1, OPTION: 1 };

            const clearHighlights = () => {
                if (hasCssHl) {
                    try { CSS.highlights.delete('adenix-find-all'); CSS.highlights.delete('adenix-find-active'); } catch(e){}
                }
            };
            const collectMatches = (q) => {
                const out = [];
                if (!q || !document.body) return out;
                const needle = matchCase ? q : q.toLowerCase();
                const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT, null);
                let node;
                while ((node = walker.nextNode())) {
                    const pe = node.parentElement;
                    if (!pe || bar.contains(pe) || SKIP_TAGS[pe.tagName]) continue;
                    const style = pe.offsetParent === null && pe.tagName !== 'BODY' ? window.getComputedStyle(pe) : null;
                    if (style && (style.display === 'none' || style.visibility === 'hidden')) continue;
                    const raw = node.nodeValue || '';
                    if (!raw) continue;
                    const hay = matchCase ? raw : raw.toLowerCase();
                    let pos = 0;
                    while ((pos = hay.indexOf(needle, pos)) !== -1) {
                        const rng = document.createRange();
                        rng.setStart(node, pos);
                        rng.setEnd(node, pos + needle.length);
                        out.push(rng);
                        pos += needle.length;
                        if (out.length >= 2000) return out;
                    }
                }
                return out;
            };
            const paintActive = (shouldScroll) => {
                if (!matches.length) {
                    clearHighlights();
                    cntEl.textContent = '0/0';
                    cntEl.style.color = inp.value ? '#f87171' : '#94a3b8';
                    return;
                }
                if (activeIdx < 0 || activeIdx >= matches.length) activeIdx = 0;
                if (hasCssHl) {
                    try {
                        CSS.highlights.set('adenix-find-all', new Highlight(...matches));
                        CSS.highlights.set('adenix-find-active', new Highlight(matches[activeIdx]));
                    } catch(e){}
                }
                if (shouldScroll) {
                    const rng = matches[activeIdx];
                    const el = rng.startContainer && rng.startContainer.nodeType === 3 ? rng.startContainer.parentElement : rng.startContainer;
                    if (el && el.scrollIntoView) {
                        el.scrollIntoView({ block: 'center', inline: 'nearest', behavior: 'instant' });
                    }
                }
                cntEl.textContent = `${activeIdx + 1}/${matches.length}`;
                cntEl.style.color = '#38bdf8';
            };
            const runSearch = (step, forceRescan) => {
                const q = inp.value;
                const hadFocus = (document.activeElement === inp);
                const sStart = hadFocus ? inp.selectionStart : null;
                const sEnd = hadFocus ? inp.selectionEnd : null;
                if (!q) {
                    matches = [];
                    activeIdx = -1;
                    lastQuery = '';
                    clearHighlights();
                    cntEl.textContent = '0/0';
                    cntEl.style.color = '#94a3b8';
                    return;
                }
                if (hasCssHl) {
                    if (forceRescan || q !== lastQuery) {
                        lastQuery = q;
                        matches = collectMatches(q);
                        activeIdx = matches.length ? 0 : -1;
                    } else if (matches.length && step !== 0) {
                        activeIdx = (activeIdx + step + matches.length) % matches.length;
                    }
                    paintActive(true);
                } else {
                    const total = collectMatches(q).length;
                    if (!total) {
                        cntEl.textContent = '0/0';
                        cntEl.style.color = '#f87171';
                        return;
                    }
                    const found = window.find(q, matchCase, step < 0, true, false, true, false);
                    if (forceRescan || q !== lastQuery) { lastQuery = q; activeIdx = found ? 0 : -1; }
                    else if (found) activeIdx = (activeIdx + (step < 0 ? -1 : 1) + total) % total;
                    cntEl.textContent = `${Math.max(activeIdx + 1, 1)}/${total}`;
                    cntEl.style.color = '#38bdf8';
                    if (hadFocus) {
                        inp.focus();
                        try { if (sStart !== null && sEnd !== null) inp.setSelectionRange(sStart, sEnd); } catch(e){}
                    }
                }
            };
            const closeBar = () => {
                clearHighlights();
                if (styleEl) { try { styleEl.remove(); } catch(e){} }
                document.removeEventListener('keydown', onDocEsc, true);
                bar.remove();
            };
            const onDocEsc = (e) => {
                if (e.key === 'Escape' && document.getElementById('__adenix_find_bar__')) {
                    e.preventDefault();
                    e.stopPropagation();
                    closeBar();
                }
            };
            document.addEventListener('keydown', onDocEsc, true);
            ['keydown', 'keyup', 'keypress'].forEach((evName) => {
                bar.addEventListener(evName, (e) => { e.stopPropagation(); });
            });
            caseBtn.onclick = () => {
                matchCase = !matchCase;
                caseBtn.style.color = matchCase ? '#38bdf8' : '#94a3b8';
                caseBtn.style.borderColor = matchCase ? '#38bdf8' : 'transparent';
                runSearch(0, true);
                inp.focus();
            };
            prevBtn.onclick = () => { runSearch(-1, false); inp.focus(); };
            nextBtn.onclick = () => { runSearch(1, false); inp.focus(); };
            closeBtn.onclick = closeBar;
            let debounceTimer = null;
            inp.addEventListener('input', () => {
                clearTimeout(debounceTimer);
                debounceTimer = setTimeout(() => runSearch(0, true), 50);
            });
            inp.addEventListener('keydown', (e) => {
                if (e.key === 'Enter') { e.preventDefault(); runSearch(e.shiftKey ? -1 : 1, false); }
                else if (e.key === 'Escape') { e.preventDefault(); closeBar(); }
            });
            const sel = (window.getSelection && window.getSelection().toString().trim()) || '';
            if (sel && sel.length < 80) inp.value = sel;
            inp.focus();
            inp.select();
            if (inp.value) runSearch(0, true);
        })())JS";
    ExecuteScript(findBarScript, nullptr);
  }

  void FindInPage(const std::wstring &term, bool forward,
                  bool matchCase) override {
    if (!webview_ || term.empty())
      return;
    std::wostringstream ss;
    ss << L"window.find('" << EscapeJs(term) << L"', "
       << (matchCase ? L"true" : L"false") << L", "
       << (forward ? L"false" : L"true") << L", true, false, true, false);";
    ExecuteScript(ss.str(), nullptr);
  }

  void StopFindInPage() override {
    if (!webview_)
      return;
    ExecuteScript(
        L"(function(){ try { if (typeof CSS !== 'undefined' && CSS.highlights) { "
        L"CSS.highlights.delete('adenix-find-all'); CSS.highlights.delete('adenix-find-active'); } "
        L"const st = document.getElementById('__adenix_find_style__'); if (st) st.remove(); "
        L"window.getSelection().removeAllRanges(); const b "
        L"= document.getElementById('__adenix_find_bar__'); if (b) b.remove(); "
        L"} catch(e){} })()",
        nullptr);
  }

  void ExecuteScript(const std::wstring &script,
                     std::function<void(const std::wstring &resultJson)>
                         callback = nullptr) override {
    if (!webview_) {
      if (callback)
        callback(L"");
      return;
    }
    HRESULT hr = webview_->ExecuteScript(
        script.c_str(),
        Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [callback](HRESULT errorCode,
                       LPCWSTR resultObjectAsJson) -> HRESULT {
              if (callback) {
                callback((SUCCEEDED(errorCode) && resultObjectAsJson)
                             ? resultObjectAsJson
                             : L"");
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr) && callback) {
      callback(L"");
    }
  }

  void SetUserAgentOverride(const std::wstring &userAgent) override {
    userAgentOverride_ = userAgent;
    if (!webview_)
      return;

    const std::wstring &effectiveUa =
        userAgent.empty() ? DEFAULT_BROWSER_UA : userAgent;
    std::wstring platform = L"Win32";
    bool isMobile = false;
    bool isIos = false;

    if (effectiveUa.find(L"iPhone") != std::wstring::npos) {
      platform = L"iPhone";
      isMobile = true;
      isIos = true;
    } else if (effectiveUa.find(L"iPad") != std::wstring::npos) {
      platform = L"iPad";
      isMobile = true;
      isIos = true;
    } else if (effectiveUa.find(L"Android") != std::wstring::npos) {
      platform = L"Linux armv8l";
      isMobile = true;
    } else if (effectiveUa.find(L"Macintosh") != std::wstring::npos) {
      platform = L"MacIntel";
    }

    std::wostringstream ss;
    ss << L"{\"userAgent\":\"" << EscapeJsonString(effectiveUa)
       << L"\",\"platform\":\"" << platform << L"\"";
    std::wstring osName =
        isMobile ? (isIos ? L"iOS" : L"Android")
                 : (platform == L"MacIntel" ? L"macOS" : L"Windows");
    std::wstring model = isMobile ? (isIos ? L"iPhone" : L"Pixel 8") : L"";
    std::wstring osVer = isMobile ? (isIos ? L"17.4.1" : L"14.0.0") : L"15.0.0";
    std::wstring arch = isMobile ? L"arm" : L"x86";
    std::wstring chromeMajor = L"134";
    std::wstring chromeFull = L"134.0.0.0";
    if (env_) {
      LPWSTR rawVer = nullptr;
      if (SUCCEEDED(env_->get_BrowserVersionString(&rawVer)) && rawVer) {
        std::wstring verStr(rawVer);
        CoTaskMemFree(rawVer);
        size_t dot = verStr.find(L'.');
        if (dot != std::wstring::npos && dot > 0 && dot <= 4) {
          chromeMajor = verStr.substr(0, dot);
          chromeFull = verStr;
          size_t sp = chromeFull.find(L' ');
          if (sp != std::wstring::npos) chromeFull.resize(sp);
        }
      }
    }
    ss << L",\"userAgentMetadata\":{"
       << L"\"brands\":[{\"brand\":\"Chromium\",\"version\":\"" << chromeMajor
       << L"\"},{\"brand\":\"Google Chrome\",\"version\":\"" << chromeMajor
       << L"\"},{\"brand\":\"Not_A Brand\",\"version\":\"24\"}],"
       << L"\"fullVersionList\":[{\"brand\":\"Chromium\",\"version\":\"" << chromeFull
       << L"\"},{\"brand\":\"Google Chrome\",\"version\":\"" << chromeFull
       << L"\"},{\"brand\":\"Not_A Brand\",\"version\":\"24.0.0.0\"}],"
       << L"\"platform\":\"" << osName << L"\"," << L"\"platformVersion\":\""
       << osVer << L"\"," << L"\"architecture\":\"" << arch << L"\","
       << L"\"model\":\"" << model << L"\"," << L"\"mobile\":"
       << (isMobile ? L"true" : L"false") << L"," << L"\"bitness\":\"64\","
       << L"\"wow64\":false" << L"}}";
    webview_->CallDevToolsProtocolMethod(L"Emulation.setUserAgentOverride",
                                         ss.str().c_str(), nullptr);

    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
      ComPtr<ICoreWebView2Settings2> settings2;
      if (SUCCEEDED(settings.As(&settings2)) && settings2) {
        settings2->put_UserAgent(effectiveUa.c_str());
      }
    }
  }

  std::wstring GetUserAgentOverride() const override {
    return userAgentOverride_;
  }

  void SetDeviceMetricsOverride(int width, int height, double deviceScaleFactor,
                                bool mobile, bool touch,
                                int orientationAngle = 0) override {
    if (!webview_)
      return;

    double dpr = (deviceScaleFactor > 0.0) ? deviceScaleFactor : 1.0;
    if (isEmulatingDevice_ && emulatedWidth_ == width &&
        emulatedHeight_ == height && emulatedDpr_ == dpr &&
        emulatedMobile_ == mobile && emulatedTouch_ == touch &&
        emulatedAngle_ == orientationAngle) {
      return;
    }

    isEmulatingDevice_ = (width > 0 && height > 0);
    emulatedWidth_ = width;
    emulatedHeight_ = height;
    emulatedDpr_ = dpr;
    emulatedMobile_ = mobile;
    emulatedTouch_ = touch;
    emulatedAngle_ = orientationAngle;

    if (isEmulatingDevice_) {
      std::wostringstream ss;
      ss.imbue(std::locale::classic());
      ss << L"{" << L"\"width\":" << width << L"," << L"\"height\":" << height
         << L"," << L"\"deviceScaleFactor\":" << dpr << L"," << L"\"mobile\":"
         << (mobile ? L"true" : L"false") << L","
         << L"\"screenOrientation\":{\"angle\":" << orientationAngle
         << L",\"type\":\""
         << (orientationAngle == 90 || orientationAngle == 270
                 ? L"landscapePrimary"
                 : L"portraitPrimary")
         << L"\"}" << L"}";
      webview_->CallDevToolsProtocolMethod(
          L"Emulation.setDeviceMetricsOverride", ss.str().c_str(), nullptr);

      std::wostringstream touchSs;
      touchSs.imbue(std::locale::classic());
      touchSs << L"{\"enabled\":" << (touch ? L"true" : L"false")
              << L",\"maxTouchPoints\":5}";
      webview_->CallDevToolsProtocolMethod(
          L"Emulation.setTouchEmulationEnabled", touchSs.str().c_str(),
          nullptr);

      if (touch) {
        webview_->CallDevToolsProtocolMethod(
            L"Emulation.setEmitTouchEventsForMouse",
            L"{\"enabled\":true,\"configuration\":\"mobile\"}", nullptr);
      } else {
        webview_->CallDevToolsProtocolMethod(
            L"Emulation.setEmitTouchEventsForMouse", L"{\"enabled\":false}",
            nullptr);
      }
    } else {
      ClearDeviceMetricsOverride();
    }
  }

  void ClearDeviceMetricsOverride(
      std::function<void()> onCompleted = nullptr) override {
    if (!webview_) {
      if (onCompleted)
        onCompleted();
      return;
    }
    isEmulatingDevice_ = false;
    emulatedWidth_ = 0;
    emulatedHeight_ = 0;
    webview_->CallDevToolsProtocolMethod(L"Emulation.setTouchEmulationEnabled",
                                         L"{\"enabled\":false}", nullptr);
    webview_->CallDevToolsProtocolMethod(
        L"Emulation.setEmitTouchEventsForMouse", L"{\"enabled\":false}",
        nullptr);
    webview_->CallDevToolsProtocolMethod(L"Emulation.setPageScaleFactor",
                                         L"{\"pageScaleFactor\":1}", nullptr);
    auto alive = alive_;
    webview_->CallDevToolsProtocolMethod(
        L"Emulation.clearDeviceMetricsOverride", L"{}",
        Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
            [this, alive, onCompleted](HRESULT /*err*/, LPCWSTR /*res*/) -> HRESULT {
              if (!alive || !alive->load())
                return S_OK;
              if (controller_) {
                controller_->NotifyParentWindowPositionChanged();
              }
              if (webview_) {
                webview_->ExecuteScript(
                    L"(function(){try{window.dispatchEvent(new "
                    L"Event('resize'));}catch(e){}})();",
                    nullptr);
              }
              if (onCompleted) {
                onCompleted();
              }
              return S_OK;
            })
            .Get());
  }

  bool IsDeviceMetricsOverridden() const override { return isEmulatingDevice_; }

  void UpdateDefaultBackgroundColor(const std::wstring &targetUrl) {
    if (!controller_)
      return;
    ComPtr<ICoreWebView2Controller2> controller2;
    if (SUCCEEDED(controller_.As(&controller2)) && controller2) {
      // Only use a dark canvas for internal Adenix pages that implement dark CSS;
      // external sites expect standard white default canvas unless their CSS sets one,
      // preventing unreadable black-text-on-dark-background on light-only websites.
      bool useDarkCanvas = isDarkTheme_ && IsInternalDarkSurfaceUrl(targetUrl);
      COREWEBVIEW2_COLOR defaultBg =
          useDarkCanvas ? COREWEBVIEW2_COLOR{255, 30, 34, 45}
                        : COREWEBVIEW2_COLOR{255, 255, 255, 255};
      controller2->put_DefaultBackgroundColor(defaultBg);
    }
  }

  void SetTheme(bool isDark) override {
    isDarkTheme_ = isDark;
    if (!webview_)
      return;

    ComPtr<ICoreWebView2_13> webview13;
    if (SUCCEEDED(webview_.As(&webview13)) && webview13) {
      ComPtr<ICoreWebView2Profile> profile;
      if (SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
        profile->put_PreferredColorScheme(
            isDark ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK
                   : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_LIGHT);
      }
    }

    UpdateDefaultBackgroundColor(pendingNavUrl_.empty() ? currentUrl_ : pendingNavUrl_);
  }

  void SetDefaultDownloadFolderPath(const std::wstring &folder) override {
    customDownloadFolder_ = folder;
    if (!webview_)
      return;
    ComPtr<ICoreWebView2_13> webview13;
    if (SUCCEEDED(webview_.As(&webview13)) && webview13) {
      ComPtr<ICoreWebView2Profile> profile;
      if (SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
        profile->put_DefaultDownloadFolderPath(folder.c_str());
      }
    }
  }

  bool HasActiveNativeDownload() const override {
    return activeNativeDownloadCount_ && activeNativeDownloadCount_->load() > 0;
  }

  void
  ClearDownloadHistory(std::function<void(bool)> callback = nullptr) override {
    ClearBrowsingData(BrowsingDataKinds::DownloadHistory, 0,
                      std::move(callback));
  }

  void
  ClearBrowsingData(uint32_t dataKindsMask, int64_t sinceUnixSeconds,
                    std::function<void(bool)> callback = nullptr) override {
    if (!webview_) {
      if (callback)
        callback(false);
      return;
    }
    bool clearAllTimeCookies =
        ((dataKindsMask &
          (BrowsingDataKinds::Cookies | BrowsingDataKinds::AllProfile)) != 0) &&
        (sinceUnixSeconds <= 0);
    if (clearAllTimeCookies) {
      ComPtr<ICoreWebView2_2> webview2;
      if (SUCCEEDED(webview_.As(&webview2)) && webview2) {
        ComPtr<ICoreWebView2CookieManager> cookieMgr;
        if (SUCCEEDED(webview2->get_CookieManager(&cookieMgr)) && cookieMgr) {
          cookieMgr->DeleteAllCookies();
        }
      }
    }
    if ((dataKindsMask &
         (BrowsingDataKinds::DiskCache | BrowsingDataKinds::AllProfile)) != 0) {
      webview_->CallDevToolsProtocolMethod(L"Network.clearBrowserCache", L"{}",
                                           nullptr);
    }

    ComPtr<ICoreWebView2_13> webview13;
    if (SUCCEEDED(webview_.As(&webview13)) && webview13) {
      ComPtr<ICoreWebView2Profile> profile;
      if (SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
        ComPtr<ICoreWebView2Profile2> profile2;
        if (SUCCEEDED(profile.As(&profile2)) && profile2) {
          COREWEBVIEW2_BROWSING_DATA_KINDS kinds =
              static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(0);
          if (dataKindsMask & BrowsingDataKinds::AllProfile) {
            kinds = COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_PROFILE;
          } else {
            uint32_t wvKinds = 0;
            if (dataKindsMask & BrowsingDataKinds::History)
              wvKinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_BROWSING_HISTORY;
            if (dataKindsMask & BrowsingDataKinds::Cookies)
              wvKinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES |
                         COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_SITE;
            if (dataKindsMask & BrowsingDataKinds::AllSite)
              wvKinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_SITE;
            if (dataKindsMask & BrowsingDataKinds::DiskCache)
              wvKinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE |
                         COREWEBVIEW2_BROWSING_DATA_KINDS_CACHE_STORAGE;
            if (dataKindsMask & BrowsingDataKinds::DownloadHistory)
              wvKinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_DOWNLOAD_HISTORY;
            kinds = static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(wvKinds);
          }
          if (kinds == static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(0)) {
            if (callback)
              callback(true);
            return;
          }
          auto handler = Microsoft::WRL::Callback<
              ICoreWebView2ClearBrowsingDataCompletedHandler>(
              [callback](HRESULT hr) -> HRESULT {
                if (callback)
                  callback(SUCCEEDED(hr));
                return S_OK;
              });
          HRESULT hr = S_OK;
          if (sinceUnixSeconds > 0) {
            double startTime = static_cast<double>(sinceUnixSeconds);
            double endTime = static_cast<double>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count() +
                60);
            hr = profile2->ClearBrowsingDataInTimeRange(kinds, startTime,
                                                        endTime, handler.Get());
          } else {
            hr = profile2->ClearBrowsingData(kinds, handler.Get());
          }
          if (SUCCEEDED(hr)) {
            return;
          }
        }
      }
    }
    if (callback)
      callback(clearAllTimeCookies);
  }

  void
  ClearCookiesForHost(const std::wstring &host,
                      std::function<void(bool)> callback = nullptr) override {
    if (!webview_ || host.empty()) {
      if (callback)
        callback(false);
      return;
    }
    ComPtr<ICoreWebView2_2> webview2;
    if (FAILED(webview_.As(&webview2)) || !webview2) {
      if (callback)
        callback(false);
      return;
    }
    ComPtr<ICoreWebView2CookieManager> cookieMgr;
    if (FAILED(webview2->get_CookieManager(&cookieMgr)) || !cookieMgr) {
      if (callback)
        callback(false);
      return;
    }
    std::wstring cleanHost = ToLowerAscii(host);
    if (cleanHost.rfind(L"http://", 0) == 0 ||
        cleanHost.rfind(L"https://", 0) == 0) {
      size_t p = cleanHost.find(L"://") + 3;
      size_t s = cleanHost.find_first_of(L"/:?#", p);
      cleanHost = (s != std::wstring::npos) ? cleanHost.substr(p, s - p)
                                            : cleanHost.substr(p);
    }
    HRESULT hr = cookieMgr->GetCookies(
        nullptr,
        Callback<ICoreWebView2GetCookiesCompletedHandler>(
            [cookieMgr, cleanHost, callback](
                HRESULT hrGet, ICoreWebView2CookieList *list) -> HRESULT {
              if (SUCCEEDED(hrGet) && list) {
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                  ComPtr<ICoreWebView2Cookie> cookie;
                  if (SUCCEEDED(list->GetValueAtIndex(i, &cookie)) && cookie) {
                    LPWSTR rawDom = nullptr;
                    if (SUCCEEDED(cookie->get_Domain(&rawDom)) && rawDom) {
                      std::wstring dom = ToLowerAscii(rawDom);
                      CoTaskMemFree(rawDom);
                      while (!dom.empty() && dom.front() == L'.')
                        dom.erase(dom.begin());
                      if (dom == cleanHost || cleanHost.ends_with(L"." + dom) ||
                          dom.ends_with(L"." + cleanHost)) {
                        cookieMgr->DeleteCookie(cookie.Get());
                      }
                    }
                  }
                }
                if (callback)
                  callback(true);
              } else {
                if (callback)
                  callback(false);
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr) && callback) {
      callback(false);
    }
  }

  void SetNexaDownEnabled(bool enabled) override {
    isNexaDownEnabled_ = enabled;
    if (!webview_)
      return;

    if (!nexaInitScriptId_.empty()) {
      webview_->RemoveScriptToExecuteOnDocumentCreated(
          nexaInitScriptId_.c_str());
      nexaInitScriptId_.clear();
    }

    // Set both DOM dataset attribute (shared across Isolated World) and window
    // flag, plus DOMContentLoaded fallback
    std::wstring valStr = enabled ? L"true" : L"false";
    std::wstring nexaInitScript =
        L"(function(){ try { "
        L"const apply = function(){ if(document.documentElement){ "
        L"document.documentElement.dataset.nexadownEnabled='" +
        valStr +
        L"'; document.documentElement.setAttribute('data-nexadown-enabled','" +
        valStr +
        L"'); } }; "
        L"apply(); if(document.readyState==='loading') "
        L"document.addEventListener('DOMContentLoaded', apply, {once:true}); "
        L"window.__ADENIX_NEXADOWN_ENABLED__ = " +
        valStr + L"; } catch(e){} })();";
    auto alive = alive_;
    webview_->AddScriptToExecuteOnDocumentCreated(
        nexaInitScript.c_str(),
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [this, alive](HRESULT hr, LPCWSTR id) -> HRESULT {
              if (alive && alive->load() && SUCCEEDED(hr) && id) {
                nexaInitScriptId_ = id;
              }
              return S_OK;
            })
            .Get());

    std::wstring liveScript =
        enabled
            ? L"(function(){ try { if(document.documentElement) { "
              L"document.documentElement.dataset.nexadownEnabled = 'true'; "
              L"document.documentElement.setAttribute('data-nexadown-enabled', "
              L"'true'); } window.__ADENIX_NEXADOWN_ENABLED__ = true; "
              L"window.dispatchEvent(new "
              L"CustomEvent('adenix_nexadown_changed')); } catch(e){} })();"
            : L"(function(){ try { if(document.documentElement) { "
              L"document.documentElement.dataset.nexadownEnabled = 'false'; "
              L"document.documentElement.setAttribute('data-nexadown-enabled', "
              L"'false'); } window.__ADENIX_NEXADOWN_ENABLED__ = false; "
              L"window.dispatchEvent(new "
              L"CustomEvent('adenix_nexadown_changed')); const b = "
              L"document.getElementById('nexafetch-sniffer-container'); if(b) "
              L"b.remove(); } catch(e){} })();";
    webview_->ExecuteScript(liveScript.c_str(), nullptr);

    auto profile7 = GetProfile7();
    if (profile7) {
      profile7->GetBrowserExtensions(
          Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
              [enabled](HRESULT errorCode,
                        ICoreWebView2BrowserExtensionList *list) -> HRESULT {
                if (SUCCEEDED(errorCode) && list) {
                  UINT count = 0;
                  list->get_Count(&count);
                  for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                      LPWSTR rawName = nullptr;
                      LPWSTR rawId = nullptr;
                      std::wstring name, id;
                      if (SUCCEEDED(ext->get_Name(&rawName)) && rawName) {
                        name = rawName;
                        CoTaskMemFree(rawName);
                      }
                      if (SUCCEEDED(ext->get_Id(&rawId)) && rawId) {
                        id = rawId;
                        CoTaskMemFree(rawId);
                      }
                      if (name.find(L"NexaFetch") != std::wstring::npos ||
                          name.find(L"NexaDown") != std::wstring::npos ||
                          id == L"mhbcffnejcohcjacedddnmlbfiiboihe") {
                        ext->Enable(enabled ? TRUE : FALSE, nullptr);
                      }
                    }
                  }
                }
                return S_OK;
              })
              .Get());
    }
  }

  bool IsNexaDownEnabled() const override { return isNexaDownEnabled_; }

  void SetWaBlurPopupTrusted(bool trusted) override {
    waBlurPopupTrusted_ = trusted;
  }

  void SetWaBlurExpectedExtensionId(const std::wstring &extId) override {
    waBlurExpectedExtensionId_ = ToLowerAscii(extId);
  }

  void SetWhatsAppBlurEnabled(bool enabled) override {
    isWaBlurEnabled_ = enabled;
    if (!webview_)
      return;

    if (!waBlurInitScriptId_.empty()) {
      webview_->RemoveScriptToExecuteOnDocumentCreated(
          waBlurInitScriptId_.c_str());
      waBlurInitScriptId_.clear();
    }

    std::wstring valStr = enabled ? L"true" : L"false";
    std::wstring waInitScript =
        L"(function(){ try { "
        L"if (!location || location.hostname !== 'web.whatsapp.com') return; "
        L"const apply = function(){ if(document.documentElement){ "
        L"document.documentElement.dataset.wablurProfileEnabled='" +
        valStr +
        L"'; document.documentElement.setAttribute('data-wablur-profile-enabled','" +
        valStr +
        L"'); } }; "
        L"apply(); if(document.readyState==='loading') "
        L"document.addEventListener('DOMContentLoaded', apply, {once:true}); "
        L"window.__ADENIX_WABLUR_ENABLED__ = " +
        valStr + L"; } catch(e){} })();";
    auto alive = alive_;
    webview_->AddScriptToExecuteOnDocumentCreated(
        waInitScript.c_str(),
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [this, alive](HRESULT hr, LPCWSTR id) -> HRESULT {
              if (alive && alive->load() && SUCCEEDED(hr) && id) {
                waBlurInitScriptId_ = id;
              }
              return S_OK;
            })
            .Get());

    std::wstring liveScript =
        L"(function(){ try { "
        L"if (!location || location.hostname !== 'web.whatsapp.com') return; "
        L"if(document.documentElement) { "
        L"document.documentElement.dataset.wablurProfileEnabled = '" +
        valStr +
        L"'; document.documentElement.setAttribute('data-wablur-profile-enabled', '" +
        valStr +
        L"'); } window.__ADENIX_WABLUR_ENABLED__ = " +
        valStr +
        L"; window.dispatchEvent(new CustomEvent('adenix_wablur_changed')); "
        L"} catch(e){} })();";
    webview_->ExecuteScript(liveScript.c_str(), nullptr);
  }

  bool IsWhatsAppBlurEnabled() const override { return isWaBlurEnabled_; }

  static std::string ExtractBase64DataFromCdpResult(LPCWSTR resultJson) {
    if (!resultJson) return "";
    std::wstring json(resultJson);
    size_t keyPos = json.find(L"\"data\":\"");
    if (keyPos == std::wstring::npos) {
      keyPos = json.find(L"\"data\": \"");
      if (keyPos != std::wstring::npos) keyPos += 9;
    } else {
      keyPos += 8;
    }
    if (keyPos == std::wstring::npos) return "";
    std::string base64Str;
    for (size_t i = keyPos; i < json.size(); ++i) {
      wchar_t wc = json[i];
      if (wc == L'"') break;
      if (wc == L'\\' && i + 1 < json.size()) {
        wchar_t next = json[++i];
        if (next == L'/') base64Str.push_back('/');
        continue;
      }
      if ((wc >= L'A' && wc <= L'Z') || (wc >= L'a' && wc <= L'z') ||
          (wc >= L'0' && wc <= L'9') || wc == L'+' || wc == L'/' || wc == L'=') {
        base64Str.push_back(static_cast<char>(wc));
      }
    }
    return base64Str;
  }

  void CaptureScreenshotWithParams(
      const std::wstring &paramsJson,
      std::function<void(bool success, const std::string &base64Png)> callback) {
    if (!webview_) {
      if (callback) callback(false, "");
      return;
    }
    webview_->CallDevToolsProtocolMethod(L"Page.enable", L"{}", nullptr);
    HRESULT hr = webview_->CallDevToolsProtocolMethod(
        L"Page.captureScreenshot",
        paramsJson.c_str(),
        Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
            [callback](HRESULT errorCode, LPCWSTR resultJson) -> HRESULT {
              if (FAILED(errorCode) || !resultJson) {
                if (callback) callback(false, "");
                return S_OK;
              }
              std::string b64 = ExtractBase64DataFromCdpResult(resultJson);
              if (!b64.empty()) {
                if (callback) callback(true, b64);
              } else {
                if (callback) callback(false, "");
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr) && callback) {
      callback(false, "");
    }
  }

  void CaptureScreenshot(
      std::function<void(bool success, const std::string &base64Png)> callback)
      override {
    CaptureScreenshotWithParams(
        L"{\"format\":\"png\",\"captureBeyondViewport\":true,\"fromSurface\":true}",
        std::move(callback));
  }

  void CaptureScreenshotViewport(
      std::function<void(bool success, const std::string &base64Png)> callback)
      override {
    CaptureScreenshotWithParams(
        L"{\"format\":\"png\",\"captureBeyondViewport\":false,\"fromSurface\":true}",
        std::move(callback));
  }

  void CaptureScreenshotClip(
      int x, int y, int w, int h,
      std::function<void(bool success, const std::string &base64Png)> callback)
      override {
    CaptureScreenshotClipEx(x, y, w, h, false, std::move(callback));
  }

  void CaptureScreenshotClipEx(
      int x, int y, int w, int h, bool beyondViewport,
      std::function<void(bool success, const std::string &base64Png)> callback)
      override {
    if (w <= 0 || h <= 0) {
      if (callback) callback(false, "");
      return;
    }
    std::wostringstream ss;
    ss << L"{\"format\":\"png\",\"captureBeyondViewport\":"
       << (beyondViewport ? L"true" : L"false") << L",\"fromSurface\":true,"
       << L"\"clip\":{\"x\":" << x << L",\"y\":" << y << L",\"width\":" << w
       << L",\"height\":" << h << L",\"scale\":1}}";
    CaptureScreenshotWithParams(ss.str(), std::move(callback));
  }

  void PrintToPdf(const std::wstring &outputPath,
                  std::function<void(bool success)> callback = nullptr) override {
    if (!webview_ || outputPath.empty()) {
      if (callback) callback(false);
      return;
    }
    ComPtr<ICoreWebView2_7> webview7;
    if (FAILED(webview_.As(&webview7)) || !webview7) {
      if (callback) callback(false);
      return;
    }
    HRESULT hr = webview7->PrintToPdf(
        outputPath.c_str(), nullptr,
        Callback<ICoreWebView2PrintToPdfCompletedHandler>(
            [callback](HRESULT errorCode, BOOL isSuccessful) -> HRESULT {
              if (callback) {
                callback(SUCCEEDED(errorCode) && isSuccessful == TRUE);
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr) && callback) {
      callback(false);
    }
  }

  void SetHttpsOnlyEnabled(bool enabled) override {
    httpsOnlyEnabled_ = enabled;
  }

  void SetCacheDisabled(bool disabled) override {
    if (!webview_) return;
    CallDevToolsMethod(L"Network.enable", L"{}", nullptr);
    CallDevToolsMethod(L"Network.setCacheDisabled",
                       disabled ? L"{\"cacheDisabled\":true}"
                                : L"{\"cacheDisabled\":false}",
                       nullptr);
  }

  void SetNetworkThrottling(bool offline, double latencyMs,
                            double downloadBps, double uploadBps) override {
    if (!webview_) return;
    CallDevToolsMethod(L"Network.enable", L"{}", nullptr);
    std::wostringstream ss;
    ss << L"{\"offline\":" << (offline ? L"true" : L"false")
       << L",\"latency\":" << static_cast<long long>(latencyMs)
       << L",\"downloadThroughput\":" << static_cast<long long>(downloadBps)
       << L",\"uploadThroughput\":" << static_cast<long long>(uploadBps) << L"}";
    CallDevToolsMethod(L"Network.emulateNetworkConditions", ss.str(), nullptr);
  }

  void SetDefaultFontSize(int px) override {
    if (!webview_) return;
    int clamped = (px < 9) ? 9 : ((px > 36) ? 36 : px);
    std::wostringstream ss;
    ss << L"{\"fontSizes\":{\"standard\":" << clamped
       << L",\"fixed\":" << ((clamped > 2) ? (clamped - 2) : clamped) << L"}}";
    CallDevToolsMethod(L"Page.enable", L"{}", nullptr);
    CallDevToolsMethod(L"Page.setFontSizes", ss.str(), nullptr);
  }

  void SetPasswordAutosaveEnabled(bool autosave, bool autosignin) override {
    (void)autosignin;
    if (!webview_) return;
    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
      ComPtr<ICoreWebView2Settings4> settings4;
      if (SUCCEEDED(settings.As(&settings4)) && settings4) {
        BOOL eff = (!isPrivateOrProxyContext_ && autosave) ? TRUE : FALSE;
        settings4->put_IsPasswordAutosaveEnabled(eff);
        settings4->put_IsGeneralAutofillEnabled(eff);
      }
    }
  }

  void AllowHttpDowngradeHostOnce(const std::wstring &host) override {
    std::wstring lower = ToLowerAscii(host);
    if (!lower.empty()) {
      allowedHttpDowngradeHost_ = lower;
    }
  }

  void CallDevToolsMethod(
      const std::wstring &method, const std::wstring &paramsJson,
      std::function<void(bool success, const std::wstring &resultJson)>
          callback = nullptr) override {
    if (!webview_) {
      if (callback)
        callback(false, L"");
      return;
    }

    std::wstring params = paramsJson.empty() ? L"{}" : paramsJson;
    HRESULT hr = webview_->CallDevToolsProtocolMethod(
        method.c_str(), params.c_str(),
        Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
            [callback](HRESULT errorCode, LPCWSTR resultJson) -> HRESULT {
              if (callback) {
                callback(SUCCEEDED(errorCode), resultJson ? resultJson : L"");
              }
              return S_OK;
            })
            .Get());
    if (FAILED(hr) && callback) {
      callback(false, L"");
    }
  }

  void SetGeoEmulation(const std::string &timezoneId, const std::string &locale,
                       const std::string &acceptLanguage, double latitude,
                       double longitude, bool clear = false) override {
    if (!webview_)
      return;
    auto utf8ToWideSafe = [](const std::string &s) -> std::wstring {
      if (s.empty()) return L"";
      int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
      if (need <= 0) return L"";
      std::wstring w(static_cast<size_t>(need), L'\0');
      MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), need);
      return w;
    };
    auto escapeJsonW = [](const std::wstring &s) -> std::wstring {
      std::wstring out;
      out.reserve(s.size() + 8);
      for (wchar_t c : s) {
        if (c == L'"') out += L"\\\"";
        else if (c == L'\\') out += L"\\\\";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\r') out += L"\\r";
        else if (c == L'\t') out += L"\\t";
        else if (c < 0x20) continue;
        else out.push_back(c);
      }
      return out;
    };
    if (clear) {
      CallDevToolsMethod(L"Emulation.setTimezoneOverride",
                         L"{\"timezoneId\":\"\"}", nullptr);
      CallDevToolsMethod(L"Emulation.setLocaleOverride",
                         L"{\"locale\":\"\"}", nullptr);
      CallDevToolsMethod(L"Emulation.clearGeolocationOverride", L"{}", nullptr);
      CallDevToolsMethod(L"Network.setExtraHTTPHeaders", L"{\"headers\":{}}",
                         nullptr);
      return;
    }
    if (!timezoneId.empty()) {
      CallDevToolsMethod(L"Emulation.setTimezoneOverride",
                         L"{\"timezoneId\":\"" +
                             escapeJsonW(utf8ToWideSafe(timezoneId)) + L"\"}",
                         nullptr);
    }
    if (!locale.empty()) {
      CallDevToolsMethod(L"Emulation.setLocaleOverride",
                         L"{\"locale\":\"" + escapeJsonW(utf8ToWideSafe(locale)) + L"\"}",
                         nullptr);
    }
    if (!acceptLanguage.empty()) {
      CallDevToolsMethod(L"Network.setExtraHTTPHeaders",
                         L"{\"headers\":{\"Accept-Language\":\"" +
                             escapeJsonW(utf8ToWideSafe(acceptLanguage)) + L"\"}}",
                         nullptr);
    }
    if ((latitude != 0.0 || longitude != 0.0) &&
        std::isfinite(latitude) && std::isfinite(longitude)) {
      std::wostringstream geo;
      geo.imbue(std::locale::classic());
      geo.precision(6);
      geo << std::fixed << L"{\"latitude\":" << latitude
          << L",\"longitude\":" << longitude << L",\"accuracy\":100}";
      CallDevToolsMethod(L"Emulation.setGeolocationOverride", geo.str(),
                         nullptr);
    }
  }

  void *GetNativeWebViewHandle() override { return webview_.Get(); }

  void SetOnCreatePopupTab(
      std::function<
          void(const std::wstring &targetUrl,
               std::function<void(std::shared_ptr<IBrowserView>)> onReady)>
          cb) override {
    onCreatePopupTab_ = std::move(cb);
  }

  void SetTrackingPreventionLevel(int level) override {
    if (!webview_)
      return;
    ComPtr<ICoreWebView2_13> webview13;
    if (FAILED(webview_.As(&webview13)) || !webview13)
      return;
    ComPtr<ICoreWebView2Profile> profile;
    if (FAILED(webview13->get_Profile(&profile)) || !profile)
      return;
    ComPtr<ICoreWebView2Profile6> profile6;
    if (FAILED(profile.As(&profile6)) || !profile6)
      return;
    COREWEBVIEW2_TRACKING_PREVENTION_LEVEL wvLevel =
        COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_BASIC;
    if (level == 0)
      wvLevel = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_NONE;
    else if (level == 1)
      wvLevel = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_BASIC;
    else if (level == 2)
      wvLevel = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_BALANCED;
    else if (level >= 3)
      wvLevel = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_STRICT;
    profile6->put_PreferredTrackingPreventionLevel(wvLevel);
  }

  void SetDeleteProfileOnClose(bool del) override { deleteProfileOnClose_ = del; }
  void SetPrivateOrProxyContext(bool v) { isPrivateOrProxyContext_ = v; }
  void SetProxyMode(bool v) { isProxyMode_ = v; }
  void SetEngineAlive(std::shared_ptr<std::atomic<bool>> engineAlive) {
    if (engineAlive) {
      engineAlive_ = std::move(engineAlive);
    }
  }
  void SetPopupWindow(bool v) { isPopupWindow_ = v; }
  bool WasLastWebMessageTrustedInternal() const override {
    return lastWebMessageTrusted_;
  }
  bool IsPrivateOrProxyContext() const override {
    return isPrivateOrProxyContext_;
  }

  void SetOnNewWindowRequested(
      std::function<void(const std::wstring &)> cb) override {
    onNewWindowRequested_ = cb;
  }

  void
  SetOnOpenLinkInNewTab(std::function<void(const std::wstring &)> cb) override {
    onOpenLinkInNewTab_ = cb;
  }

  void SetOnOpenLinkInNewWindow(
      std::function<void(const std::wstring &)> cb) override {
    onOpenLinkInNewWindow_ = cb;
  }

  void SetOnOpenLinkInNewPrivateWindow(
      std::function<void(const std::wstring &)> cb) override {
    onOpenLinkInNewPrivateWindow_ = cb;
  }

  void SetOnFullScreenChanged(std::function<void(bool)> cb) override {
    onFullScreenChanged_ = cb;
  }

  void SetOnAudioStateChanged(std::function<void(bool)> cb) override {
    onAudioStateChanged_ = cb;
  }

  void SetOnTranslatePage(
      std::function<void(const std::wstring &targetLang)> cb) override {
    onTranslatePage_ = cb;
  }

  void SetOnPermissionRequested(
      std::function<
          void(const std::wstring &origin, int permissionKind,
               std::function<void(bool allow, bool saveInProfile)> respond)>
          cb) override {
    onPermissionRequested_ = cb;
  }

  void SetOnBasicAuthenticationRequested(
      std::function<
          void(const std::wstring &uri, const std::wstring &challenge,
               std::function<void(const std::wstring &user,
                                  const std::wstring &pass, bool cancel)>
                   respond)>
          cb) override {
    onBasicAuthenticationRequested_ = cb;
  }

  void SetOnStatusBarTextChanged(
      std::function<void(const std::wstring &text)> cb) override {
    onStatusBarTextChanged_ = std::move(cb);
  }

  void SetOnWindowCloseRequested(std::function<void()> cb) override {
    onWindowCloseRequested_ = std::move(cb);
  }

  void SetOnNavigationStarting(
      std::function<void(const std::wstring &)> cb) override {
    onNavigationStarting_ = cb;
  }
  void SetOnNavigationCompleted(std::function<void(bool, int)> cb) override {
    onNavigationCompleted_ = cb;
  }
  void
  SetOnTitleChanged(std::function<void(const std::wstring &)> cb) override {
    onTitleChanged_ = cb;
  }
  void
  SetOnSourceChanged(std::function<void(const std::wstring &)> cb) override {
    onSourceChanged_ = cb;
  }
  void SetOnLoadingChanged(std::function<void(bool)> cb) override {
    onLoadingChanged_ = cb;
  }
  void SetOnFaviconReceived(
      std::function<void(const std::wstring &, const std::vector<uint8_t> &)>
          cb) override {
    onFaviconReceived_ = cb;
  }

  std::wstring GetCurrentUrl() const override {
    return (!currentUrl_.empty() && currentUrl_ != L"about:blank")
               ? currentUrl_
               : pendingNavUrl_;
  }
  std::wstring GetCurrentTitle() const override { return currentTitle_; }

private:
  void RegisterEventHandlers() {
    if (!webview_)
      return;

    // 0. Adenix Shields Cosmetic & Behavior Script (Undetectable, No DOM
    // Prototype Tampering)
    const wchar_t *stealthScript = LR"JS((function() {
                try {
                    if (typeof window.__ADENIX_SHIELDS_ON__ === 'undefined') {
                        window.__ADENIX_SHIELDS_ON__ = true;
                    }
                    const shieldsActive = function() {
                        return window.__ADENIX_SHIELDS_ON__ !== false;
                    };
                    const isAdTrapUrl = function(u) {
                        return u.includes('kettledroopingcontinuation') ||
                               u.includes('humeraldurezza') ||
                               u.includes('histats') ||
                               u.includes('citibet') ||
                               u.includes('bet88') ||
                               u.includes('slot88') ||
                               u.includes('slotstrike') ||
                               u.includes('maxwin') ||
                               u.includes('togel') ||
                               u.includes('sbobet') ||
                               u.includes('judol') ||
                               u.includes('gacor') ||
                               u.includes('judionline') ||
                               u.includes('judislot') ||
                               u.includes('safest.com/register/') ||
                               u.includes('daftar-slot') ||
                               u.includes('login-slot') ||
                               u.includes('rtp-slot') ||
                               u.includes('redirectthisclick.com') ||
                               u.includes('realizationnewestfangs.com') ||
                               u.includes('onclickalgo.com') ||
                               u.includes('onclickmax') ||
                               u.includes('onclkds') ||
                               u.includes('highratecpm.com') ||
                               u.includes('highcpmgate') ||
                               u.includes('effectivecpmgate') ||
                               u.includes('hilltopads') ||
                               u.includes('adsterra') ||
                               u.includes('popads') ||
                               u.includes('popcash') ||
                               u.includes('popmyads') ||
                               u.includes('propellerads') ||
                               u.includes('monetag') ||
                               u.includes('clickadu') ||
                               u.includes('galaksion') ||
                               u.includes('ad-maven') ||
                               u.includes('admaven') ||
                               u.includes('exoclick') ||
                               u.includes('exdynsrv') ||
                               u.includes('exosrv') ||
                               u.includes('tsyndicate') ||
                               u.includes('magsrv') ||
                               u.includes('realsrv') ||
                               u.includes('acscdn') ||
                               u.includes('juicyads') ||
                               u.includes('rtmark') ||
                               u.includes('pushame') ||
                               u.includes('notifpush') ||
                               u.includes('samletfalco') ||
                               u.includes('btbcampus') ||
                               u.includes('famulusgirshes') ||
                               u.includes('ragtagscanella') ||
                               u.includes('wpadmngr') ||
                               u.includes('metricswpsh') ||
                               u.includes('dodgyfactoid') ||
                               u.includes('acclaimedbread') ||
                               u.includes('chubbyexemplary') ||
                               u.includes('sangleygunsman') ||
                               u.includes('hdbtop') ||
                               u.includes('runative') ||
                               u.includes('betteradsystem') ||
                               u.includes('baggycurrent') ||
                               u.includes('pleasingstudio') ||
                               u.includes('lustgoddess') ||
                               u.includes('al5sm.com');
                    };
                    const isDgaAdUrl = function(u) {
                        try {
                            const parsed = new URL(u, location.href);
                            const h = (parsed.hostname || '').toLowerCase();
                            const p = (parsed.pathname || '').toLowerCase();
                            if (/^[a-f0-9]{8,16}\.[a-f0-9]{8,16}\.[a-z]{2,4}$/.test(h)) return true;
                            if (/\/[a-f0-9]{32}\.js($|\?)/.test(p)) return true;
                        } catch(_) {}
                        return false;
                    };
                    const isAffiliateUrl = function(u) {
                        return u.includes('s.shopee.co.id') ||
                               u.includes('spf.shopee.co.id') ||
                               u.includes('shope.ee') ||
                               u.includes('vt.tokopedia.com') ||
                               u.includes('tokopedia.link') ||
                               u.includes('c.lazada.co.id') ||
                               u.includes('invol.co') ||
                               u.includes('accesstrade');
                    };
                    const isOAuthUrl = function(u) {
                        return u.includes('accounts.google.') ||
                               u.includes('login.microsoftonline.') ||
                               u.includes('appleid.apple.com') ||
                               u.includes('facebook.com/dialog') ||
                               u.includes('/oauth') ||
                               u.includes('/auth/') ||
                               u.includes('/signin') ||
                               u.includes('meta.com');
                    };
                    const isEmbedOrVideoPage = function() {
                        try {
                            const h = (location.hostname || '').toLowerCase();
                            if (h.includes('youtube.com') || h.includes('youtu.be') || h.includes('github.com') || h.includes('google.com')) return false;
                            const p = (location.pathname || '').toLowerCase();
                            return p.startsWith('/e/') || p.includes('/embed/') ||
                                   p.startsWith('/v/') || !!document.querySelector('iframe[allowfullscreen]');
                        } catch(_) { return false; }
                    };
                    const isCrossOrigin = function(u) {
                        try {
                            const th = new URL(u, location.href).hostname.toLowerCase();
                            const ch = (location.hostname || '').toLowerCase();
                            if (!th || !ch) return false;
                            return th !== ch && !th.endsWith('.' + ch) && !ch.endsWith('.' + th);
                        } catch(_) { return false; }
                    };
                    const createFakePopupWindow = function(u) {
                        const noop = function() {};
                        return {
                            closed: false,
                            opener: window,
                            name: '',
                            focus: noop,
                            blur: noop,
                            close: function() { this.closed = true; },
                            postMessage: noop,
                            stop: noop,
                            print: noop,
                            scrollTo: noop,
                            scrollBy: noop,
                            resizeTo: noop,
                            moveTo: noop,
                            addEventListener: noop,
                            removeEventListener: noop,
                            location: { href: String(u || 'about:blank'), replace: noop, assign: noop, reload: noop },
                            document: { write: noop, writeln: noop, open: noop, close: noop, body: { appendChild: noop } }
                        };
                    };

                    // 1. Cosmetic Ad-Hiding (Adenix Shields Engine)
                    const injectCosmeticCSS = function() {
                        try {
                            if (!shieldsActive()) return;
                            if (location.protocol !== 'http:' && location.protocol !== 'https:') return;
                            if (!document.head) return;
                            if (document.getElementById('adenix-shields-cosmetic')) return;
                            const style = document.createElement('style');
                            style.id = 'adenix-shields-cosmetic';
                            style.textContent = `
                                .adsbygoogle, [id^="google_ads_"], [id^="div-gpt-ad"], #player-ads, .ytp-ad-module,
                                .ytp-ad-overlay-container, ytd-promoted-video-renderer, ytd-display-ad-renderer,
                                ytd-statement-banner-renderer, ytd-in-feed-ad-layout-renderer, ytd-banner-promo-renderer,
                                ytd-ad-slot-renderer, .ad-container, .ad-box, .ad-wrapper, .ad-slot, .advertisement,
                                .banner-ad, [data-ad-slot], [data-ad-client], .iklan, .iklan-atas, .iklan-bawah,
                                .iklan_sidebar, #iklan, #iklan-header, .ad_slot, .ad-placement, .ad_wrapper,
                                #top-ad, #bottom-ad, #sidebar-ads, .sponsor-box, .native-ad, .outbrain, .taboola,
                                [class^="ads-"], [class*=" ads-"], [id^="ads-"],
                                .ads-area, .ads-area-2col, .ads-grid, .ads-grid-wrapper, .ads-box, .ads-banner,
                                .ads-wrap, .ads-wrapper, .ads-holder, .ads-content, .ads-row, .ads-col,
                                .ads-top, .ads-bottom, .ads-sidebar, .ads-float, .ads-floating, .ads-sticky,
                                .ads-popup, .ads-overlay,
                                [class*="player-ad"], [id*="player-ad"], .close-player-ad,
                                .video-ad-overlay, .pre-roll-ad, .floating-ad, .floating-ads,
                                .sticky-ad, .sticky-ads, .fixed-ad, .popup-ad,
                                .banner-iklan, .iklan-banner, .iklan-popup, .iklan-float, .iklan-floating,
                                .iklan_tengah, .iklan-player, .iklan-samping, .slot-banner, .judi-banner,
                                .kln, [class^="kln-"], [class*=" kln-"], [id^="kln-"],
                                [id^="sgpb-popup"], .sgpb-popup-overlay, .sgpb-popup-dialog-main-div-wrapper,
                                .sgpb-main-popup-data-container, [id^="sgpb-main-popup"],
                                .bann-ad, .bnr-ad, .banner-judi, .judi-box, .slot-box,
                                .floating-banner, .sticky-banner,
                                [class^="adspost"], [class*=" adspost"], [id^="adspost"],
                                [class^="adslot"], [class*=" adslot"], [class^="adbox"], [class*=" adbox"],
                                [class^="ikln"], [class*=" ikln"], [id^="ikln"],
                                .floating_footer, .floating-footer, .close_floating, .close_banner,
                                .sticky_footer_ad, .fixed_footer_ad,
                                .banner_iklan, .banner_ads, .ads_banner, .ads_box, .ads_area,
                                .ads_wrapper, .ads_grid, .iklan_box, .iklan_area, .iklan_banner,
                                .ad-grid, .ad-row, .ad-item, .ad-float, .ad-sticky, .ad-overlay,
                                .banner-float, .banner-sticky,
                                div[class*="banner-ad"], div[class*="ad-banner"],
                                div[class*="floating-ad"], div[class*="sticky-ad"],
                                img[src*="/ikln/"], img[src*="/iklan/"],
                                img[src*="/sda/"], img[src*="/nalki/"],
                                img[src*="/ads/banner"], img[src*="/banners/ad"],
                                div:has(> img[src*="/sda/"]), div:has(> img[src*="/ikln/"]),
                                div:has(> img[src*="/iklan/"]),
                                #iframeAds, #omid_v1_present, .jw-plugin-vast,
                                #idmuvi-popup, .gmr-bannerpopup, .gmr-bannerpopup-inner,
                                [class*="bannerpopup"], [class*="banner-popup"], [id*="bannerpopup"],
                                .idmuvi-topbanner, .idmuvi-afterplayer, .idmuvi-beforeplayer,
                                .idmuvi-floatbanner,
                                a[rel~="sponsored"]:has(img) {
                                    display: none !important;
                                    visibility: hidden !important;
                                    opacity: 0 !important;
                                    height: 0 !important;
                                    min-height: 0 !important;
                                    pointer-events: none !important;
                                }
                            `;
                            document.head.appendChild(style);
                        } catch(e) {}
                    };
                    if (document.head) {
                        injectCosmeticCSS();
                    }
                    document.addEventListener('DOMContentLoaded', injectCosmeticCSS, { once: true });

                    // 1B. Universal Gambling, Shortener & Sticky Image-Banner Cleanup (zero polling)
                    const stripGamblingImageBanners = function() {
                        try {
                            if (!shieldsActive()) return;
                            if (location.protocol !== 'http:' && location.protocol !== 'https:') return;
                            const curHost = (location.hostname || '').toLowerCase();
                            const safeHosts = [
                                'github.com', 'google.com', 'wikipedia.org', 'youtube.com',
                                'reddit.com', 'x.com', 'twitter.com', 'threads.com', 'threads.net',
                                'facebook.com', 'instagram.com', 'whatsapp.com', 'tiktok.com',
                                'shopee.co.id', 'tokopedia.com', 'amazon.com', 'linkedin.com',
                                'microsoft.com', 'apple.com', 'mozilla.org', 'stackoverflow.com'
                            ];
                            for (let s = 0; s < safeHosts.length; ++s) {
                                if (curHost === safeHosts[s] || curHost.endsWith('.' + safeHosts[s])) return;
                            }
                            const trustedHrefSuffixes = [
                                'facebook.com', 'twitter.com', 'x.com', 't.me', 'telegram.me',
                                'discord.gg', 'discord.com', 'instagram.com', 'youtube.com',
                                'whatsapp.com', 'tiktok.com', 'google.com', 'blogspot.com',
                                'alphabet.com', 'bethesda.net', 'betterhelp.com', 'bettermode.com',
                                'github.com', 'wikipedia.org', 'linkedin.com', 'microsoft.com',
                                'apple.com', 'play.google.com', 'apps.apple.com'
                            ];
                            const shortenerHosts = [
                                'aksesin.top', 'cek.to', 'klik.best', 'klik.top', 't2m.io',
                                'bit.ly', 'tinyurl.com', 'cutt.ly', 's.id', 'shorturl.at',
                                'rb.gy', 'is.gd', 'rebrand.ly', 't.co'
                            ];
                            const isTrustedHrefHost = function(h) {
                                for (let i = 0; i < trustedHrefSuffixes.length; ++i) {
                                    const suf = trustedHrefSuffixes[i];
                                    if (h === suf || h.endsWith('.' + suf)) return true;
                                }
                                return false;
                            };
                            const isShortenerHost = function(h) {
                                for (let i = 0; i < shortenerHosts.length; ++i) {
                                    const s = shortenerHosts[i];
                                    if (h === s || h.endsWith('.' + s)) return true;
                                }
                                return false;
                            };
                            const GAMBLING_HOST_RE = /(?:^|[.\-_])(?:gacor|maxwin|togel|toto\d*|sbobet|judol|judi|casino|kasino|jackpot|scatter|pragmatic|mahjongways|pgsoft|bandar\d*|taruhan|parlay|bola88|poker\d*|dewa\d*|zeus\d*|olympus\d*|freespin|bonanza|hoki|qq[a-z0-9]{2,}|masuk\d*|akses[a-z0-9]*|berguru[a-z0-9]*|terbang[a-z0-9]*|menuju[a-z0-9]*)(?:[.\-_0-9]|$)|redirect[a-z0-9]*safest|slot(?:s|\d+|strike|gacor|maxwin|online|vip|jp|bet|mania|king|play|win|hoki|indo|id)|[a-z0-9]+(?:bet|4d|777|88|89)\.(?:com|net|org|biz|site|xyz|vip|me|io|cc|top|pro|click|link|info|live|online|win|fun|club|asia|tv|gg|bet|cam|vin|best)$/i;
                            const GAMBLING_PATH_RE = /(?:\/register\/?\?(?:[^#]*&)?ref=|\/register\/[a-z0-9_-]{5,}|register&ref=|\/(?:daftar-?slot|login-?slot|slot-?gacor|judi-?online|rtp-?slot|link-?gacor|anime\.php))/i;
                            const AD_IMG_RE = /(?:\/ikln\/|\/iklan\/|\/sda\/|\/nalki\/|gacor|maxwin|togel|slot|judol|judi|sbobet|bandar|freespin|scatter|bonanza|mahjong|zeus|olympus|damaibet|52060|72890|300270|300250|46860|97090|300x270|300x250|728x90|728x60|468x60|970x90|160x600|120x600|\/s728\/|\/s300\/|brand(?:%20|\s|_|-)|banner(?:%20|\s|_|-)|gift-new\.gif|(?:google|youtube)-[a-z0-9-]{3,}\.(?:gif|webp|png|jpg))/i;
                            const AD_ALT_RE = /(?:gacor|maxwin|togel|slot|judi|judol|sbobet|freespin|scatter|bonanza|casino|kasino|depo|pasang\s*iklan)/i;
                            const hideEl = function(el) {
                                if (!el || el === document.body || el === document.documentElement) return;
                                el.style.setProperty('display', 'none', 'important');
                                el.style.setProperty('visibility', 'hidden', 'important');
                                el.style.setProperty('height', '0', 'important');
                                el.style.setProperty('min-height', '0', 'important');
                                el.style.setProperty('margin', '0', 'important');
                                el.style.setProperty('padding', '0', 'important');
                                el.style.setProperty('pointer-events', 'none', 'important');
                            };
                            const isAdLink = function(a, img) {
                                if (!a || a.querySelector('video, iframe, h1, h2, h3, h4')) return false;
                                const relAttr = (a.getAttribute('rel') || '').toLowerCase();
                                if (relAttr.split(/\s+/).indexOf('sponsored') !== -1) return true;
                                const imgSrc = (img && (img.currentSrc || img.src || img.getAttribute('data-src') || '')).toLowerCase();
                                const imgAlt = (img && (img.getAttribute('alt') || '')).toLowerCase();
                                if (imgSrc && (imgSrc.includes('/ikln/') || imgSrc.includes('/iklan/'))) return true;
                                if (imgAlt && AD_ALT_RE.test(imgAlt)) return true;
                                let u;
                                try { u = new URL(a.href, location.href); } catch(_) { return false; }
                                if (!u.hostname) return false;
                                const hLow = u.hostname.toLowerCase();
                                if (hLow === curHost) {
                                    // Same-origin image links pointing through cloak/ad redirect paths
                                    const lp = (u.pathname || '').toLowerCase();
                                    if (imgSrc && AD_IMG_RE.test(imgSrc) && /^\/(?:go|out|redirect|iklan|ads|click)\//.test(lp)) return true;
                                    return false;
                                }
                                if (isTrustedHrefHost(hLow)) return false;
                                const pLow = (u.pathname + u.search).toLowerCase();
                                if (GAMBLING_HOST_RE.test(hLow) || GAMBLING_PATH_RE.test(pLow)) return true;
                                if (imgSrc && AD_IMG_RE.test(imgSrc)) return true;
                                // Universal wide external banner geometry (catches random-domain 728x90 / 520x60 / 468x60 GIF/WebP banners)
                                const r = img ? img.getBoundingClientRect() : null;
                                const textLen = (a.textContent || '').trim().length;
                                const isBannerGeom = r && r.width >= 240 && r.height >= 36 && r.height <= 165 && (r.width / r.height) >= 3.8;
                                const isShortBanner = isShortenerHost(hLow) && r && r.width >= 160 && r.height >= 30 && ((r.width / r.height) >= 2.6 || imgSrc.includes('.gif'));
                                if (textLen <= 4 && (isShortBanner || (isBannerGeom && (a.target === '_blank' || relAttr.includes('nofollow') || relAttr.includes('noopener') || imgSrc.includes('.gif'))))) {
                                    return true;
                                }
                                return false;
                            };
                            const getVisibleTextWithoutStyle = function(el) {
                                try {
                                    if (!el) return '';
                                    const clone = el.cloneNode(true);
                                    const strip = clone.querySelectorAll('style, script, noscript');
                                    for (let s = 0; s < strip.length; ++s) strip[s].remove();
                                    return (clone.textContent || '').replace(/[\s×✕✖xX\[\]()]/g, '').toLowerCase();
                                } catch(_) { return ''; }
                            };
                            const hasVisibleImg = function(el) {
                                if (!el) return false;
                                const list = el.querySelectorAll('img');
                                for (let i = 0; i < list.length; ++i) {
                                    const im = list[i];
                                    if (im.style.display === 'none') continue;
                                    const cs = getComputedStyle(im);
                                    if (cs.display === 'none' || cs.visibility === 'hidden' || parseFloat(cs.opacity || '1') <= 0.02) continue;
                                    const r = im.getBoundingClientRect();
                                    if (r.width >= 16 && r.height >= 16) return true;
                                }
                                return false;
                            };
                            const collapseEmptyParents = function(node) {
                                let parent = node && node.parentElement;
                                for (let depth = 0; depth < 8 && parent; ++depth) {
                                    const tag = (parent.tagName || '').toLowerCase();
                                    if (tag === 'body' || tag === 'html' || tag === 'header' || tag === 'nav' || tag === 'main' || tag === 'article') break;
                                    if (parent.querySelector('video, iframe, h1, h2, article, main, nav, input, form')) break;
                                    const linksLeft = parent.querySelectorAll('a[href]');
                                    let anyVisible = false;
                                    for (let k = 0; k < linksLeft.length; ++k) {
                                        if (linksLeft[k].style.display !== 'none' && getComputedStyle(linksLeft[k]).display !== 'none') {
                                            anyVisible = true;
                                            break;
                                        }
                                    }
                                    if (anyVisible || hasVisibleImg(parent)) break;
                                    const txt = getVisibleTextWithoutStyle(parent);
                                    if (txt === '' || txt === 'close' || txt === 'tutup' || txt === 'iklan' || txt === 'ad' || txt === 'ads' || txt === 'sponsor') {
                                        hideEl(parent);
                                        parent = parent.parentElement;
                                    } else {
                                        break;
                                    }
                                }
                            };
                            const imgs = document.querySelectorAll('a[href] img');
                            for (let i = 0; i < imgs.length; ++i) {
                                const img = imgs[i];
                                const a = img.closest('a[href]');
                                if (!a || a.style.display === 'none') continue;
                                if (isAdLink(a, img)) {
                                    hideEl(a);
                                    collapseEmptyParents(a);
                                }
                            }
                            // Catch JS-click non-anchor banners (e.g. <div class="cursor-pointer"><img src=".../sda/*.gif"></div>)
                            const allImgs = document.querySelectorAll('img');
                            for (let i = 0; i < allImgs.length; ++i) {
                                const img = allImgs[i];
                                if (!img || img.style.display === 'none') continue;
                                const p = img.parentElement;
                                if (!p || p === document.body || p === document.documentElement || p.style.display === 'none') continue;
                                if (p.closest('a[href], video, nav')) continue;
                                const imgSrc = (img.currentSrc || img.src || img.getAttribute('data-src') || '').toLowerCase();
                                const pText = (p.textContent || '').trim();
                                const isExplicitAdImg = imgSrc && (imgSrc.includes('/sda/') || imgSrc.includes('/ikln/') || imgSrc.includes('/iklan/') || imgSrc.includes('/nalki/'));
                                let isWideClickableGif = false;
                                if (!isExplicitAdImg && imgSrc.includes('.gif') && pText === '') {
                                    const r = img.getBoundingClientRect();
                                    const pcs = getComputedStyle(p);
                                    const isClickable = (pcs.cursor === 'pointer' || (p.className || '').toString().includes('cursor-pointer') || p.hasAttribute('onclick'));
                                    if (isClickable && r.width >= 300 && r.height >= 36 && r.height <= 165 && (r.width / r.height) >= 4.5) {
                                        isWideClickableGif = true;
                                    }
                                }
                                if (isExplicitAdImg || isWideClickableGif) {
                                    const hideTarget = (p.tagName === 'DIV' && pText === '' && p.querySelectorAll('img').length === 1) ? p : img;
                                    hideEl(hideTarget);
                                    collapseEmptyParents(hideTarget);
                                }
                            }
                            // Remove small "Pasang Iklan" / "Advertise Here" sidebar boxes
                            const headings = document.querySelectorAll('h3, h4, .sidebar-title, .widget-title');
                            for (let i = 0; i < headings.length; ++i) {
                                const ht = (headings[i].textContent || '').replace(/\s+/g, ' ').trim().toLowerCase();
                                if (/^(?:pasang\s+iklan|space\s+iklan|advertise\s+here)$/.test(ht)) {
                                    const box = headings[i].closest('.side, .widget, aside > div');
                                    if (box && !box.querySelector('video, iframe, article, main, input, form') && box.querySelectorAll('a[href]').length <= 4) {
                                        hideEl(box);
                                    }
                                }
                            }
                            // Fixed/sticky bottom or top external banner bars (including absolute bottom bars inside fixed inset-0 wrappers)
                            const vw = window.innerWidth || document.documentElement.clientWidth || 0;
                            const vh = window.innerHeight || document.documentElement.clientHeight || 0;
                            if (vw >= 300 && vh >= 300) {
                                const boxes = document.querySelectorAll('div, aside, section, footer');
                                for (let i = 0; i < boxes.length; ++i) {
                                    const el = boxes[i];
                                    if (!el || el.style.display === 'none' || el.id === '__adenix_watch_toast__') continue;
                                    if (el.querySelector('video, iframe, input, form, nav')) continue;
                                    const cs = getComputedStyle(el);
                                    if (cs.position !== 'fixed' && cs.position !== 'sticky' && cs.position !== 'absolute') continue;
                                    if (cs.position === 'absolute') {
                                        const p = el.parentElement;
                                        if (!p || getComputedStyle(p).position !== 'fixed') continue;
                                    }
                                    const r = el.getBoundingClientRect();
                                    if (r.height < 25 || r.height > 260 || r.width < vw * 0.35) continue;
                                    const nearBottom = (vh - r.bottom) <= 50;
                                    const nearTop = r.top <= 50 && cs.position === 'fixed';
                                    if (!nearBottom && !nearTop) continue;
                                    const barLinks = el.querySelectorAll('a[href] img');
                                    let isBannerBar = false;
                                    for (let j = 0; j < barLinks.length; ++j) {
                                        const bImg = barLinks[j];
                                        const bA = bImg.closest('a[href]');
                                        if (!bA) continue;
                                        if (isAdLink(bA, bImg)) { isBannerBar = true; break; }
                                        let bu;
                                        try { bu = new URL(bA.href, location.href); } catch(_) { continue; }
                                        const bh = (bu.hostname || '').toLowerCase();
                                        if (!bh || bh === curHost || isTrustedHrefHost(bh)) continue;
                                        const bSrc = (bImg.currentSrc || bImg.src || '').toLowerCase();
                                        const br = bImg.getBoundingClientRect();
                                        const isWide = (br.width >= 160 && br.height >= 25 && (br.width / br.height) >= 2.8);
                                        if (bSrc.includes('.gif') || isWide) { isBannerBar = true; break; }
                                    }
                                    if (!isBannerBar) {
                                        // Also detect fixed sticky bars wrapping JS-click GIF/ad-path images (no <a>)
                                        const barImgs = el.querySelectorAll('img');
                                        for (let j = 0; j < barImgs.length; ++j) {
                                            const bi = barImgs[j];
                                            const bs = (bi.currentSrc || bi.src || bi.getAttribute('data-src') || '').toLowerCase();
                                            if (bs && (bs.includes('/sda/') || bs.includes('/ikln/') || bs.includes('/iklan/') || bs.includes('/nalki/'))) {
                                                isBannerBar = true; break;
                                            }
                                            if (bs && bs.includes('.gif')) {
                                                const br = bi.getBoundingClientRect();
                                                const bp = bi.parentElement;
                                                const isClickable = bp && (getComputedStyle(bp).cursor === 'pointer' || (bp.className || '').toString().includes('cursor-pointer') || bp.hasAttribute('onclick'));
                                                if (isClickable && br.width >= 200 && br.height >= 30 && (br.width / Math.max(1, br.height)) >= 3.2) {
                                                    isBannerBar = true; break;
                                                }
                                            }
                                        }
                                    }
                                    if (isBannerBar) {
                                        hideEl(el);
                                    }
                                }
                                // Universal empty fullscreen dark popup overlay killer (leftover backdrops & fake 'X' traps after ad images are hidden)
                                const overlays = document.querySelectorAll('div, section, aside');
                                for (let i = 0; i < overlays.length; ++i) {
                                    const el = overlays[i];
                                    if (!el || el.style.display === 'none' || el.id === '__adenix_watch_toast__' || el.id === 'menus') continue;
                                    const cs = getComputedStyle(el);
                                    if (cs.position !== 'fixed') continue;
                                    const zi = parseInt(cs.zIndex || '0', 10);
                                    if (!(zi >= 1000)) continue;
                                    const r = el.getBoundingClientRect();
                                    if (r.width < vw * 0.5 || r.height < vh * 0.5) continue;
                                    if (el.querySelector('video, iframe, input, form, nav')) continue;
                                    if (hasVisibleImg(el)) continue;
                                    const vt = getVisibleTextWithoutStyle(el);
                                    if (vt === '' || vt === 'close' || vt === 'tutup' || vt === 'iklan' || vt === 'ad' || vt === 'ads') {
                                        hideEl(el);
                                    }
                                }
                            }
                        } catch(_) {}
                    };
                    if (document.readyState !== 'loading') stripGamblingImageBanners();
                    else document.addEventListener('DOMContentLoaded', stripGamblingImageBanners, { once: true });
                    window.addEventListener('load', stripGamblingImageBanners, { once: true });
                    setTimeout(stripGamblingImageBanners, 800);
                    setTimeout(stripGamblingImageBanners, 2200);
                    setTimeout(stripGamblingImageBanners, 4500);

                    // 2. YouTube, JWPlayer VAST & HTML5 Video Ad Blocker / Auto-Skip
                    // 2A. Strip JWPlayer advertising/VAST config cleanly via Proxy before player setup
                    try {
                        if (shieldsActive() && (location.protocol === 'http:' || location.protocol === 'https:') &&
                            !window.__adenixJwpGuard && typeof Proxy !== 'undefined') {
                            window.__adenixJwpGuard = true;
                            const stripAdv = function(cfg) {
                                try {
                                    if (cfg && typeof cfg === 'object') {
                                        if ('advertising' in cfg) delete cfg.advertising;
                                        if ('adschedule' in cfg) delete cfg.adschedule;
                                        if (cfg.plugins && typeof cfg.plugins === 'object') {
                                            for (const pk of Object.keys(cfg.plugins)) {
                                                if (/vast|ima|googima|ads|vpaid/i.test(pk)) delete cfg.plugins[pk];
                                            }
                                        }
                                    }
                                } catch(_) {}
                                return cfg;
                            };
                            const wrapInstance = function(inst) {
                                try {
                                    if (!inst || typeof inst !== 'object' || inst.__adenixWrapped) return inst;
                                    inst.__adenixWrapped = true;
                                    if (typeof inst.setup === 'function') {
                                        const origSetup = inst.setup.bind(inst);
                                        inst.setup = function(cfg) {
                                            return origSetup(stripAdv(cfg));
                                        };
                                    }
                                    if (typeof inst.playAd === 'function') {
                                        inst.playAd = function() { return inst; };
                                    }
                                    if (typeof inst.on === 'function') {
                                        const origOn = inst.on.bind(inst);
                                        inst.on = function(ev, cb) {
                                            if (ev === 'adBlock') return inst;
                                            return origOn(ev, cb);
                                        };
                                    }
                                } catch(_) {}
                                return inst;
                            };
                            let _realJwp = window.jwplayer;
                            const makeProxy = function(fn) {
                                if (typeof fn !== 'function' || fn.__adenixJwpProxy) return fn;
                                const px = new Proxy(fn, {
                                    apply(target, thisArg, argList) {
                                        const res = Reflect.apply(target, thisArg, argList);
                                        return wrapInstance(res);
                                    },
                                    set(target, prop, value) {
                                        if (prop === 'defaults' && value && typeof value === 'object') stripAdv(value);
                                        return Reflect.set(target, prop, value);
                                    }
                                });
                                try { px.__adenixJwpProxy = true; } catch(_) {}
                                return px;
                            };
                            if (typeof _realJwp === 'function') {
                                _realJwp = makeProxy(_realJwp);
                            }
                            Object.defineProperty(window, 'jwplayer', {
                                configurable: true,
                                enumerable: true,
                                get() { return _realJwp; },
                                set(val) {
                                    _realJwp = (typeof val === 'function') ? makeProxy(val) : val;
                                }
                            });
                        }
                    } catch(_) {}

                    // 2B. Auto-Skip & Fast-Forward fallback for YouTube / JWPlayer / Video.js / VAST pre-rolls
                    let wasAdPlaying = false;
                    setInterval(function() {
                        try {
                            if (!shieldsActive()) return;
                            // A. Instantly click modern and legacy skip buttons (YouTube, JWPlayer, Video.js, custom)
                            const skipButtons = [
                                '.ytp-ad-skip-button', '.ytp-ad-skip-button-modern',
                                '.ytp-skip-ad-button', '.videoAdUiSkipButton',
                                'button.ytp-ad-skip-button-text', '.ytp-ad-skip-button-container',
                                '.jw-skip', '.jw-skip-icon', '.vjs-skip-button',
                                '[class*="skip-ad"]', '[class*="skip_ad"]', '.ad-skip-button'
                            ];
                            for (let s = 0; s < skipButtons.length; ++s) {
                                const btn = document.querySelector(skipButtons[s]);
                                if (btn && btn.offsetParent !== null) {
                                    btn.click();
                                    break;
                                }
                            }

                            // B. Handle active in-stream / pre-roll ad without corrupting media buffers
                            const adShowing = document.querySelector('.ad-showing, .ad-interrupting, .jw-flag-ads, .vjs-ad-playing, .ima-ad-container');
                            const v = document.querySelector('video');
                            if (adShowing && v) {
                                wasAdPlaying = true;
                                v.muted = true;
                                // 8x speed is hardware-safe across all Intel, AMD, and NVIDIA video decoders
                                if (v.playbackRate < 8.0) {
                                    v.playbackRate = 8.0;
                                }
                                // Advance only if media buffer is ready (HAVE_CURRENT_DATA or higher)
                                if (v.readyState >= 2 && isFinite(v.duration) && v.duration > 0 && (v.duration - v.currentTime) > 0.3) {
                                    v.currentTime = v.duration - 0.1;
                                }
                            } else if (wasAdPlaying && v) {
                                // Ad completed -> restore playback speed and un-mute smoothly
                                wasAdPlaying = false;
                                if (v.playbackRate > 1.0) {
                                    v.playbackRate = 1.0;
                                }
                                v.muted = false;
                            }
                        } catch(e) {}
                    }, 400);

                    // 3. Suppress Anti-Adblock Warning Modals & Lockups (Precision-targeted)
                    const suppressModals = function() {
                        if (!shieldsActive()) return;
                        const specificSelectors = [
                            'ytd-popup-container tp-yt-paper-dialog:has(#feedback)',
                            'ytd-enforcement-message-view-model',
                            '#adblock-overlay', '#antiadblock', '.anti-adblock-modal',
                            '#adblockModal', '.adblock-warning-popup',
                            '.modal-adblock', '#anti-adblock-overlay', '.adb-banner', '.adb-overlay'
                        ];
                        let hidAnyModal = false;
                        for (let i = 0; i < specificSelectors.length; ++i) {
                            try {
                                const els = document.querySelectorAll(specificSelectors[i]);
                                for (let j = 0; j < els.length; ++j) {
                                    const tag = (els[j].tagName || '').toLowerCase();
                                    if (tag === 'body' || tag === 'html' || tag === 'ytd-app' || els[j].id === 'content') {
                                        continue;
                                    }
                                    if (els[j].style.display !== 'none') {
                                        hidAnyModal = true;
                                    }
                                    els[j].style.setProperty('display', 'none', 'important');
                                    els[j].style.setProperty('visibility', 'hidden', 'important');
                                    els[j].style.setProperty('pointer-events', 'none', 'important');
                                }
                            } catch(e) {}
                        }
                        try {
                            const ytPlayBtn = document.querySelector('tp-yt-paper-dialog #play-button, ytd-enforcement-message-view-model button');
                            if (ytPlayBtn) {
                                ytPlayBtn.click();
                                hidAnyModal = true;
                            }
                        } catch(e) {}
                        if (hidAnyModal && document.body && document.body.style.overflow === 'hidden') {
                            document.body.style.setProperty('overflow', 'auto', 'important');
                        }
                    };
                    setInterval(suppressModals, 1000);

                    // 4. Popunder, Affiliate Redirect & Invisible Click-Trap Defense
                    const shouldBlockLinkNavigation = function(rawHref) {
                        if (!rawHref) return false;
                        const h = String(rawHref).toLowerCase();
                        if (h.startsWith('javascript:') || h.startsWith('#') || h.startsWith('blob:') || h.startsWith('data:')) return false;
                        if (isOAuthUrl(h)) return false;
                        if (window.location.hostname.includes('filedon') && !h.includes('filedon.co')) return true;
                        if (isAdTrapUrl(h) || isDgaAdUrl(rawHref)) return true;
                        if (isAffiliateUrl(h) && isCrossOrigin(rawHref)) return true;
                        if (isCrossOrigin(rawHref) && /(?:\/register\/?\?(?:[^#]*&)?ref=|register&ref=)/i.test(h)) return true;
                        return false;
                    };
                    const stripClickjackOverlays = function() {
                        try {
                            if (!shieldsActive() || !isEmbedOrVideoPage()) return;
                            const vw = window.innerWidth || document.documentElement.clientWidth || 0;
                            const vh = window.innerHeight || document.documentElement.clientHeight || 0;
                            if (vw < 200 || vh < 200) return;
                            const nodes = document.querySelectorAll('div, a, section, ins');
                            for (let i = 0; i < nodes.length; ++i) {
                                const el = nodes[i];
                                if (!el || el.id === 'vv-vpn' || el.id === 'player' || el.id === 'videq_iframe') continue;
                                if (el.classList && (el.classList.contains('video-link') || el.classList.contains('video-content'))) continue;
                                if (el.querySelector && el.querySelector('video, iframe[id="videq_iframe"], iframe.vv-player')) continue;
                                const cs = getComputedStyle(el);
                                if (cs.position !== 'fixed') continue;
                                const zi = parseInt(cs.zIndex || '0', 10);
                                if (!(zi >= 2147480000)) continue;
                                const r = el.getBoundingClientRect();
                                const coversWide = (r.width >= vw * 0.7 && r.height >= vh * 0.5);
                                const isInvisible = (parseFloat(cs.opacity || '1') <= 0.05) ||
                                                    (cs.backgroundColor === 'rgba(0, 0, 0, 0)' || cs.backgroundColor === 'transparent');
                                if (coversWide && isInvisible) {
                                    el.style.setProperty('display', 'none', 'important');
                                    el.style.setProperty('pointer-events', 'none', 'important');
                                    el.remove();
                                }
                            }
                        } catch(_) {}
                    };
                    setInterval(stripClickjackOverlays, 600);
                    document.addEventListener('click', function(e) {
                        try {
                            if (!shieldsActive()) return;
                            const link = e.target.closest('a');
                            if (link && link.href && !link.hasAttribute('data-adenix-native-download')) {
                                if ((window.location.hostname.includes('filedon') && link.target === '_blank' && !link.href.toLowerCase().includes('filedon.co')) ||
                                    shouldBlockLinkNavigation(link.href)) {
                                    e.preventDefault();
                                    e.stopPropagation();
                                    e.stopImmediatePropagation();
                                    link.remove();
                                    return false;
                                }
                            }
                        } catch(err) {}
                    }, true);
                    const origAnchorClick = HTMLAnchorElement.prototype.click;
                    HTMLAnchorElement.prototype.click = function() {
                        try {
                            if (shieldsActive() && !this.hasAttribute('data-adenix-native-download')) {
                                const h = String(this.href || '');
                                const isBlank = (this.target === '_blank');
                                if (shouldBlockLinkNavigation(h) || (isBlank && isEmbedOrVideoPage() && isCrossOrigin(h) && !isOAuthUrl(h.toLowerCase()))) {
                                    return;
                                }
                            }
                        } catch(_) {}
                        return origAnchorClick.apply(this, arguments);
                    };

                    // 5. Intercept window.open popunders (return stealth fake Window stub so anti-adblock cannot detect blocking)
                    const origOpen = window.open;
                    window.open = function(url, target, features) {
                        if (shieldsActive()) {
                            const uStr = (url && typeof url === 'string') ? url : '';
                            const uLower = uStr.toLowerCase();
                            if (!isOAuthUrl(uLower)) {
                                if (window.location.hostname.includes('filedon')) {
                                    return createFakePopupWindow(uStr);
                                }
                                if (uLower && (isAdTrapUrl(uLower) || isDgaAdUrl(uStr) || (isAffiliateUrl(uLower) && isCrossOrigin(uStr)))) {
                                    return createFakePopupWindow(uStr);
                                }
                                if (isEmbedOrVideoPage() && (!uStr || uLower === 'about:blank' || isCrossOrigin(uStr))) {
                                    return createFakePopupWindow(uStr);
                                }
                            }
                        }
                        return origOpen.apply(this, arguments);
                    };

                    // 6. Middle-click (scroll wheel click) on link -> open in new background tab (tab utama tetap aktif)
                    document.addEventListener('auxclick', function(e) {
                        if (e.button === 1) {
                            try {
                                const link = e.target.closest('a');
                                if (link && link.href && !link.href.startsWith('javascript:') && !link.href.startsWith('#')) {
                                    e.preventDefault();
                                    e.stopPropagation();
                                    const rawTitle = (link.textContent || link.title || '').replace(/\s+/g, ' ').trim();
                                    const title = rawTitle.length > 50 ? rawTitle.substring(0, 50) + '...' : rawTitle;
                                    if (window.chrome && window.chrome.webview) {
                                        window.chrome.webview.postMessage(JSON.stringify({
                                            action: 'openNewBackgroundTab',
                                            url: link.href,
                                            title: title
                                        }));
                                    }
                                }
                            } catch(err) {}
                        }
                    }, true);
                } catch(e) {}
            })();)JS";

    webview_->AddScriptToExecuteOnDocumentCreated(
        stealthScript,
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; })
            .Get());

    // 0A. Zero-nonce Video Watch History relay for cross-origin iframe players
    // (Blogger, JWPlayer, Video.js, HLS embeds). Zero setInterval, zero MutationObserver.
    // Child frames never receive watchNonce_; they only relay playback timestamps to window.top.
    const wchar_t *watchFrameRelayScript = LR"JS((function() {
  try {
    if (window.top === window) return;
    if (location.protocol !== 'http:' && location.protocol !== 'https:') return;
    if (window.__adenixWatchFrameInit) return;
    window.__adenixWatchFrameInit = true;
    let activeVideo = null;
    let resumedFromTop = false;
    function postToTop(payload) {
      try { window.top.postMessage(Object.assign({ __adenixWatchFrame: true }, payload), '*'); } catch(_) {}
    }
    function sendFrameProgress(v, force) {
      try {
        if (!v) return;
        const pos = Number(v.currentTime || 0);
        const dur = isFinite(v.duration) ? Number(v.duration || 0) : 0;
        if (!isFinite(pos) || pos < 5) return;
        if (dur > 0 && dur < 20) return;
        postToTop({ type: 'progress', pos: Math.round(pos * 10) / 10, dur: Math.round(dur * 10) / 10, force: !!force });
      } catch(_) {}
    }
    function bindFrameVideo(v) {
      if (!v || v.tagName !== 'VIDEO') return;
      const d = v.duration;
      if (isFinite(d) && d > 0 && d < 20) return;
      activeVideo = v;
      if (!v.__adenixFrameBound) {
        v.__adenixFrameBound = true;
        v.__adenixFrameLastSent = 0;
        v.addEventListener('timeupdate', function() {
          const now = Date.now();
          if (now - (v.__adenixFrameLastSent || 0) >= 8000) {
            v.__adenixFrameLastSent = now;
            sendFrameProgress(v, false);
          }
        }, { passive: true });
        v.addEventListener('pause', function() { sendFrameProgress(v, true); }, { passive: true });
        v.addEventListener('ended', function() { sendFrameProgress(v, true); }, { passive: true });
      }
      if (!resumedFromTop) {
        postToTop({ type: 'ready' });
      }
    }
    document.addEventListener('play', function(e) {
      if (e && e.target && e.target.tagName === 'VIDEO') bindFrameVideo(e.target);
    }, true);
    document.addEventListener('loadedmetadata', function(e) {
      if (e && e.target && e.target.tagName === 'VIDEO') bindFrameVideo(e.target);
    }, true);
    window.addEventListener('pagehide', function() { sendFrameProgress(activeVideo, true); }, { passive: true });
    document.addEventListener('visibilitychange', function() { if (document.hidden) sendFrameProgress(activeVideo, true); }, { passive: true });
    window.addEventListener('message', function(ev) {
      try {
        if (!ev || ev.source !== window.top || !ev.data || ev.data.__adenixWatchCmd !== 'seek') return;
        const sec = Number(ev.data.sec);
        if (!isFinite(sec) || sec < 0) return;
        const v = activeVideo || document.querySelector('video');
        if (!v) return;
        const apply = function() {
          try {
            const d = v.duration;
            if (sec > 0 && isFinite(d) && d > 0 && sec >= d - 10) return;
            v.currentTime = sec;
            resumedFromTop = true;
          } catch(_) {}
        };
        if (v.readyState >= 1) apply();
        else v.addEventListener('loadedmetadata', apply, { once: true });
      } catch(_) {}
    }, false);
  } catch(_) {}
})();)JS";

    webview_->AddScriptToExecuteOnDocumentCreated(
        watchFrameRelayScript,
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; })
            .Get());

    // 0B. Chrome Web Store Integration & Extension Installer
    const wchar_t *cwsScript = LR"JS(
            (function() {
                try {
                    let installedExtMap = {};

                    function getExtId() {
                        try {
                            const p = window.location.pathname || '';
                            const h = window.location.href || '';
                            let m = p.match(/\/detail\/(?:[^\/]+\/)?([a-z]{32})/i);
                            if (m) return m[1];
                            m = h.match(/\/detail\/(?:[^\/]+\/)?([a-z]{32})/i);
                            return m ? m[1] : null;
                        } catch(e) { return null; }
                    }

                    function isCws() {
                        try {
                            const host = (window.location.hostname || '').toLowerCase();
                            return host === 'chromewebstore.google.com' || host === 'chrome.google.com';
                        } catch(e) { return false; }
                    }

                    function triggerInstall(extId) {
                        if (!extId) extId = getExtId();
                        if (!extId) return;

                        let name = '';
                        try {
                            const h1 = document.querySelector('h1');
                            if (h1) name = h1.textContent.trim();
                        } catch(e) {}
                        if (!name) name = (document.title || '').split(' - ')[0].trim();

                        const bBtn = document.getElementById('adenix-cws-install-btn');
                        if (bBtn) {
                            const bar = document.getElementById('adenix-cws-bar');
                            if (bar) bar.dataset.renderedState = 'installing:' + extId.toLowerCase();
                            bBtn.innerHTML = '⏳ Mengunduh & Memasang ke Adenix...';
                            bBtn.style.background = '#0284c7';
                            bBtn.disabled = true;
                        }

                        try {
                            const buttons = document.querySelectorAll('button, [role="button"]');
                            for (let b of buttons) {
                                const t = (b.textContent || '').toLowerCase();
                                if (t.includes('add to chrome') || t.includes('tambahkan ke chrome')) {
                                    b.textContent = '⏳ Memasang ke Adenix...';
                                }
                            }
                        } catch(e) {}

                        if (window.chrome && window.chrome.webview) {
                            window.chrome.webview.postMessage(JSON.stringify({
                                action: 'installCuratedExtension',
                                id: extId,
                                name: name
                            }));
                        }
                    }

                    function updatePageButtons() {
                        if (!isCws()) return;
                        const extId = getExtId();
                        if (!extId) return;
                        const extIdLower = extId.toLowerCase();
                        const isInstalled = !!installedExtMap[extIdLower] ||
                            (extIdLower === 'cjpalhdlnbpafiamejdnhcphjbkeiagm' &&
                             (!!installedExtMap['odfafepnkmbhccpbejgmiehpchacaeak'] ||
                              !!installedExtMap['ddkjiahejlhfcafbddmgiahcphecmpfh']));
                        try {
                            const buttons = document.querySelectorAll('button, [role="button"]');
                            for (let b of buttons) {
                                if (b.id && b.id.startsWith('adenix-cws-')) continue;
                                const t = (b.textContent || '').trim().toLowerCase();
                                const aria = (b.getAttribute('aria-label') || '').trim().toLowerCase();
                                if (t.includes('add to chrome') || t.includes('tambahkan ke chrome') ||
                                    t.includes('terpasang di adenix') ||
                                    aria.includes('add to chrome') || aria.includes('tambahkan ke chrome')) {
                                    if (isInstalled) {
                                        b.innerHTML = '<span style="display:flex;align-items:center;gap:6px;font-weight:700;">✅ Terpasang di Adenix</span>';
                                        b.style.background = '#10b981';
                                        b.style.borderColor = '#059669';
                                        b.style.color = '#ffffff';
                                    } else if (t.includes('terpasang di adenix')) {
                                        b.innerHTML = '<span>Add to Chrome</span>';
                                        b.style.background = '';
                                        b.style.borderColor = '';
                                        b.style.color = '';
                                    }
                                }
                            }
                        } catch(e) {}
                    }

                    function injectBar() {
                        if (!isCws()) return;
                        const extId = getExtId();
                        if (!extId) {
                            const old = document.getElementById('adenix-cws-bar');
                            if (old) old.remove();
                            if (document.body && document.body.style.paddingTop === '52px') {
                                document.body.style.paddingTop = '';
                            }
                            return;
                        }

                        const extIdLower = extId.toLowerCase();
                        const isInstalled = !!installedExtMap[extIdLower] ||
                            (extIdLower === 'cjpalhdlnbpafiamejdnhcphjbkeiagm' &&
                             (!!installedExtMap['odfafepnkmbhccpbejgmiehpchacaeak'] ||
                              !!installedExtMap['ddkjiahejlhfcafbddmgiahcphecmpfh']));
                        const desiredState = (isInstalled ? 'installed:' : 'available:') + extId.toLowerCase();
                        let bar = document.getElementById('adenix-cws-bar');
                        if (bar && (bar.dataset.renderedState === desiredState || bar.dataset.renderedState === ('installing:' + extId.toLowerCase()))) {
                            if (document.body && document.body.style.paddingTop !== '52px') {
                                document.body.style.paddingTop = '52px';
                            }
                            return;
                        }
                        if (!bar) {
                            bar = document.createElement('div');
                            bar.id = 'adenix-cws-bar';
                            bar.style.cssText = [
                                'position: fixed !important',
                                'top: 0 !important',
                                'left: 0 !important',
                                'right: 0 !important',
                                'width: 100% !important',
                                'height: 52px !important',
                                'background: linear-gradient(90deg, #090d16 0%, #172554 50%, #0c4a6e 100%) !important',
                                'border-bottom: 2px solid #00f2fe !important',
                                'display: flex !important',
                                'align-items: center !important',
                                'justify-content: space-between !important',
                                'padding: 0 24px !important',
                                'box-sizing: border-box !important',
                                'z-index: 2147483647 !important',
                                'font-family: system-ui, -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif !important',
                                'box-shadow: 0 6px 24px rgba(0,0,0,0.7) !important',
                                'color: #f8fafc !important'
                            ].join(';');

                            const target = document.body || document.documentElement;
                            if (target) {
                                target.prepend(bar);
                            }
                        }
                        bar.dataset.renderedState = desiredState;

                        if (isInstalled) {
                            bar.innerHTML = `
                                <div style="display:flex;align-items:center;gap:14px;">
                                    <div style="width:32px;height:32px;background:linear-gradient(135deg,#10b981,#059669);border-radius:9px;display:flex;align-items:center;justify-content:center;font-size:18px;box-shadow:0 0 12px rgba(16,185,129,0.5);">✓</div>
                                    <div>
                                        <div style="font-weight:700;font-size:14px;color:#f8fafc;letter-spacing:-0.01em;display:flex;align-items:center;gap:8px;">
                                            <span>ADENIX EXTENSION ASSISTANT</span>
                                            <span style="background:rgba(16,185,129,0.2);color:#34d399;padding:2px 8px;border-radius:6px;font-size:11px;font-weight:600;border:1px solid rgba(16,185,129,0.4);">✓ Terpasang & Aktif</span>
                                        </div>
                                        <div style="font-size:11.5px;color:#94a3b8;margin-top:2px;">
                                            Ekstensi ini sudah terpasang dan aktif di Adenix Browser.
                                        </div>
                                    </div>
                                </div>
                                <div style="display:flex;align-items:center;gap:10px;">
                                    <button id="adenix-cws-manage-btn" style="
                                        background: rgba(255,255,255,0.12) !important;
                                        color: #ffffff !important;
                                        border: 1px solid rgba(255,255,255,0.25) !important;
                                        border-radius: 9999px !important;
                                        padding: 8px 18px !important;
                                        font-weight: 600 !important;
                                        font-size: 13px !important;
                                        cursor: pointer !important;
                                        outline: none !important;
                                    ">
                                        ⚙️ Kelola Ekstensi
                                    </button>
                                    <button id="adenix-cws-remove-btn" style="
                                        background: rgba(239, 68, 68, 0.2) !important;
                                        color: #f87171 !important;
                                        border: 1px solid rgba(239, 68, 68, 0.4) !important;
                                        border-radius: 9999px !important;
                                        padding: 8px 18px !important;
                                        font-weight: 600 !important;
                                        font-size: 13px !important;
                                        cursor: pointer !important;
                                        outline: none !important;
                                    ">
                                        🗑️ Copot
                                    </button>
                                </div>
                            `;

                            const mBtn = document.getElementById('adenix-cws-manage-btn');
                            if (mBtn) {
                                mBtn.onclick = function(e) {
                                    e.preventDefault();
                                    e.stopPropagation();
                                    if (window.chrome && window.chrome.webview) {
                                        window.chrome.webview.postMessage(JSON.stringify({ action: 'openExtensions' }));
                                    }
                                };
                            }
                            const rBtn = document.getElementById('adenix-cws-remove-btn');
                            if (rBtn) {
                                rBtn.onclick = function(e) {
                                    e.preventDefault();
                                    e.stopPropagation();
                                    if (confirm('Apakah Anda ingin mencopot ekstensi ini dari Adenix Browser?')) {
                                        if (window.chrome && window.chrome.webview) {
                                            window.chrome.webview.postMessage(JSON.stringify({ action: 'removeExtension', id: extId }));
                                        }
                                    }
                                };
                            }
                        } else {
                            bar.innerHTML = `
                                <div style="display:flex;align-items:center;gap:14px;">
                                    <div style="width:32px;height:32px;background:linear-gradient(135deg,#00f2fe,#2563eb);border-radius:9px;display:flex;align-items:center;justify-content:center;font-size:18px;box-shadow:0 0 12px rgba(0,242,254,0.6);">⚡</div>
                                    <div>
                                        <div style="font-weight:700;font-size:14px;color:#f8fafc;letter-spacing:-0.01em;display:flex;align-items:center;gap:8px;">
                                            <span>ADENIX EXTENSION ASSISTANT</span>
                                            <span style="background:rgba(0,242,254,0.15);color:#38bdf8;padding:2px 8px;border-radius:6px;font-size:11px;font-weight:600;border:1px solid rgba(0,242,254,0.3);">Kompatibel Penuh</span>
                                        </div>
                                        <div style="font-size:11.5px;color:#94a3b8;margin-top:2px;">
                                            Klik tombol di samping atau tombol "Add to Chrome" di bawah untuk memasang ekstensi ini.
                                        </div>
                                    </div>
                                </div>
                                <div style="display:flex;align-items:center;gap:12px;">
                                    <button id="adenix-cws-install-btn" style="
                                        background: linear-gradient(135deg, #00f2fe, #2563eb) !important;
                                        color: #ffffff !important;
                                        border: none !important;
                                        border-radius: 9999px !important;
                                        padding: 9px 24px !important;
                                        font-weight: 700 !important;
                                        font-size: 13.5px !important;
                                        cursor: pointer !important;
                                        box-shadow: 0 2px 14px rgba(0, 242, 254, 0.45) !important;
                                        transition: transform 0.15s ease !important;
                                        outline: none !important;
                                    ">
                                        ⚡ Pasang ke Adenix Browser
                                    </button>
                                </div>
                            `;

                            const btn = document.getElementById('adenix-cws-install-btn');
                            if (btn) {
                                btn.onclick = function(e) {
                                    e.preventDefault();
                                    e.stopPropagation();
                                    triggerInstall(extId);
                                };
                                btn.onmouseenter = function() { btn.style.transform = 'scale(1.04)'; };
                                btn.onmouseleave = function() { btn.style.transform = 'scale(1)'; };
                            }
                        }

                        if (document.body) {
                            if (bar.parentElement !== document.body) {
                                document.body.prepend(bar);
                            }
                            document.body.style.paddingTop = '52px';
                        }
                    }

                    function setupListeners() {
                        if (window.__adenixCwsInitialized) return;
                        window.__adenixCwsInitialized = true;

                        document.addEventListener('click', function(e) {
                            if (!isCws()) return;
                            const extId = getExtId();
                            if (!extId) return;

                            const path = (e.composedPath && e.composedPath()) || [];
                            let isAdd = false;
                            for (let el of path) {
                                if (!el || !el.getAttribute) continue;
                                if (el.id === 'adenix-cws-install-btn') {
                                    isAdd = true;
                                    break;
                                }
                                const tag = (el.tagName || '').toLowerCase();
                                const role = (el.getAttribute('role') || '').toLowerCase();
                                const aria = (el.getAttribute('aria-label') || '').toLowerCase();
                                const txt = (el.textContent || '').trim().toLowerCase();
                                if (tag === 'button' || role === 'button' || (el.classList && el.classList.contains('gm3-button'))) {
                                    if (aria.includes('add to chrome') || aria.includes('tambahkan ke chrome') ||
                                        aria.includes('terpasang di adenix') ||
                                        txt.includes('add to chrome') || txt.includes('tambahkan ke chrome') ||
                                        txt.includes('terpasang di adenix')) {
                                        isAdd = true;
                                        break;
                                    }
                                }
                            }

                            if (!isAdd && e.target) {
                                let curr = e.target;
                                while (curr && curr !== document.body && curr !== document.documentElement) {
                                    const aria = (curr.getAttribute && curr.getAttribute('aria-label') || '').toLowerCase();
                                    const txt = (curr.textContent || '').trim().toLowerCase();
                                    if (aria.includes('add to chrome') || aria.includes('tambahkan ke chrome') ||
                                        aria.includes('terpasang di adenix') ||
                                        txt.includes('add to chrome') || txt.includes('tambahkan ke chrome') ||
                                        txt.includes('terpasang di adenix')) {
                                        isAdd = true;
                                        break;
                                    }
                                    curr = curr.parentElement;
                                }
                            }

                            if (isAdd) {
                                e.preventDefault();
                                e.stopPropagation();
                                e.stopImmediatePropagation();
                                const extIdLower = extId.toLowerCase();
                        const isInstalled = !!installedExtMap[extIdLower] ||
                            (extIdLower === 'cjpalhdlnbpafiamejdnhcphjbkeiagm' &&
                             (!!installedExtMap['odfafepnkmbhccpbejgmiehpchacaeak'] ||
                              !!installedExtMap['ddkjiahejlhfcafbddmgiahcphecmpfh']));
                                if (isInstalled) {
                                    if (confirm('Ekstensi ini sudah aktif di Adenix Browser.\nApakah Anda ingin membuka menu Ekstensi untuk mengelolanya?')) {
                                        if (window.chrome && window.chrome.webview) {
                                            window.chrome.webview.postMessage(JSON.stringify({ action: 'openExtensions' }));
                                        }
                                    }
                                } else {
                                    triggerInstall(extId);
                                }
                            }
                        }, true);

                        if (window.chrome && window.chrome.webview) {
                            window.chrome.webview.addEventListener('message', function(event) {
                                let data = event.data;
                                if (typeof data === 'string') {
                                    try { data = JSON.parse(data); } catch(e) {}
                                }
                                if (data && (data.type === 'installedExtensionsResult' || data.type === 'installedExtensionsList')) {
                                    const list = data.extensions || data.items || [];
                                    installedExtMap = {};
                                    for (let it of list) {
                                        if (it.id) installedExtMap[it.id.toLowerCase()] = true;
                                    }
                                    injectBar();
                                    updatePageButtons();
                                }
                                if (data && data.type === 'extensionOperationResult') {
                                    const b = document.getElementById('adenix-cws-bar');
                                    if (b) b.dataset.renderedState = '';
                                    if (window.chrome && window.chrome.webview) {
                                        window.chrome.webview.postMessage(JSON.stringify({ action: 'getInstalledExtensions' }));
                                    }
                                }
                            });
                        }

                        const origPush = history.pushState;
                        history.pushState = function() {
                            origPush.apply(this, arguments);
                            setTimeout(function() {
                                injectBar();
                                updatePageButtons();
                            }, 150);
                        };
                        const origReplace = history.replaceState;
                        history.replaceState = function() {
                            origReplace.apply(this, arguments);
                            setTimeout(function() {
                                injectBar();
                                updatePageButtons();
                            }, 150);
                        };
                        window.addEventListener('popstate', function() {
                            injectBar();
                            updatePageButtons();
                        });
                    }

                    function tick() {
                        if (isCws()) {
                            setupListeners();
                            injectBar();
                            updatePageButtons();
                            if (window.chrome && window.chrome.webview) {
                                if (!window.__lastExtQuery || (Date.now() - window.__lastExtQuery > 2500)) {
                                    window.__lastExtQuery = Date.now();
                                    window.chrome.webview.postMessage(JSON.stringify({ action: 'getInstalledExtensions' }));
                                }
                            }
                        }
                    }

                    tick();
                    if (document.readyState === 'loading') {
                        document.addEventListener('DOMContentLoaded', tick);
                    }
                    window.addEventListener('load', tick);
                    setInterval(tick, 750);
                } catch(err) {
                    console.error('[Adenix] CWS script error:', err);
                }
            })();
        )JS";

    webview_->AddScriptToExecuteOnDocumentCreated(
        cwsScript,
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; })
            .Get());

    // 0C. Modern Fluent Scrollbar Styling (Floating rounded pill scrollbar
    // matching modern Chrome & Edge)
    const wchar_t *scrollbarScript = LR"JS(
            (function() {
                try {
                    const scrollbarCss = `
                        ::-webkit-scrollbar {
                            width: 10px !important;
                            height: 10px !important;
                        }
                        ::-webkit-scrollbar-track {
                            background: transparent !important;
                        }
                        ::-webkit-scrollbar-thumb {
                            background-color: rgba(100, 105, 115, 0.38) !important;
                            border-radius: 9999px !important;
                            border: 2px solid transparent !important;
                            background-clip: padding-box !important;
                            min-height: 24px !important;
                            transition: background-color 0.2s ease !important;
                        }
                        ::-webkit-scrollbar-thumb:hover {
                            background-color: rgba(70, 75, 85, 0.7) !important;
                        }
                        ::-webkit-scrollbar-thumb:active {
                            background-color: rgba(40, 45, 55, 0.9) !important;
                        }
                        ::-webkit-scrollbar-corner {
                            background: transparent !important;
                        }
                        * {
                            scrollbar-width: thin !important;
                            scrollbar-color: rgba(100, 105, 115, 0.38) transparent !important;
                        }
                        @media (prefers-color-scheme: dark) {
                            ::-webkit-scrollbar-thumb {
                                background-color: rgba(255, 255, 255, 0.25) !important;
                            }
                            ::-webkit-scrollbar-thumb:hover {
                                background-color: rgba(255, 255, 255, 0.5) !important;
                            }
                            ::-webkit-scrollbar-thumb:active {
                                background-color: rgba(255, 255, 255, 0.75) !important;
                            }
                            * {
                                scrollbar-color: rgba(255, 255, 255, 0.25) transparent !important;
                            }
                        }
                    `;
                    function injectScrollbar() {
                        if (location.protocol === 'javascript:' || location.protocol === 'about:') return;
                        if (!document.head) return;
                        if (document.getElementById('__adenix_modern_scrollbar__')) return;
                        const s = document.createElement('style');
                        s.id = '__adenix_modern_scrollbar__';
                        s.textContent = scrollbarCss;
                        document.head.appendChild(s);
                    }
                    if (document.readyState === 'loading') {
                        document.addEventListener('DOMContentLoaded', injectScrollbar, { once: true });
                    }
                    if (document.head) {
                        injectScrollbar();
                    }
                } catch(e) {}
            })();
        )JS";

    webview_->AddScriptToExecuteOnDocumentCreated(
        scrollbarScript,
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; })
            .Get());

    // 0D. Enterprise AppWorks / Cordys Compatibility Guard:
    // F5 BIG-IP AVR injects <script id="f5_cspm">(function(){...}());</script>
    // into text/html XHR responses. Cordys framework.htm concatenates all
    // <script> blocks in fetched .htm libraries with "\n" (no semicolon),
    // causing ASI to invoke the preceding function expression (e.g.
    // NotificationMessage.toggleHeader) and throw TypeError, halting SSO
    // bootstrap permanently on "Loading......". Strip f5_cspm from XHR text
    // responses ONLY inside OpenText AppWorks / Cordys frames so normal sites
    // see zero prototype modifications.
    const wchar_t *enterpriseCompatScript = LR"JS(
            (function() {
                try {
                    const loc = window.location;
                    if (!loc) return;
                    let path = '';
                    if (loc.protocol === 'http:' || loc.protocol === 'https:') {
                        path = (loc.pathname || '').toLowerCase();
                    } else if ((loc.protocol === 'about:' || loc.protocol === 'javascript:') &&
                               window.parent && window.parent !== window) {
                        try {
                            const pLoc = window.parent.location;
                            if (pLoc && (pLoc.protocol === 'http:' || pLoc.protocol === 'https:')) {
                                path = (pLoc.pathname || '').toLowerCase();
                            }
                        } catch(_) {}
                    }
                    if (!path) return;
                    const isCordysFrame =
                        path.indexOf('/wcp/') !== -1 ||
                        path.indexOf('/cordys/') !== -1 ||
                        path.indexOf('/cas/xforms/') !== -1 ||
                        path.indexOf('/appworks/') !== -1 ||
                        path.endsWith('.caf') ||
                        path.endsWith('.wcp') ||
                        path.endsWith('/framework.htm');
                    if (!isCordysFrame) return;

                    const stripF5Cspm = function(val) {
                        if (typeof val !== 'string' || val.indexOf('f5_cspm') === -1) return val;
                        return val.replace(/<script\b[^>]*\bid\s*=\s*["']?f5_cspm["']?[^>]*>[\s\S]*?<\/script\s*>/gi, '');
                    };

                    const patchProp = function(proto, prop, checkTextType) {
                        const desc = Object.getOwnPropertyDescriptor(proto, prop);
                        if (!desc || typeof desc.get !== 'function' || !desc.configurable) return;
                        const origGet = desc.get;
                        Object.defineProperty(proto, prop, {
                            configurable: true,
                            enumerable: desc.enumerable,
                            get: function() {
                                const res = origGet.call(this);
                                if (checkTextType && this.responseType && this.responseType !== 'text') {
                                    return res;
                                }
                                return stripF5Cspm(res);
                            }
                        });
                    };

                    if (typeof XMLHttpRequest !== 'undefined' && XMLHttpRequest.prototype) {
                        patchProp(XMLHttpRequest.prototype, 'responseText', false);
                        patchProp(XMLHttpRequest.prototype, 'response', true);
                    }
                } catch(e) {}
            })();
        )JS";

    webview_->AddScriptToExecuteOnDocumentCreated(
        enterpriseCompatScript,
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; })
            .Get());

    auto alive = alive_;
    std::wstring nexaInitScript =
        isNexaDownEnabled_
            ? L"(function(){ try { if(document.documentElement) { "
              L"document.documentElement.dataset.nexadownEnabled = 'true'; "
              L"document.documentElement.setAttribute('data-nexadown-enabled', "
              L"'true'); } window.__ADENIX_NEXADOWN_ENABLED__ = true; } "
              L"catch(e){} })();"
            : L"(function(){ try { if(document.documentElement) { "
              L"document.documentElement.dataset.nexadownEnabled = 'false'; "
              L"document.documentElement.setAttribute('data-nexadown-enabled', "
              L"'false'); } window.__ADENIX_NEXADOWN_ENABLED__ = false; } "
              L"catch(e){} })();";
    webview_->AddScriptToExecuteOnDocumentCreated(
        nexaInitScript.c_str(),
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [this, alive](HRESULT hr, LPCWSTR id) -> HRESULT {
              if (alive && alive->load() && SUCCEEDED(hr) && id) {
                nexaInitScriptId_ = id;
              }
              return S_OK;
            })
            .Get());

    std::wstring waValStr = isWaBlurEnabled_ ? L"true" : L"false";
    std::wstring waInitScript =
        L"(function(){ try { "
        L"if (!location || location.hostname !== 'web.whatsapp.com') return; "
        L"const apply = function(){ if(document.documentElement){ "
        L"document.documentElement.dataset.wablurProfileEnabled='" +
        waValStr +
        L"'; document.documentElement.setAttribute('data-wablur-profile-enabled','" +
        waValStr +
        L"'); } }; "
        L"apply(); if(document.readyState==='loading') "
        L"document.addEventListener('DOMContentLoaded', apply, {once:true}); "
        L"window.__ADENIX_WABLUR_ENABLED__ = " +
        waValStr + L"; } catch(e){} })();";
    webview_->AddScriptToExecuteOnDocumentCreated(
        waInitScript.c_str(),
        Callback<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [this, alive](HRESULT hr, LPCWSTR id) -> HRESULT {
              if (alive && alive->load() && SUCCEEDED(hr) && id) {
                waBlurInitScriptId_ = id;
              }
              return S_OK;
            })
            .Get());

    // 1. Adenix Shields Resource Filter & Blocker (Undetectable Stealth Mode)
    webview_->AddWebResourceRequestedFilter(
        L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    webview_->add_WebResourceRequested(
        Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [this, alive](
                ICoreWebView2 *sender,
                ICoreWebView2WebResourceRequestedEventArgs *args) -> HRESULT {
              (void)sender;
              if (!alive || !alive->load())
                return S_OK;
              if (!shieldsEnabled_)
                return S_OK;

              COREWEBVIEW2_WEB_RESOURCE_CONTEXT resCtx;
              if (SUCCEEDED(args->get_ResourceContext(&resCtx)) &&
                  resCtx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT) {
                return S_OK; // Never intercept or block main top-level document
              }

              ComPtr<ICoreWebView2WebResourceRequest> request;
              if (SUCCEEDED(args->get_Request(&request)) && request) {
                PWSTR uri = nullptr;
                if (SUCCEEDED(request->get_Uri(&uri)) && uri) {
                  std::wstring reqUrl = uri;
                  CoTaskMemFree(uri);

                  if (ShieldsEngine::ShouldBlock(reqUrl, shieldsEnabled_)) {
                    if (env_) {
                      ComPtr<ICoreWebView2WebResourceResponse> response;
                      bool isScriptCtx =
                          (resCtx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_SCRIPT) ||
                          ShieldsEngine::IsScriptResource(reqUrl);
                      bool isImageCtx =
                          (resCtx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_IMAGE) ||
                          ShieldsEngine::IsImageResource(reqUrl);
                      bool isStyleCtx =
                          (resCtx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_STYLESHEET);
                      if (isScriptCtx) {
                        // Return 200 OK with benign surrogate JS (also covers extensionless ad scripts)
                        static const char DUMMY_SURROGATE_JS[] =
                            "window.canRunAds=true;window.isAdBlockActive="
                            "false;window.adblockDetected=false;window.__"
                            "adblocker=false;"
                            "if(!window.adsbygoogle)window.adsbygoogle=[];"
                            "window.adsbygoogle.push=function(){return 0;};"
                            "window.adsbygoogle.loaded=true;window.google_ad_"
                            "client=true;"
                            "window.ga=window.ga||function(f){if(typeof "
                            "f==='function')try{f();}catch(e){}};"
                            "window.gtag=window.gtag||function(){};"
                            "window.fuckAdBlock={check:function(){},on:"
                            "function(b,cb){if(!b&&cb)cb();return "
                            "this;},onDetected:function(){return "
                            "this;},onNotDetected:function(cb){if(cb)cb();"
                            "return this;}};"
                            "window.blockAdBlock=window.fuckAdBlock;"
                            "window.pbjs=window.pbjs||{que:[],"
                            "getAdserverTargeting:function(){return{};}};"
                            "window.googletag=window.googletag||{cmd:[],"
                            "enableServices:function(){},display:function(){},"
                            "pubads:function(){return{enableSingleRequest:"
                            "function(){},addService:function(){},"
                            "collapseEmptyDivs:function(){},addEventListener:"
                            "function(){}};}};";
                        IStream *pStream = SHCreateMemStream(
                            reinterpret_cast<const BYTE *>(DUMMY_SURROGATE_JS),
                            static_cast<UINT>(sizeof(DUMMY_SURROGATE_JS) - 1));
                        env_->CreateWebResourceResponse(
                            pStream, 200, L"OK",
                            L"Content-Type: application/javascript; "
                            L"charset=utf-8\r\nAccess-Control-Allow-Origin: *",
                            &response);
                        if (pStream)
                          pStream->Release();
                      } else if (isImageCtx) {
                        // Return 200 OK with 1x1 transparent PNG
                        static const unsigned char TRANSPARENT_1X1_PNG[] = {
                            0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
                            0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
                            0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                            0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
                            0x89, 0x00, 0x00, 0x00, 0x0a, 0x49, 0x44, 0x41,
                            0x54, 0x78, 0x9c, 0x63, 0x00, 0x01, 0x00, 0x00,
                            0x05, 0x00, 0x01, 0x0d, 0x0a, 0x2d, 0xb4, 0x00,
                            0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
                            0x42, 0x60, 0x82};
                        IStream *pStream = SHCreateMemStream(
                            TRANSPARENT_1X1_PNG,
                            static_cast<UINT>(sizeof(TRANSPARENT_1X1_PNG)));
                        env_->CreateWebResourceResponse(
                            pStream, 200, L"OK",
                            L"Content-Type: "
                            L"image/png\r\nAccess-Control-Allow-Origin: *",
                            &response);
                        if (pStream)
                          pStream->Release();
                      } else if (isStyleCtx) {
                        IStream *pStream = SHCreateMemStream(nullptr, 0);
                        env_->CreateWebResourceResponse(
                            pStream, 200, L"OK",
                            L"Content-Type: text/css; "
                            L"charset=utf-8\r\nAccess-Control-Allow-Origin: *",
                            &response);
                        if (pStream)
                          pStream->Release();
                      } else {
                        IStream *pStream = SHCreateMemStream(nullptr, 0);
                        env_->CreateWebResourceResponse(
                            pStream, 200, L"OK",
                            L"Content-Type: "
                            L"text/plain\r\nAccess-Control-Allow-Origin: *",
                            &response);
                        if (pStream)
                          pStream->Release();
                      }
                      if (response) {
                        args->put_Response(response.Get());
                      }
                    }
                    if (auto cb = onTrackerBlocked_) {
                      cb(reqUrl);
                    }
                    return S_OK;
                  }
                }
              }
              return S_OK;
            })
            .Get(),
        &tokenWebResourceRequested_);

    // 2. Global Keyboard Accelerators on Controller
    if (controller_) {
      controller_->add_AcceleratorKeyPressed(
          Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
              [this, alive](ICoreWebView2Controller *sender,
                            ICoreWebView2AcceleratorKeyPressedEventArgs *args)
                  -> HRESULT {
                (void)sender;
                if (!alive || !alive->load())
                  return S_OK;
                COREWEBVIEW2_KEY_EVENT_KIND kind;
                if (SUCCEEDED(args->get_KeyEventKind(&kind)) &&
                    (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ||
                     kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN)) {
                  UINT vKey = 0;
                  args->get_VirtualKey(&vKey);
                  bool isCtrl = ((GetKeyState(VK_CONTROL) & 0x8000) != 0);
                  bool isShift = ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
                  bool isAlt = ((GetKeyState(VK_MENU) & 0x8000) != 0);

                  // On PDF documents, let Ctrl+F / Ctrl+G / F3 pass directly to Chromium's native PDF viewer Find bar
                  if ((isPdfDocument_ || IsLikelyPdfUrl(currentUrl_)) &&
                      ((isCtrl && !isAlt && (vKey == 'F' || vKey == 'G')) ||
                       (!isCtrl && !isAlt && vKey == VK_F3))) {
                    args->put_Handled(FALSE);
                    return S_OK;
                  }

                  // F12 or Ctrl+Shift+I / J / C -> Open DevTools
                  if (vKey == VK_F12 ||
                      (isCtrl && isShift &&
                       (vKey == 'I' || vKey == 'J' || vKey == 'C'))) {
                    if (webview_) {
                      webview_->OpenDevToolsWindow();
                      args->put_Handled(TRUE);
                      return S_OK;
                    }
                  }

                  if (auto accCb = onAcceleratorKey_;
                      accCb && accCb(vKey, isCtrl, isShift, isAlt)) {
                    args->put_Handled(TRUE);
                    return S_OK;
                  }
                }
                return S_OK;
              })
              .Get(),
          &tokenAcceleratorKey_);

      controller_->add_ZoomFactorChanged(
          Callback<ICoreWebView2ZoomFactorChangedEventHandler>(
              [this, alive](ICoreWebView2Controller *sender,
                            IUnknown *args) -> HRESULT {
                (void)args;
                if (!alive || !alive->load())
                  return S_OK;
                double factor = 1.0;
                if (SUCCEEDED(sender->get_ZoomFactor(&factor))) {
                  if (auto zCb = onZoomChanged_) {
                    zCb(factor);
                  }
                }
                return S_OK;
              })
              .Get(),
          &tokenZoomFactorChanged_);
    }

    // 3. Download Interception (NexaDown handoff & Native DownloadManager)
    ComPtr<ICoreWebView2_4> webview4;
    if (SUCCEEDED(webview_.As(&webview4)) && webview4) {
      webview4->add_DownloadStarting(
          Callback<
              ICoreWebView2DownloadStartingEventHandler>([this, alive](
                                                             ICoreWebView2
                                                                 *sender,
                                                             ICoreWebView2DownloadStartingEventArgs
                                                                 *args)
                                                             -> HRESULT {
            (void)sender;
            if (!alive || !alive->load())
              return S_OK;
            ComPtr<ICoreWebView2DownloadOperation> op;
            if (SUCCEEDED(args->get_DownloadOperation(&op)) && op) {
              PWSTR uri = nullptr;
              op->get_Uri(&uri);
              std::wstring dUrl = uri ? uri : L"";
              CoTaskMemFree(uri);

              PWSTR resPath = nullptr;
              args->get_ResultFilePath(&resPath);
              std::wstring sFilename =
                  resPath ? std::filesystem::path(resPath).filename().wstring()
                          : L"";
              CoTaskMemFree(resPath);

              if (sFilename.empty()) {
                PWSTR cd = nullptr;
                if (SUCCEEDED(op->get_ContentDisposition(&cd)) && cd) {
                  std::wstring cdStr = cd;
                  CoTaskMemFree(cd);
                  size_t fnPos = cdStr.find(L"filename=");
                  if (fnPos != std::wstring::npos) {
                    std::wstring f = cdStr.substr(fnPos + 9);
                    if (!f.empty() && f.front() == L'\"')
                      f = f.substr(1);
                    size_t qPos = f.find(L'\"');
                    if (qPos != std::wstring::npos)
                      f = f.substr(0, qPos);
                    size_t semi = f.find(L';');
                    if (semi != std::wstring::npos)
                      f = f.substr(0, semi);
                    sFilename = f;
                  }
                }
              }

              isDownloadInProgress_ = true;
              lastDownloadTime_ = std::chrono::steady_clock::now();
              lastDownloadUrl_ = dUrl;

              std::wstring referrer = currentUrl_;
              std::wstring activeUa = GetEffectiveUserAgent();

              std::wstring mimeTypeStr;
              PWSTR mimePtr = nullptr;
              if (SUCCEEDED(op->get_MimeType(&mimePtr)) && mimePtr) {
                mimeTypeStr = mimePtr;
                CoTaskMemFree(mimePtr);
              }

              // Route executable HTTP(S) downloads through Adenix's built-in WinHTTP downloader when
              // clearnet/non-proxy mode is active so link-clicked binaries do not stall at 100% under
              // Chromium's suppressed DANGEROUS_FILE prompt. Keep Tor/proxy traffic strictly inside WebView2.
              std::wstring lowerUrl = ToLowerAscii(dUrl);
              bool isHttpUrl = (lowerUrl.rfind(L"http://", 0) == 0 ||
                                lowerUrl.rfind(L"https://", 0) == 0);
              bool shouldUseDirectHttp =
                  isHttpUrl && !isProxyMode_ &&
                  (IsChromiumDangerPromptExtension(sFilename) ||
                   IsExecutableMimeType(mimeTypeStr));

              // NEVER hand off downloads or extract session cookies to external NexaFetch in Private/Incognito/Tor/Proxy mode
              bool canTryExternal =
                  !isPrivateOrProxyContext_ &&
                  isNexaDownEnabled_ && isHttpUrl &&
                  lowerUrl.find(L".onion") == std::wstring::npos &&
                  !NexaFectIntegrationManager::IsRestrictedSessionUrl(dUrl) &&
                  !NexaFectIntegrationManager::IsRestrictedSessionUrl(referrer) &&
                  (onDownloadStartingWithContext_ || onDownloadStarting_) &&
                  NexaFectIntegrationManager::Instance().IsConnected();

              auto completeDownloadDisposition =
                  [this, alive, shouldUseDirectHttp, referrer, activeUa, mimeTypeStr](
                         ICoreWebView2DownloadStartingEventArgs *evArgs,
                         ICoreWebView2DownloadOperation *evOp,
                         bool handedOff,
                         ICoreWebView2Deferral *evDeferral,
                         const std::wstring &urlStr,
                         const std::wstring &fileStr,
                         const std::wstring &cookieHdr) {
                    if (!alive || !alive->load()) {
                      if (evDeferral) evDeferral->Complete();
                      return;
                    }
                    bool cancelledByHost = handedOff;
                    if (handedOff) {
                      evArgs->put_Cancel(TRUE);
                      evArgs->put_Handled(TRUE);
                      isDownloadInProgress_ =
                          (DownloadManager::Instance().GetActiveCount() > 0);
                    } else if (shouldUseDirectHttp) {
                      evArgs->put_Cancel(TRUE);
                      evArgs->put_Handled(TRUE);
                      cancelledByHost = true;
                      StartDirectHttpDownload(evArgs, evOp, urlStr, fileStr,
                                              referrer, cookieHdr, activeUa,
                                              mimeTypeStr);
                    } else {
                      AttachNativeDownloadTracking(evArgs, evOp, urlStr, fileStr, mimeTypeStr);
                    }
                    if (evDeferral) {
                      evDeferral->Complete();
                    }
                    if (cancelledByHost) {
                      if (auto lCb = onLoadingChanged_) {
                        lCb(false);
                      }
                      if (isPopupWindow_ && !hasCommittedDocument_ &&
                          onWindowCloseRequested_) {
                        onWindowCloseRequested_();
                      }
                    }
                  };

              if (canTryExternal || shouldUseDirectHttp) {
                ComPtr<ICoreWebView2_2> webview2;
                ComPtr<ICoreWebView2CookieManager> cookieMgr;
                ComPtr<ICoreWebView2Deferral> deferral;
                if (SUCCEEDED(webview_.As(&webview2)) && webview2 &&
                    SUCCEEDED(webview2->get_CookieManager(&cookieMgr)) &&
                    cookieMgr && SUCCEEDED(args->GetDeferral(&deferral)) &&
                    deferral) {
                  ComPtr<ICoreWebView2DownloadStartingEventArgs> argsRef(args);
                  ComPtr<ICoreWebView2DownloadOperation> opRef(op);
                  HRESULT hrCookies = cookieMgr->GetCookies(
                      dUrl.c_str(),
                      Callback<ICoreWebView2GetCookiesCompletedHandler>(
                          [this, alive, completeDownloadDisposition, argsRef,
                           opRef, deferral, dUrl, sFilename, referrer, activeUa,
                           canTryExternal](
                              HRESULT hrGet,
                              ICoreWebView2CookieList *list) -> HRESULT {
                            if (!alive || !alive->load()) {
                              deferral->Complete();
                              return S_OK;
                            }
                            std::wstring cookieHeader;
                            if (SUCCEEDED(hrGet) && list) {
                              cookieHeader = FormatCookieListHeader(list);
                            }
                            bool handedOff = false;
                            if (onDownloadStartingWithContext_) {
                              handedOff = onDownloadStartingWithContext_(
                                  dUrl, sFilename, referrer,
                                  canTryExternal ? cookieHeader : L"",
                                  activeUa);
                            } else if (onDownloadStarting_) {
                              handedOff = onDownloadStarting_(dUrl, sFilename);
                            }
                            completeDownloadDisposition(
                                argsRef.Get(), opRef.Get(), handedOff,
                                deferral.Get(), dUrl, sFilename, cookieHeader);
                            return S_OK;
                          })
                          .Get());
                  if (SUCCEEDED(hrCookies)) {
                    return S_OK;
                  }
                  // If async cookie fetch failed to start, complete deferral after sync fallback below
                  bool handedOff = false;
                  if (onDownloadStartingWithContext_) {
                    handedOff = onDownloadStartingWithContext_(
                        dUrl, sFilename, referrer, L"", activeUa);
                  } else if (onDownloadStarting_) {
                    handedOff = onDownloadStarting_(dUrl, sFilename);
                  }
                  completeDownloadDisposition(args, op.Get(), handedOff,
                                              deferral.Get(), dUrl, sFilename, L"");
                  return S_OK;
                }
              }

              // Fast synchronous interception check (e.g. .crx install or mock client)
              bool handedOffSync = false;
              if (onDownloadStartingWithContext_) {
                handedOffSync = onDownloadStartingWithContext_(
                    dUrl, sFilename, referrer, L"", activeUa);
              } else if (onDownloadStarting_) {
                handedOffSync = onDownloadStarting_(dUrl, sFilename);
              }
              if (handedOffSync || shouldUseDirectHttp) {
                completeDownloadDisposition(args, op.Get(), handedOffSync, nullptr,
                                            dUrl, sFilename, L"");
                return S_OK;
              }

              AttachNativeDownloadTracking(args, op.Get(), dUrl, sFilename, mimeTypeStr);
            }
            return S_OK;
          }).Get(),
          &tokenDownloadStarting_);
    }

    // 3b. Suppress Edge WebView2's built-in DefaultDownloadDialog so only Adenix UI shows
    ComPtr<ICoreWebView2_9> webview9;
    if (SUCCEEDED(webview_.As(&webview9)) && webview9) {
      webview9->CloseDefaultDownloadDialog();
      webview9->add_IsDefaultDownloadDialogOpenChanged(
          Callback<ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler>(
              [alive](ICoreWebView2 *sender, IUnknown *) -> HRESULT {
                if (!alive || !alive->load() || !sender)
                  return S_OK;
                ComPtr<ICoreWebView2_9> w9;
                if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&w9))) && w9) {
                  BOOL isOpen = FALSE;
                  if (SUCCEEDED(w9->get_IsDefaultDownloadDialogOpen(&isOpen)) && isOpen) {
                    w9->CloseDefaultDownloadDialog();
                  }
                }
                return S_OK;
              })
              .Get(),
          &tokenDefaultDownloadDialog_);
    }

    // 4. Web Message Exchange (Origin-gated for internal pages vs external
    // sites)
    webview_->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [this,
             alive](ICoreWebView2 *sender,
                    ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
              (void)sender;
              if (!alive || !alive->load())
                return S_OK;

              std::wstring srcUri;
              PWSTR rawSrc = nullptr;
              if (SUCCEEDED(args->get_Source(&rawSrc)) && rawSrc) {
                srcUri = rawSrc;
                CoTaskMemFree(rawSrc);
              }

              std::wstring jsonStr;
              PWSTR stringMsg = nullptr;
              if (SUCCEEDED(args->TryGetWebMessageAsString(&stringMsg)) &&
                  stringMsg) {
                jsonStr = stringMsg;
                CoTaskMemFree(stringMsg);
              } else {
                PWSTR jsonMsg = nullptr;
                if (SUCCEEDED(args->get_WebMessageAsJson(&jsonMsg)) &&
                    jsonMsg) {
                  jsonStr = jsonMsg;
                  CoTaskMemFree(jsonMsg);
                }
              }
              if (jsonStr.empty())
                return S_OK;

              // Check sender trust boundary with strict JSON parsing (prevents parser-differential bypasses!)
              bool isTrustedInternal = MapTrustedFileUrlToAdenix(srcUri);
              LogDebug(L"WebMessageReceived: srcUri=" + srcUri +
                       L", trusted=" + (isTrustedInternal ? L"1" : L"0") +
                       L", msg=" + jsonStr.substr(0, 120));
              if (!isTrustedInternal) {
                // Strictly parse top-level JSON object and reject duplicate "action" keys or malformed payloads
                auto extractStrictTopLevelAction = [&jsonStr](std::wstring &outAction, std::wstring &outNonce, std::wstring &outUrl) -> bool {
                  outAction.clear();
                  outNonce.clear();
                  outUrl.clear();
                  size_t p = 0;
                  auto skipWs = [&]() {
                    while (p < jsonStr.size() &&
                           (jsonStr[p] == L' ' || jsonStr[p] == L'\t' ||
                            jsonStr[p] == L'\r' || jsonStr[p] == L'\n')) ++p;
                  };
                  auto readStr = [&](std::wstring &out) -> bool {
                    if (p >= jsonStr.size() || jsonStr[p] != L'"') return false;
                    ++p;
                    out.clear();
                    while (p < jsonStr.size()) {
                      wchar_t ch = jsonStr[p++];
                      if (ch == L'"') return true;
                      if (ch == L'\\' && p < jsonStr.size()) {
                        wchar_t e = jsonStr[p++];
                        if (e == L'"' || e == L'\\' || e == L'/') out.push_back(e);
                        else if (e == L'n') out.push_back(L'\n');
                        else if (e == L'r') out.push_back(L'\r');
                        else if (e == L't') out.push_back(L'\t');
                        else if (e == L'u' && p + 4 <= jsonStr.size()) {
                          uint32_t cp = 0;
                          for (int j = 0; j < 4; ++j) {
                            wchar_t h = jsonStr[p++];
                            cp <<= 4;
                            if (h >= L'0' && h <= L'9') cp |= (h - L'0');
                            else if (h >= L'a' && h <= L'f') cp |= (10 + h - L'a');
                            else if (h >= L'A' && h <= L'F') cp |= (10 + h - L'A');
                            else return false;
                          }
                          out.push_back(static_cast<wchar_t>(cp));
                        } else return false;
                      } else if (ch < 0x20) {
                        return false;
                      } else {
                        out.push_back(ch);
                      }
                    }
                    return false;
                  };
                  auto skipVal = [&]() -> bool {
                    skipWs();
                    if (p >= jsonStr.size()) return false;
                    wchar_t c = jsonStr[p];
                    if (c == L'"') { std::wstring dummy; return readStr(dummy); }
                    if (c == L'{' || c == L'[') {
                      wchar_t open = c, close = (c == L'{') ? L'}' : L']';
                      int depth = 1; ++p;
                      while (p < jsonStr.size() && depth > 0) {
                        if (jsonStr[p] == L'"') { std::wstring dummy; if (!readStr(dummy)) return false; continue; }
                        if (jsonStr[p] == open) ++depth;
                        else if (jsonStr[p] == close) --depth;
                        ++p;
                      }
                      return depth == 0;
                    }
                    size_t st = p;
                    while (p < jsonStr.size() && jsonStr[p] != L',' && jsonStr[p] != L'}' &&
                           jsonStr[p] != L']' && jsonStr[p] != L' ' && jsonStr[p] != L'\t' &&
                           jsonStr[p] != L'\r' && jsonStr[p] != L'\n') ++p;
                    return p > st;
                  };

                  skipWs();
                  if (p >= jsonStr.size() || jsonStr[p] != L'{') return false;
                  ++p;
                  int actionCount = 0;
                  int nonceCount = 0;
                  int urlCount = 0;
                  while (p < jsonStr.size()) {
                    skipWs();
                    if (p < jsonStr.size() && jsonStr[p] == L'}') { ++p; skipWs(); return (p == jsonStr.size() && actionCount == 1); }
                    std::wstring key;
                    if (!readStr(key)) return false;
                    skipWs();
                    if (p >= jsonStr.size() || jsonStr[p] != L':') return false;
                    ++p;
                    skipWs();
                    if (key == L"action") {
                      ++actionCount;
                      if (actionCount > 1) return false;
                      if (!readStr(outAction)) return false;
                    } else if (key == L"nonce") {
                      ++nonceCount;
                      if (nonceCount > 1) return false;
                      if (!readStr(outNonce)) return false;
                    } else if (key == L"url") {
                      ++urlCount;
                      if (urlCount > 1) return false;
                      if (!readStr(outUrl)) return false;
                    } else {
                      if (!skipVal()) return false;
                    }
                    skipWs();
                    if (p < jsonStr.size() && jsonStr[p] == L',') { ++p; continue; }
                    if (p < jsonStr.size() && jsonStr[p] == L'}') { ++p; skipWs(); return (p == jsonStr.size() && actionCount == 1); }
                    return false;
                  }
                  return false;
                };

                std::wstring act, msgNonce, msgUrl;
                if (!extractStrictTopLevelAction(act, msgNonce, msgUrl) || act.empty()) {
                  return S_OK;
                }
                std::wstring srcLower = ToLowerAscii(srcUri);
                std::wstring srcHost = ShieldsEngine::ExtractHost(srcLower);
                // Require cryptographic per-page nonce on error page about:blank so arbitrary iframes cannot forge privileged actions
                if (isShowingErrorPage_ && srcLower == L"about:blank") {
                  if (errorPageNonce_.empty() || msgNonce != errorPageNonce_) {
                    return S_OK;
                  }
                  if (act == L"trustCertificateAndNavigate") {
                    if (!lastCertErrorUrl_.empty() &&
                        !lastCertErrorPin_.empty() &&
                        (lastCertErrorUrl_.rfind(L"https://", 0) == 0 ||
                         lastCertErrorUrl_.rfind(L"http://", 0) == 0)) {
                      std::wstring dest = lastCertErrorUrl_;
                      TrustCertificateHost(dest, lastCertErrorPin_, isPrivateOrProxyContext_);
                      Navigate(dest);
                    }
                    return S_OK;
                  }
                  if (act == L"openHttpFallback") {
                    if (msgUrl.rfind(L"http://", 0) == 0) {
                      std::wstring hDowngrade = ShieldsEngine::ExtractHost(msgUrl);
                      AllowHttpDowngradeHostOnce(hDowngrade);
                      Navigate(msgUrl);
                    }
                    return S_OK;
                  }
                  if (act != L"navigate" && act != L"openTorTab" &&
                      act != L"openAnycastBypass" && act != L"openGeoBypass")
                    return S_OK;
                } else if (srcLower.rfind(L"https://chromewebstore.google.com/", 0) == 0 ||
                           srcLower == L"https://chromewebstore.google.com" ||
                           srcLower.rfind(L"https://chrome.google.com/webstore", 0) == 0) {
                  if (act != L"getInstalledExtensions" &&
                      act != L"installCuratedExtension" &&
                      act != L"openExtensions" && act != L"removeExtension") {
                    return S_OK;
                  }
                } else if (waBlurPopupTrusted_ &&
                           srcLower.rfind(L"chrome-extension://", 0) == 0 &&
                           !srcHost.empty() &&
                           (waBlurExpectedExtensionId_.empty() ? (srcHost.size() == 32)
                                                               : (srcHost == waBlurExpectedExtensionId_))) {
                  if (act != L"getWaBlurState" && act != L"toggleWaBlur") {
                    return S_OK;
                  }
                } else if (srcLower.rfind(L"http://", 0) == 0 ||
                           srcLower.rfind(L"https://", 0) == 0) {
                  if (act == L"openNewBackgroundTab") {
                    auto now = std::chrono::steady_clock::now();
                    if (lastBgTabOpenTime_.time_since_epoch().count() > 0 &&
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - lastBgTabOpenTime_).count() < 1000) {
                      return S_OK;
                    }
                    lastBgTabOpenTime_ = now;
                  } else if (act == L"saveVideoWatchProgress") {
                    if (isPrivateOrProxyContext_ || watchNonce_.empty() ||
                        msgNonce != watchNonce_ ||
                        !DatabaseManager::Instance().IsOpen() ||
                        DatabaseManager::Instance().GetSetting("video_watch_history", "true") == "false") {
                      return S_OK;
                    }
                    auto extractStrField = [&jsonStr](const wchar_t *keyName) -> std::wstring {
                      std::wstring needle = std::wstring(L"\"") + keyName + L"\"";
                      size_t kp = jsonStr.find(needle);
                      if (kp == std::wstring::npos) return L"";
                      size_t col = jsonStr.find(L':', kp + needle.size());
                      if (col == std::wstring::npos) return L"";
                      size_t q1 = jsonStr.find(L'"', col + 1);
                      if (q1 == std::wstring::npos) return L"";
                      std::wstring out;
                      for (size_t i = q1 + 1; i < jsonStr.size() && out.size() < 600; ++i) {
                        wchar_t c = jsonStr[i];
                        if (c == L'"') break;
                        if (c == L'\\' && i + 1 < jsonStr.size()) {
                          wchar_t e = jsonStr[++i];
                          if (e == L'n') out.push_back(L' ');
                          else if (e == L'r' || e == L't') out.push_back(L' ');
                          else out.push_back(e);
                        } else {
                          out.push_back(c);
                        }
                      }
                      return out;
                    };
                    auto extractNumField = [&jsonStr](const wchar_t *keyName) -> double {
                      std::wstring needle = std::wstring(L"\"") + keyName + L"\"";
                      size_t kp = jsonStr.find(needle);
                      if (kp == std::wstring::npos) return -1.0;
                      size_t col = jsonStr.find(L':', kp + needle.size());
                      if (col == std::wstring::npos) return -1.0;
                      size_t p = col + 1;
                      while (p < jsonStr.size() && (jsonStr[p] == L' ' || jsonStr[p] == L'\t')) ++p;
                      size_t end = p;
                      while (end < jsonStr.size() &&
                             ((jsonStr[end] >= L'0' && jsonStr[end] <= L'9') ||
                              jsonStr[end] == L'.' || jsonStr[end] == L'-')) ++end;
                      if (end == p) return -1.0;
                      try { return std::stod(jsonStr.substr(p, end - p)); } catch (...) { return -1.0; }
                    };
                    std::wstring wUrl = extractStrField(L"url");
                    if (wUrl.empty()) wUrl = msgUrl;
                    std::wstring wTitle = extractStrField(L"title");
                    double posSec = extractNumField(L"pos");
                    double durSec = extractNumField(L"dur");
                    std::wstring wKey = DatabaseManager::BuildVideoWatchKey(wUrl);
                    if (!wKey.empty() && std::isfinite(posSec) && posSec >= 0.0) {
                      if (!std::isfinite(durSec) || durSec < 0.0) durSec = 0.0;
                      DatabaseManager::Instance().SaveVideoWatchProgress(wKey, wUrl, wTitle, posSec, durSec);
                    }
                    return S_OK;
                  } else if (act != L"pageTranslationRestored" &&
                             act != L"translateDynamicBatch") {
                    return S_OK;
                  }
                } else {
                  return S_OK;
                }
              }

              struct TrustedScopeGuard {
                std::shared_ptr<std::atomic<bool>> alive;
                bool *flag;
                ~TrustedScopeGuard() {
                  if (alive && alive->load() && flag) *flag = false;
                }
              };
              lastWebMessageTrusted_ = isTrustedInternal;
              TrustedScopeGuard guard{alive, &lastWebMessageTrusted_};
              auto cb = onWebMessageReceived_;
              if (cb)
                cb(jsonStr);
              return S_OK;
            })
            .Get(),
        &tokenWebMessageReceived_);

    // 5. SourceChanged
    webview_->add_SourceChanged(
        Callback<ICoreWebView2SourceChangedEventHandler>(
            [this,
             alive](ICoreWebView2 *sender,
                    ICoreWebView2SourceChangedEventArgs *args) -> HRESULT {
              (void)args;
              if (!alive || !alive->load())
                return S_OK;
              PWSTR uri = nullptr;
              if (SUCCEEDED(sender->get_Source(&uri)) && uri) {
                std::wstring src = uri;
                CoTaskMemFree(uri);
                std::wstring mappedErr;
                bool isInternalErrFile = MapTrustedFileUrlToAdenix(src, &mappedErr) &&
                                         mappedErr == L"adenix://error";
                if (src.rfind(L"data:", 0) == 0 || isInternalErrFile ||
                    src == L"about:blank") {
                  // Suppress internal error / blank / data URIs from
                  // overwriting real URL state
                } else {
                  std::wstring displaySrc = NormalizeDisplayedUrl(src);
                  currentUrl_ = displaySrc;
                  pendingNavUrl_ = displaySrc;
                  if (auto srcCb = onSourceChanged_)
                    srcCb(displaySrc);
                }
              }
              return S_OK;
            })
            .Get(),
        &tokenSourceChanged_);

    // 6. NavigationStarting
    webview_->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [this,
             alive](ICoreWebView2 *sender,
                    ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
              (void)sender;
              if (!alive || !alive->load())
                return S_OK;
              PWSTR uri = nullptr;
              if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                std::wstring navUrl = uri;
                CoTaskMemFree(uri);
                args->get_NavigationId(&latestNavigationId_);
                LogDebug(L"NavigationStarting: id=" +
                         std::to_wstring(latestNavigationId_) + L", url=" +
                         navUrl);
                std::wstring mappedNav;
                bool isInternalErrNav = MapTrustedFileUrlToAdenix(navUrl, &mappedNav) &&
                                        mappedNav == L"adenix://error";
                if (navUrl.rfind(L"adenix://", 0) == 0) {
                  args->put_Cancel(TRUE);
                  Navigate(navUrl);
                  return S_OK;
                }
                // HTTPS-Only mode upgrade for clearnet HTTP requests (excluding .onion, localhost/LAN, or single-use user-approved downgrade)
                if (httpsOnlyEnabled_ && navUrl.rfind(L"http://", 0) == 0) {
                  std::wstring hLow = ToLowerAscii(ShieldsEngine::ExtractHost(navUrl));
                  bool oneTimeApproved = (!allowedHttpDowngradeHost_.empty() && hLow == allowedHttpDowngradeHost_);
                  if (oneTimeApproved) {
                    allowedHttpDowngradeHost_.clear();
                    lastHttpsUpgradeHost_.clear();
                    httpsUpgradeAttemptCount_ = 0;
                  }
                  bool exempt = hLow.empty() || hLow.ends_with(L".onion") ||
                                IsPrivateLanHost(hLow) || oneTimeApproved;
                  if (!exempt) {
                    if (lastHttpsUpgradeHost_ == hLow) {
                      ++httpsUpgradeAttemptCount_;
                    } else {
                      lastHttpsUpgradeHost_ = hLow;
                      httpsUpgradeAttemptCount_ = 1;
                    }
                    if (httpsUpgradeAttemptCount_ > 2) {
                      args->put_Cancel(TRUE);
                      lastHttpsUpgradeHost_.clear();
                      httpsUpgradeAttemptCount_ = 0;
                      ShowErrorPage(navUrl, COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED);
                      return S_OK;
                    }
                    args->put_Cancel(TRUE);
                    Navigate(L"https://" + navUrl.substr(7));
                    return S_OK;
                  }
                } else if (navUrl.rfind(L"https://", 0) == 0) {
                  std::wstring hLow = ToLowerAscii(ShieldsEngine::ExtractHost(navUrl));
                  if (!lastHttpsUpgradeHost_.empty() && hLow != lastHttpsUpgradeHost_) {
                    lastHttpsUpgradeHost_.clear();
                    httpsUpgradeAttemptCount_ = 0;
                  }
                }
                std::wstring displayNavUrl = NormalizeDisplayedUrl(navUrl);
                UpdateDefaultBackgroundColor(navUrl);
                if (navUrl.rfind(L"data:", 0) != 0 && !isInternalErrNav &&
                    navUrl != L"about:blank") {
                  isShowingErrorPage_ = false;
                  errorPageNonce_.clear();
                  lastCertErrorUrl_.clear();
                  lastCertErrorPin_.clear();
                  pendingNavUrl_ = displayNavUrl;
                }
                if (navUrl.rfind(L"data:", 0) == 0 || isInternalErrNav ||
                    navUrl == L"about:blank") {
                  // Suppress internal navigation path
                } else {
                  auto navCb = onNavigationStarting_;
                  if (navCb)
                    navCb(displayNavUrl);
                  if (!alive || !alive->load())
                    return S_OK;
                }
              }
              auto loadCb = onLoadingChanged_;
              if (loadCb)
                loadCb(true);
              return S_OK;
            })
            .Get(),
        &tokenNavigationStarting_);

    // 7. NavigationCompleted
    webview_->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [this, alive](
                ICoreWebView2 *sender,
                ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
              (void)sender;
              if (!alive || !alive->load())
                return S_OK;
              UINT64 navId = 0;
              args->get_NavigationId(&navId);
              BOOL isSuccess = FALSE;
              args->get_IsSuccess(&isSuccess);
              int httpStatus = 200;
              ComPtr<ICoreWebView2NavigationCompletedEventArgs2> navArgs2;
              if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&navArgs2))) &&
                  navArgs2) {
                navArgs2->get_HttpStatusCode(&httpStatus);
              }
              COREWEBVIEW2_WEB_ERROR_STATUS errorStatus =
                  COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
              args->get_WebErrorStatus(&errorStatus);

              std::wostringstream ssLog;
              ssLog << L"NavigationCompleted: id=" << navId << L", latestId="
                    << latestNavigationId_ << L", isSuccess="
                    << (isSuccess ? 1 : 0) << L", httpStatus=" << httpStatus
                    << L", errorStatus=" << (int)errorStatus
                    << L", pendingNavUrl=" << pendingNavUrl_ << L", currentUrl="
                    << currentUrl_;
              LogDebug(ssLog.str());

              // If this completion event is for an older navigation that was
              // superseded, ignore it completely
              if (latestNavigationId_ != 0 && navId != latestNavigationId_) {
                LogDebug(L"Ignoring stale navigation completion for id=" +
                         std::to_wstring(navId));
                return S_OK;
              }

              // Track PDF navigation state so Edge's built-in PDF viewer gets native Ctrl+F/F3
              {
                PWSTR navUri = nullptr;
                sender->get_Source(&navUri);
                std::wstring srcStr = navUri ? navUri : L"";
                CoTaskMemFree(navUri);
                SyncPdfAcceleratorMode(IsLikelyPdfUrl(srcStr));
              }
              // Also detect PDFs served without a .pdf extension (Content-Type: application/pdf)
              if (isSuccess == TRUE && webview_ && !isPdfDocument_) {
                ExecuteScript(L"document.contentType || ''", [this, alive](const std::wstring &res) {
                  if (!alive || !alive->load()) return;
                  if (res.find(L"application/pdf") != std::wstring::npos) {
                    SyncPdfAcceleratorMode(true);
                  }
                });
              }

              if (isSuccess != TRUE) {
                // 1. Preserve normal server HTTP error pages (400..599), except HTTP 451 geo-block
                // when Smart Geo Auto-Switch is enabled so Adenix can tunnel automatically.
                bool smartGeoAuto =
                    (DatabaseManager::Instance().IsOpen() &&
                     DatabaseManager::Instance().GetSetting("smart_geo_auto_switch", "false") == "true");
                if (httpStatus == 401 || httpStatus == 403 ||
                    (httpStatus >= 400 && httpStatus < 600 &&
                     !(httpStatus == 451 && smartGeoAuto) &&
                     errorStatus !=
                         COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED)) {
                  LogDebug(
                      L"NavigationCompleted: preserving server HTTP response " +
                      std::to_wstring(httpStatus));
                  if (auto nCb = onNavigationCompleted_) {
                    nCb(false, httpStatus);
                    if (!alive || !alive->load())
                      return S_OK;
                  }
                  if (auto lCb = onLoadingChanged_)
                    lCb(false);
                  return S_OK;
                }

                // 2. Successful HTTP status codes (200-399):
                // A 2xx/3xx response means the server successfully responded to
                // the request. In WebView2, navigations that result in a file
                // download (Content-Disposition: attachment), HTTP 204 No
                // Content, HTTP 205 Reset Content, etc., complete with
                // isSuccess == FALSE because no HTML document is committed to
                // the DOM frame. The active page must remain intact! NEVER
                // display an error page when server responded successfully.
                if (httpStatus >= 200 && httpStatus < 400) {
                  LogDebug(
                      L"NavigationCompleted: suppressed error page for HTTP " +
                      std::to_wstring(httpStatus) +
                      L" (file download or no-content response).");
                  pendingNavUrl_.clear();
                  PWSTR docUri = nullptr;
                  if (SUCCEEDED(sender->get_Source(&docUri)) && docUri) {
                    std::wstring cur = docUri;
                    CoTaskMemFree(docUri);
                    if (!cur.empty() && cur != L"about:blank" &&
                        cur.rfind(L"data:", 0) != 0) {
                      currentUrl_ = NormalizeDisplayedUrl(cur);
                      if (auto sCb = onSourceChanged_) {
                        sCb(currentUrl_);
                        if (!alive || !alive->load())
                          return S_OK;
                      }
                    }
                  }
                  if (auto nCb = onNavigationCompleted_) {
                    nCb(false, httpStatus);
                    if (!alive || !alive->load())
                      return S_OK;
                  }
                  if (auto lCb = onLoadingChanged_)
                    lCb(false);
                  return S_OK;
                }

                // 3. Navigation converted into a file download:
                // Suppress error page if a download was initiated recently or
                // is currently active
                auto now = std::chrono::steady_clock::now();
                auto elapsedMs =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - lastDownloadTime_)
                        .count();
                bool isDownloadHandled =
                    (elapsedMs < 5000) || isDownloadInProgress_;
                if (!lastDownloadUrl_.empty() && !pendingNavUrl_.empty()) {
                  if (pendingNavUrl_.find(lastDownloadUrl_) !=
                          std::wstring::npos ||
                      lastDownloadUrl_.find(pendingNavUrl_) !=
                          std::wstring::npos) {
                    isDownloadHandled = true;
                  }
                }

                // Also verify if the pending navigation URL or document matches
                // an authenticated download/backupcodes stream
                std::wstring lowerPendingNav = pendingNavUrl_;
                std::transform(lowerPendingNav.begin(), lowerPendingNav.end(),
                               lowerPendingNav.begin(), ::towlower);
                if (lowerPendingNav.find(L"backupcodes") !=
                        std::wstring::npos ||
                    lowerPendingNav.find(L"two-step-verification") !=
                        std::wstring::npos ||
                    lowerPendingNav.find(L"/download") != std::wstring::npos ||
                    lowerPendingNav.find(L"download?") != std::wstring::npos ||
                    lowerPendingNav.find(L"export=download") !=
                        std::wstring::npos) {
                  isDownloadHandled = true;
                }

                if (isDownloadHandled) {
                  LogDebug(L"NavigationCompleted: suppressed error page "
                           L"because navigation triggered a download.");
                  pendingNavUrl_.clear();
                  PWSTR docUri = nullptr;
                  if (SUCCEEDED(sender->get_Source(&docUri)) && docUri) {
                    std::wstring cur = docUri;
                    CoTaskMemFree(docUri);
                    if (!cur.empty() && cur != L"about:blank" &&
                        cur.rfind(L"data:", 0) != 0) {
                      currentUrl_ = NormalizeDisplayedUrl(cur);
                      if (auto sCb = onSourceChanged_) {
                        sCb(currentUrl_);
                        if (!alive || !alive->load())
                          return S_OK;
                      }
                    }
                  }
                  if (auto nCb = onNavigationCompleted_) {
                    nCb(false, httpStatus);
                    if (!alive || !alive->load())
                      return S_OK;
                  }
                  if (auto lCb = onLoadingChanged_)
                    lCb(false);
                  return S_OK;
                }

                // 4. Connection aborted (9) and operation canceled (14) are
                // client-side navigation switches / user stops, NOT server
                // errors
                if (errorStatus ==
                        COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED ||
                    errorStatus ==
                        COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED) {
                  if (errorStatus ==
                          COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED &&
                      !lastCertErrorUrl_.empty()) {
                    std::wstring certFailUrl = lastCertErrorUrl_;
                    COREWEBVIEW2_WEB_ERROR_STATUS certErr = lastCertErrorStatus_;
                    // Keep lastCertErrorUrl_ + lastCertErrorPin_ intact so #btnTrustCert can authorize it
                    ShowErrorPage(certFailUrl, certErr);
                    if (!alive || !alive->load())
                      return S_OK;
                    if (auto nCb = onNavigationCompleted_) {
                      nCb(false, httpStatus);
                      if (!alive || !alive->load())
                        return S_OK;
                    }
                    if (auto lCb = onLoadingChanged_)
                      lCb(false);
                    return S_OK;
                  }
                  LogDebug(L"NavigationCompleted: client-side abort/cancel, "
                           L"suppressing error page.");
                  pendingNavUrl_.clear();
                  PWSTR docUri = nullptr;
                  if (SUCCEEDED(sender->get_Source(&docUri)) && docUri) {
                    std::wstring cur = docUri;
                    CoTaskMemFree(docUri);
                    if (!cur.empty() && cur != L"about:blank" &&
                        cur.rfind(L"data:", 0) != 0) {
                      currentUrl_ = NormalizeDisplayedUrl(cur);
                      if (auto sCb = onSourceChanged_) {
                        sCb(currentUrl_);
                        if (!alive || !alive->load())
                          return S_OK;
                      }
                    }
                  }
                  if (auto nCb = onNavigationCompleted_) {
                    nCb(false, httpStatus);
                    if (!alive || !alive->load())
                      return S_OK;
                  }
                  if (auto lCb = onLoadingChanged_)
                    lCb(false);
                  return S_OK;
                }

                // 5. If transient connection reset (e.g. socket race, ECH
                // retry, or DPI glitch), retry once silently
                if (errorStatus ==
                        COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_RESET &&
                    connectionResetRetryCount_ < 1) {
                  connectionResetRetryCount_++;
                  webview_->Reload();
                  return S_OK;
                }
                connectionResetRetryCount_ = 0;

                // 6. Legitimate failure -> show custom error page
                auto isErrPath = [](const std::wstring &u) {
                  std::wstring m;
                  return MapTrustedFileUrlToAdenix(u, &m) && m == L"adenix://error";
                };
                std::wstring failedUrl =
                    (!pendingNavUrl_.empty() &&
                     pendingNavUrl_.rfind(L"data:", 0) != 0 &&
                     !isErrPath(pendingNavUrl_))
                        ? pendingNavUrl_
                        : currentUrl_;
                if (failedUrl.empty() || failedUrl.rfind(L"data:", 0) == 0 ||
                    failedUrl == L"about:blank" || isErrPath(failedUrl)) {
                  PWSTR docUri = nullptr;
                  if (SUCCEEDED(sender->get_Source(&docUri)) && docUri) {
                    std::wstring cand = docUri;
                    CoTaskMemFree(docUri);
                    if (cand.rfind(L"data:", 0) != 0 &&
                        cand != L"about:blank" && !isErrPath(cand)) {
                      failedUrl = cand;
                    }
                  }
                }
                ShowErrorPage(failedUrl, errorStatus);
              } else {
                connectionResetRetryCount_ = 0;
                lastHttpsUpgradeHost_.clear();
                httpsUpgradeAttemptCount_ = 0;
                std::wstring mPend;
                bool pendingIsErr = MapTrustedFileUrlToAdenix(pendingNavUrl_, &mPend) && mPend == L"adenix://error";
                if (!pendingNavUrl_.empty() &&
                    pendingNavUrl_.rfind(L"data:", 0) != 0 &&
                    !pendingIsErr &&
                    pendingNavUrl_ != L"about:blank") {
                  currentUrl_ = pendingNavUrl_;
                  hasCommittedDocument_ = true;
                }
              }
              auto navCompCb = onNavigationCompleted_;
              if (navCompCb)
                navCompCb(isSuccess == TRUE, httpStatus);
              if (!alive || !alive->load())
                return S_OK;
              auto loadCompCb = onLoadingChanged_;
              if (loadCompCb)
                loadCompCb(false);
              if (!alive || !alive->load())
                return S_OK;

              if (isSuccess == TRUE && !isPrivateOrProxyContext_ &&
                  !isShowingErrorPage_ && !isPdfDocument_) {
                InjectVideoWatchTracker(currentUrl_);
              }

              if (isSuccess == TRUE && onFaviconReceived_) {
                ComPtr<ICoreWebView2_15> v15;
                if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&v15))) &&
                    v15) {
                  PWSTR favUriPtr = nullptr;
                  std::wstring capturedFavUri;
                  if (SUCCEEDED(v15->get_FaviconUri(&favUriPtr)) && favUriPtr) {
                    capturedFavUri = favUriPtr;
                    CoTaskMemFree(favUriPtr);
                  }
                  if (capturedFavUri.empty()) {
                    // Page has no committed favicon URI yet; never overwrite cached origin icon
                    return S_OK;
                  }
                  std::wstring capturedUrl = currentUrl_;
                  v15->GetFavicon(
                      COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
                      Callback<ICoreWebView2GetFaviconCompletedHandler>(
                          [this, alive, capturedUrl](HRESULT hrFav,
                                                     IStream *imageStream) -> HRESULT {
                            if (!alive || !alive->load())
                              return S_OK;
                            if (SUCCEEDED(hrFav) && imageStream) {
                              STATSTG stat;
                              if (SUCCEEDED(imageStream->Stat(
                                      &stat, STATFLAG_NONAME))) {
                                ULONG sz =
                                    static_cast<ULONG>(stat.cbSize.QuadPart);
                                if (sz > 0 && sz < 512 * 1024) {
                                  std::vector<uint8_t> pngBytes(sz);
                                  ULONG bytesRead = 0;
                                  LARGE_INTEGER zero{};
                                  imageStream->Seek(zero, STREAM_SEEK_SET,
                                                    nullptr);
                                  imageStream->Read(pngBytes.data(), sz,
                                                    &bytesRead);
                                  pngBytes.resize(bytesRead);
                                  if (!pngBytes.empty()) {
                                    if (auto favCb = onFaviconReceived_)
                                      favCb(capturedUrl, pngBytes);
                                  }
                                }
                              }
                            }
                            return S_OK;
                          })
                          .Get());
                }
              }
              return S_OK;
            })
            .Get(),
        &tokenNavigationCompleted_);

    // 8. DocumentTitleChanged
    webview_->add_DocumentTitleChanged(
        Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
            [this, alive](ICoreWebView2 *sender, IUnknown *args) -> HRESULT {
              (void)args;
              if (!alive || !alive->load())
                return S_OK;
              PWSTR title = nullptr;
              if (SUCCEEDED(sender->get_DocumentTitle(&title)) && title) {
                currentTitle_ = title;
                CoTaskMemFree(title);
                auto titleCb = onTitleChanged_;
                if (!titleCb) return S_OK;
                if (currentTitle_.find(L"newtab.html") != std::wstring::npos ||
                    currentTitle_.find(L"Adenix Browser - New Tab") !=
                        std::wstring::npos) {
                  titleCb(L"New Tab");
                } else if (currentTitle_.find(L"history.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"History - Adenix") !=
                               std::wstring::npos) {
                  titleCb(L"History");
                } else if (currentTitle_.find(L"bookmarks.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Bookmarks - Adenix") !=
                               std::wstring::npos) {
                  titleCb(L"Bookmarks");
                } else if (currentTitle_.find(L"downloads.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Downloads - Adenix") !=
                               std::wstring::npos) {
                  titleCb(L"Downloads");
                } else if (currentTitle_.find(L"extensions.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Extensions - Adenix") !=
                               std::wstring::npos) {
                  titleCb(L"Extensions");
                } else if (currentTitle_.find(L"settings.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Settings - Adenix") !=
                               std::wstring::npos) {
                  titleCb(L"Settings");
                } else if (currentTitle_.find(L"passwords.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Passwords - Adenix") !=
                               std::wstring::npos) {
                  titleCb(L"Passwords");
                } else if (currentTitle_.find(L"tor.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Adenix Tor") !=
                               std::wstring::npos) {
                  titleCb(L"Tor Private");
                } else if (currentTitle_.find(L"ai.html") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Adenix AI") !=
                               std::wstring::npos) {
                  titleCb(L"Adenix AI");
                } else if (currentTitle_.find(L"Situs Tidak Dapat Dijangkau") !=
                               std::wstring::npos ||
                           currentTitle_.find(L"Site Unreachable") !=
                               std::wstring::npos) {
                  titleCb(L"Site Unreachable");
                } else {
                  titleCb(currentTitle_);
                }
              }
              return S_OK;
            })
            .Get(),
        &tokenTitleChanged_);

    // 9. NewWindowRequested -> Forward link / popup to new tab (with Shields
    // Popunder Blocker)
    webview_->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this,
             alive](ICoreWebView2 *sender,
                    ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
              (void)sender;
              if (!alive || !alive->load())
                return S_OK;
              PWSTR uri = nullptr;
              if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                std::wstring targetUrl = uri;
                CoTaskMemFree(uri);

                BOOL isUserInitiated = FALSE;
                args->get_IsUserInitiated(&isUserInitiated);

                // Authenticated session downloads & direct attachment links:
                // Require user-initiated click + same-origin or safe navigation (avoid cross-origin DOM injection)
                std::wstring targetLower = ToLowerAscii(targetUrl);
                bool safePopupDlScheme =
                    (targetLower.rfind(L"https://", 0) == 0 ||
                     targetLower.rfind(L"http://", 0) == 0 ||
                     targetLower.rfind(L"blob:", 0) == 0);
                if (isUserInitiated && safePopupDlScheme &&
                    NexaFectIntegrationManager::
                        ShouldTreatPopupAsDownloadStream(targetUrl)) {
                  LogDebug(
                      L"NewWindowRequested: Triggering download navigation for: " +
                      targetUrl);
                  args->put_Handled(TRUE);
                  if (targetLower.rfind(L"blob:", 0) == 0 ||
                      ExtractSchemeAndOrigin(ToLowerAscii(currentUrl_)) ==
                          ExtractSchemeAndOrigin(targetLower)) {
                    std::wstring jsUrl;
                    for (wchar_t c : targetUrl) {
                      if (c == L'\'') jsUrl += L"\\'";
                      else if (c == L'\\') jsUrl += L"\\\\";
                      else if (c == L'\r') jsUrl += L"\\r";
                      else if (c == L'\n') jsUrl += L"\\n";
                      else if (c == 0x2028) jsUrl += L"\\u2028";
                      else if (c == 0x2029) jsUrl += L"\\u2029";
                      else jsUrl += c;
                    }
                    std::wstring script =
                        L"(function(){"
                        L"  try {"
                        L"    var a = document.createElement('a');"
                        L"    a.href = '" + jsUrl + L"';"
                        L"    a.download = '';"
                        L"    a.setAttribute('data-adenix-native-download', 'true');"
                        L"    a.style.display = 'none';"
                        L"    (document.body || document.documentElement).appendChild(a);"
                        L"    a.click();"
                        L"    setTimeout(function(){ try { (document.body || document.documentElement).removeChild(a); } catch(e){} }, 1000);"
                        L"  } catch(e) { console.error('Download trigger failed:', e); }"
                        L"})();";
                    webview_->ExecuteScript(script.c_str(), nullptr);
                  } else {
                    webview_->Navigate(targetUrl.c_str());
                  }
                  return S_OK;
                }

                if (!isUserInitiated && shieldsEnabled_) {
                  LogDebug(L"ShieldsEngine: Blocked unrequested script popup: " + targetUrl);
                  args->put_Handled(TRUE);
                  if (auto blkCb = onTrackerBlocked_) blkCb(targetUrl);
                  return S_OK;
                }

                if (shieldsEnabled_) {
                  std::wstring lowerTargetCheck = ToLowerAscii(targetUrl);
                  std::wstring lowerCurrCheck = ToLowerAscii(currentUrl_);
                  std::wstring tHostCheck = ShieldsEngine::ExtractHost(lowerTargetCheck);
                  std::wstring cHostCheck = ShieldsEngine::ExtractHost(lowerCurrCheck);
                  bool isOAuthPopup =
                      (lowerTargetCheck.find(L"accounts.google.") != std::wstring::npos ||
                       lowerTargetCheck.find(L"login.microsoftonline.") != std::wstring::npos ||
                       lowerTargetCheck.find(L"appleid.apple.com") != std::wstring::npos ||
                       lowerTargetCheck.find(L"/oauth") != std::wstring::npos ||
                       lowerTargetCheck.find(L"/auth/") != std::wstring::npos ||
                       lowerTargetCheck.find(L"/signin") != std::wstring::npos ||
                       lowerTargetCheck.find(L"meta.com") != std::wstring::npos);
                  bool isCrossOrig =
                      (!tHostCheck.empty() && !cHostCheck.empty() &&
                       tHostCheck != cHostCheck &&
                       !tHostCheck.ends_with(L"." + cHostCheck) &&
                       !cHostCheck.ends_with(L"." + tHostCheck));
                  bool isAffRedirect =
                      (lowerTargetCheck.find(L"s.shopee.co.id") != std::wstring::npos ||
                       lowerTargetCheck.find(L"spf.shopee.co.id") != std::wstring::npos ||
                       lowerTargetCheck.find(L"shope.ee") != std::wstring::npos ||
                       lowerTargetCheck.find(L"vt.tokopedia.com") != std::wstring::npos ||
                       lowerTargetCheck.find(L"tokopedia.link") != std::wstring::npos ||
                       lowerTargetCheck.find(L"c.lazada.co.id") != std::wstring::npos ||
                       lowerTargetCheck.find(L"invol.co") != std::wstring::npos ||
                       lowerTargetCheck.find(L"accesstrade") != std::wstring::npos);
                  bool isTrustedWatchHost =
                      (cHostCheck == L"youtube.com" || cHostCheck.ends_with(L".youtube.com") ||
                       cHostCheck == L"youtu.be" || cHostCheck == L"github.com" ||
                       cHostCheck.ends_with(L".github.com"));
                  bool isEmbedCtx =
                      !isTrustedWatchHost &&
                      (lowerCurrCheck.find(L"/e/") != std::wstring::npos ||
                       lowerCurrCheck.find(L"/embed/") != std::wstring::npos);
                  bool isBlankPopup =
                      (targetUrl.empty() || lowerTargetCheck == L"about:blank");
                  if (!isOAuthPopup &&
                      (ShieldsEngine::ShouldBlock(targetUrl, true) ||
                       (isCrossOrig && (isAffRedirect || isEmbedCtx)) ||
                       (isEmbedCtx && isBlankPopup))) {
                    LogDebug(L"ShieldsEngine: Blocked popup/popunder: " + targetUrl);
                    args->put_Handled(TRUE);
                    if (auto blkCb = onTrackerBlocked_) blkCb(targetUrl);
                    return S_OK;
                  }
                }

                if (isUserInitiated && onCreatePopupTab_ &&
                    !ShieldsEngine::ShouldBlock(targetUrl, shieldsEnabled_)) {
                  ComPtr<ICoreWebView2Deferral> deferral;
                  if (SUCCEEDED(args->GetDeferral(&deferral)) && deferral) {
                    ComPtr<ICoreWebView2NewWindowRequestedEventArgs> argsRef(
                        args);
                    LogDebug(L"NewWindowRequested: attaching deferred popup "
                             L"WebView for: " +
                             targetUrl);
                    onCreatePopupTab_(
                        targetUrl,
                        [alive, argsRef,
                         deferral](std::shared_ptr<IBrowserView> childView) {
                          if (alive && alive->load() && childView &&
                              childView->GetNativeWebViewHandle()) {
                            argsRef->put_NewWindow(
                                reinterpret_cast<ICoreWebView2 *>(
                                    childView->GetNativeWebViewHandle()));
                          }
                          argsRef->put_Handled(TRUE);
                          deferral->Complete();
                        });
                    return S_OK;
                  }
                }

                args->put_Handled(TRUE);

                std::wstring lowerTarget = targetUrl;
                std::transform(lowerTarget.begin(), lowerTarget.end(),
                               lowerTarget.begin(), ::towlower);
                std::wstring lowerCurrent = currentUrl_;
                std::transform(lowerCurrent.begin(), lowerCurrent.end(),
                               lowerCurrent.begin(), ::towlower);

                // File host popunder trap: filedon.co never opens legitimate
                // cross-origin popup windows!
                if (lowerCurrent.find(L"filedon.co") != std::wstring::npos &&
                    lowerTarget.find(L"filedon.co") == std::wstring::npos) {
                  LogDebug(L"ShieldsEngine: Blocked cross-origin popunder from "
                           L"filedon: " +
                           targetUrl);
                  if (auto blkCb = onTrackerBlocked_) {
                    blkCb(targetUrl);
                  }
                  return S_OK;
                }

                // Popunder / Ad Tab Shield: Intercept and drop malicious ad
                // popunders
                if (ShieldsEngine::ShouldBlock(targetUrl, shieldsEnabled_)) {
                  LogDebug(L"ShieldsEngine: Blocked popunder/ad tab: " +
                           targetUrl);
                  if (auto blkCb = onTrackerBlocked_) {
                    blkCb(targetUrl);
                  }
                  return S_OK;
                }

                if (auto nwCb = onNewWindowRequested_) {
                  nwCb(targetUrl);
                }
              }
              return S_OK;
            })
            .Get(),
        &tokenNewWindowRequested_);

    // 9c. ContextMenuRequested -> Add "Open link in new tab" and "Open link in
    // new private window"
    ComPtr<ICoreWebView2_11> webview11;
    if (SUCCEEDED(webview_.As(&webview11)) && webview11) {
      webview11->add_ContextMenuRequested(
          Callback<ICoreWebView2ContextMenuRequestedEventHandler>(
              [this, alive](
                  ICoreWebView2 *sender,
                  ICoreWebView2ContextMenuRequestedEventArgs *args) -> HRESULT {
                (void)sender;
                if (!alive || !alive->load())
                  return S_OK;
                if (!args)
                  return S_OK;

                ComPtr<ICoreWebView2ContextMenuTarget> target;
                BOOL hasLinkUri = FALSE;
                std::wstring linkUrl;
                if (SUCCEEDED(args->get_ContextMenuTarget(&target)) && target) {
                  if (SUCCEEDED(target->get_HasLinkUri(&hasLinkUri)) &&
                      hasLinkUri) {
                    PWSTR rawUri = nullptr;
                    if (SUCCEEDED(target->get_LinkUri(&rawUri)) && rawUri) {
                      linkUrl = rawUri;
                      CoTaskMemFree(rawUri);
                    }
                  }
                }

                ComPtr<ICoreWebView2Environment9> env9;
                if (SUCCEEDED(env_.As(&env9)) && env9) {
                  ComPtr<ICoreWebView2ContextMenuItemCollection> menuItems;
                  if (SUCCEEDED(args->get_MenuItems(&menuItems)) && menuItems) {
                    bool isIndonesian = false;
                    UINT32 count = 0;
                    if (SUCCEEDED(menuItems->get_Count(&count)) && count > 0) {
                      ComPtr<ICoreWebView2ContextMenuItem> firstItem;
                      if (SUCCEEDED(
                              menuItems->GetValueAtIndex(0, &firstItem)) &&
                          firstItem) {
                        LPWSTR label = nullptr;
                        if (SUCCEEDED(firstItem->get_Label(&label)) && label) {
                          std::wstring labelStr = label;
                          CoTaskMemFree(label);
                          if (labelStr.find(L"Buka") != std::wstring::npos ||
                              labelStr.find(L"tautan") != std::wstring::npos ||
                              labelStr.find(L"Terjemah") !=
                                  std::wstring::npos) {
                            isIndonesian = true;
                          }
                        }
                      }
                    }

                    if (hasLinkUri && !linkUrl.empty()) {
                      // Remove Chromium's default "openLinkInNewWindow" and
                      // "openLinkInNewTab" items to avoid duplicate entries and
                      // guarantee true OS new-window dispatching!
                      UINT32 curCount = 0;
                      if (SUCCEEDED(menuItems->get_Count(&curCount))) {
                        for (int i = (int)curCount - 1; i >= 0; --i) {
                          ComPtr<ICoreWebView2ContextMenuItem> itm;
                          if (SUCCEEDED(menuItems->GetValueAtIndex(i, &itm)) &&
                              itm) {
                            LPWSTR name = nullptr;
                            if (SUCCEEDED(itm->get_Name(&name)) && name) {
                              std::wstring n = name;
                              CoTaskMemFree(name);
                              if (n == L"openLinkInNewWindow" ||
                                  n == L"openLinkInNewTab") {
                                menuItems->RemoveValueAtIndex(i);
                              }
                            }
                          }
                        }
                      }

                      const wchar_t *labelNewTab =
                          isIndonesian ? L"Buka tautan di tab baru"
                                       : L"Open link in new tab";
                      const wchar_t *labelNewWindow =
                          isIndonesian ? L"Buka tautan di jendela baru"
                                       : L"Open link in new window";
                      const wchar_t *labelNewPrivate =
                          isIndonesian ? L"Buka tautan di jendela pribadi baru"
                                       : L"Open link in new private window";

                      // 1. "Open link in new tab"
                      ComPtr<ICoreWebView2ContextMenuItem> itemNewTab;
                      if (SUCCEEDED(env9->CreateContextMenuItem(
                              labelNewTab, nullptr,
                              COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND,
                              &itemNewTab)) &&
                          itemNewTab) {
                        itemNewTab->add_CustomItemSelected(
                            Callback<
                                ICoreWebView2CustomItemSelectedEventHandler>(
                                [this, alive,
                                 linkUrl](ICoreWebView2ContextMenuItem *,
                                          IUnknown *) -> HRESULT {
                                  if (alive && alive->load() &&
                                      onOpenLinkInNewTab_)
                                    onOpenLinkInNewTab_(linkUrl);
                                  return S_OK;
                                })
                                .Get(),
                            nullptr);
                        menuItems->InsertValueAtIndex(0, itemNewTab.Get());
                      }

                      // 2. "Open link in new window"
                      ComPtr<ICoreWebView2ContextMenuItem> itemNewWindow;
                      if (SUCCEEDED(env9->CreateContextMenuItem(
                              labelNewWindow, nullptr,
                              COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND,
                              &itemNewWindow)) &&
                          itemNewWindow) {
                        itemNewWindow->add_CustomItemSelected(
                            Callback<
                                ICoreWebView2CustomItemSelectedEventHandler>(
                                [this, alive,
                                 linkUrl](ICoreWebView2ContextMenuItem *,
                                          IUnknown *) -> HRESULT {
                                  if (alive && alive->load() &&
                                      onOpenLinkInNewWindow_)
                                    onOpenLinkInNewWindow_(linkUrl);
                                  return S_OK;
                                })
                                .Get(),
                            nullptr);
                        menuItems->InsertValueAtIndex(1, itemNewWindow.Get());
                      }

                      // 3. "Open link in new private window"
                      ComPtr<ICoreWebView2ContextMenuItem> itemNewPrivate;
                      if (SUCCEEDED(env9->CreateContextMenuItem(
                              labelNewPrivate, nullptr,
                              COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND,
                              &itemNewPrivate)) &&
                          itemNewPrivate) {
                        itemNewPrivate->add_CustomItemSelected(
                            Callback<
                                ICoreWebView2CustomItemSelectedEventHandler>(
                                [this, alive,
                                 linkUrl](ICoreWebView2ContextMenuItem *,
                                          IUnknown *) -> HRESULT {
                                  if (alive && alive->load() &&
                                      onOpenLinkInNewPrivateWindow_)
                                    onOpenLinkInNewPrivateWindow_(linkUrl);
                                  return S_OK;
                                })
                                .Get(),
                            nullptr);
                        menuItems->InsertValueAtIndex(2, itemNewPrivate.Get());
                      }
                    }

                    // 3. "Translate to Indonesian"
                    const wchar_t *labelTranslate =
                        isIndonesian ? L"🌐 Terjemahkan ke Bahasa Indonesia"
                                     : L"🌐 Translate to Indonesian";
                    ComPtr<ICoreWebView2ContextMenuItem> itemTranslate;
                    if (SUCCEEDED(env9->CreateContextMenuItem(
                            labelTranslate, nullptr,
                            COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND,
                            &itemTranslate)) &&
                        itemTranslate) {
                      itemTranslate->add_CustomItemSelected(
                          Callback<ICoreWebView2CustomItemSelectedEventHandler>(
                              [this, alive](ICoreWebView2ContextMenuItem *,
                                            IUnknown *) -> HRESULT {
                                if (alive && alive->load() && onTranslatePage_)
                                  onTranslatePage_(L"id");
                                return S_OK;
                              })
                              .Get(),
                          nullptr);
                      UINT32 curCount = 0;
                      menuItems->get_Count(&curCount);
                      menuItems->InsertValueAtIndex(
                          hasLinkUri ? (std::min)(curCount, 3u) : 0,
                          itemTranslate.Get());
                    }
                  }
                }
                return S_OK;
              })
              .Get(),
          &tokenContextMenuRequested_);
    }

    // 9b. ProcessFailed -> Automatic Recovery with infinite crash-loop guard
    webview_->add_ProcessFailed(
        Callback<
            ICoreWebView2ProcessFailedEventHandler>([this, alive](
                                                        ICoreWebView2 *sender,
                                                        ICoreWebView2ProcessFailedEventArgs
                                                            *args) -> HRESULT {
          (void)sender;
          if (!alive || !alive->load())
            return S_OK;
          COREWEBVIEW2_PROCESS_FAILED_KIND kind;
          if (SUCCEEDED(args->get_ProcessFailedKind(&kind))) {
            AppLogger::LogError(L"WebView2",
                                L"ProcessFailed kind=" + std::to_wstring(static_cast<int>(kind)) +
                                L" url=" + GetCurrentUrl() +
                                L" crashCount=" + std::to_wstring(crashCount_));
            if (controller_) {
              if (isVisible_) {
                ForceRepaint();
              } else {
                controller_->NotifyParentWindowPositionChanged();
              }
            }
            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_GPU_PROCESS_EXITED) {
              // Chromium automatically restarts GPU / falls back to SwiftShader after repeated
              // GPU exits; never overwrite the user's tab with an error page on GPU recovery.
              ForceRepaint();
            } else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                       kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                       kind == COREWEBVIEW2_PROCESS_FAILED_KIND_FRAME_RENDER_PROCESS_EXITED ||
                       kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
              auto now = std::chrono::steady_clock::now();
              if (lastCrashTime_.time_since_epoch().count() == 0 ||
                  std::chrono::duration_cast<std::chrono::seconds>(
                      now - lastCrashTime_)
                          .count() > 30) {
                crashCount_ = 0;
              }
              lastCrashTime_ = now;
              if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
                if (crashCount_ < 1 && webview_) {
                  ++crashCount_;
                  webview_->Reload();
                } else {
                  ShowErrorPage(GetCurrentUrl(), COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT);
                }
              } else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                ShowErrorPage(GetCurrentUrl(), COREWEBVIEW2_WEB_ERROR_STATUS_UNEXPECTED_ERROR);
              } else if (crashCount_ < 2) {
                ++crashCount_;
                if (webview_)
                  webview_->Reload();
              } else {
                ShowErrorPage(GetCurrentUrl(),
                              COREWEBVIEW2_WEB_ERROR_STATUS_UNEXPECTED_ERROR);
              }
            }
          }
          return S_OK;
        }).Get(),
        &tokenProcessFailed_);

    // 10. ContainsFullScreenElementChanged -> Fullscreen HTML5 / YouTube video
    webview_->add_ContainsFullScreenElementChanged(
        Callback<ICoreWebView2ContainsFullScreenElementChangedEventHandler>(
            [this, alive](ICoreWebView2 *sender, IUnknown *args) -> HRESULT {
              (void)args;
              if (!alive || !alive->load())
                return S_OK;
              BOOL isFull = FALSE;
              if (SUCCEEDED(sender->get_ContainsFullScreenElement(&isFull))) {
                if (auto fsCb = onFullScreenChanged_) {
                  fsCb(isFull == TRUE);
                }
              }
              return S_OK;
            })
            .Get(),
        &tokenFullScreenChanged_);

    // 11. IsDocumentPlayingAudioChanged -> Sound indicator on tab
    ComPtr<ICoreWebView2_8> webview8;
    if (SUCCEEDED(webview_.As(&webview8)) && webview8) {
      webview8->add_IsDocumentPlayingAudioChanged(
          Callback<ICoreWebView2IsDocumentPlayingAudioChangedEventHandler>(
              [this, alive](ICoreWebView2 *sender, IUnknown *args) -> HRESULT {
                (void)args;
                if (!alive || !alive->load())
                  return S_OK;
                ComPtr<ICoreWebView2_8> v8;
                if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&v8))) &&
                    v8) {
                  BOOL isPlaying = FALSE;
                  if (SUCCEEDED(v8->get_IsDocumentPlayingAudio(&isPlaying))) {
                    isPlayingAudio_ = (isPlaying == TRUE);
                    if (auto auCb = onAudioStateChanged_) {
                      auCb(isPlaying == TRUE);
                    }
                  }
                }
                return S_OK;
              })
              .Get(),
          &tokenAudioChanged_);
    }

    // 12. FaviconChanged
    ComPtr<ICoreWebView2_15> webview15;
    if (SUCCEEDED(webview_.As(&webview15)) && webview15) {
      webview15->add_FaviconChanged(
          Callback<ICoreWebView2FaviconChangedEventHandler>(
              [this, alive](ICoreWebView2 *sender, IUnknown *args) -> HRESULT {
                (void)args;
                if (!alive || !alive->load() || !onFaviconReceived_)
                  return S_OK;
                ComPtr<ICoreWebView2_15> v15;
                if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&v15))) &&
                    v15) {
                  PWSTR favUriPtr = nullptr;
                  std::wstring capturedFavUri;
                  if (SUCCEEDED(v15->get_FaviconUri(&favUriPtr)) && favUriPtr) {
                    capturedFavUri = favUriPtr;
                    CoTaskMemFree(favUriPtr);
                  }
                  if (capturedFavUri.empty()) {
                    // Chromium resets FaviconUri to empty during navigation commit;
                    // ignore so sibling tabs sharing the same origin do not flash to globe.
                    return S_OK;
                  }
                  std::wstring capturedUrl = currentUrl_;
                  v15->GetFavicon(
                      COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
                      Callback<ICoreWebView2GetFaviconCompletedHandler>(
                          [this, alive, capturedUrl](HRESULT hrFav,
                                                     IStream *imageStream) -> HRESULT {
                            if (!alive || !alive->load())
                              return S_OK;
                            if (SUCCEEDED(hrFav) && imageStream) {
                              STATSTG stat;
                              if (SUCCEEDED(imageStream->Stat(
                                      &stat, STATFLAG_NONAME))) {
                                ULONG sz =
                                    static_cast<ULONG>(stat.cbSize.QuadPart);
                                if (sz > 0 && sz < 512 * 1024) {
                                  std::vector<uint8_t> pngBytes(sz);
                                  ULONG bytesRead = 0;
                                  LARGE_INTEGER zero{};
                                  imageStream->Seek(zero, STREAM_SEEK_SET,
                                                    nullptr);
                                  imageStream->Read(pngBytes.data(), sz,
                                                    &bytesRead);
                                  pngBytes.resize(bytesRead);
                                  if (!pngBytes.empty()) {
                                    if (auto favCb = onFaviconReceived_)
                                      favCb(capturedUrl, pngBytes);
                                  }
                                }
                              }
                            }
                            return S_OK;
                          })
                          .Get());
                }
                return S_OK;
              })
              .Get(),
          &tokenFaviconChanged_);
    }

    // 13. PermissionRequested -> Custom UI Prompt & Database Persistence
    webview_->add_PermissionRequested(
        Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [this, alive](
                ICoreWebView2 *sender,
                ICoreWebView2PermissionRequestedEventArgs *args) -> HRESULT {
              (void)sender;
              if (!alive || !alive->load())
                return S_OK;
              COREWEBVIEW2_PERMISSION_KIND kind;
              if (FAILED(args->get_PermissionKind(&kind))) {
                args->put_State(COREWEBVIEW2_PERMISSION_STATE_DEFAULT);
                return S_OK;
              }

              PWSTR uri = nullptr;
              args->get_Uri(&uri);
              std::wstring origin = uri ? uri : L"";
              if (uri)
                CoTaskMemFree(uri);

              if (TryAutoAllowTrustedInternalPermission(sender, args, origin,
                                                        currentUrl_)) {
                return S_OK;
              }

              std::wstring originBase = ExtractSchemeAndOrigin(origin);
              if (onPermissionRequested_) {
                ComPtr<ICoreWebView2PermissionRequestedEventArgs3> args3;
                args->QueryInterface(IID_PPV_ARGS(&args3));
                ComPtr<ICoreWebView2PermissionRequestedEventArgs2> args2;
                if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) &&
                    args2) {
                  args2->put_Handled(TRUE);
                }
                ComPtr<ICoreWebView2Deferral> deferral;
                if (SUCCEEDED(args->GetDeferral(&deferral)) && deferral) {
                  ComPtr<ICoreWebView2PermissionRequestedEventArgs> argsCopy =
                      args;
                  ComPtr<ICoreWebView2_13> v13;
                  ComPtr<ICoreWebView2Profile> profile;
                  if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&v13))) &&
                      v13) {
                    v13->get_Profile(&profile);
                  }
                  bool privCtx = isPrivateOrProxyContext_;
                  if (auto permCb = onPermissionRequested_) {
                    permCb(
                        originBase, static_cast<int>(kind),
                        [argsCopy, args3, profile, deferral, kind,
                         originBase, privCtx](bool allow, bool saveInProfile) {
                          bool effSave = saveInProfile && !privCtx;
                          if (args3) {
                            args3->put_SavesInProfile(effSave ? TRUE : FALSE);
                          }
                          argsCopy->put_State(
                              allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                    : COREWEBVIEW2_PERMISSION_STATE_DENY);
                          if (effSave && profile) {
                            ComPtr<ICoreWebView2Profile4> prof4;
                            if (SUCCEEDED(profile.As(&prof4)) && prof4) {
                              prof4->SetPermissionState(
                                  kind, originBase.c_str(),
                                  allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                        : COREWEBVIEW2_PERMISSION_STATE_DENY,
                                  nullptr);
                            }
                          }
                          deferral->Complete();
                        });
                    return S_OK;
                  }
                }
              }

              args->put_State(COREWEBVIEW2_PERMISSION_STATE_DEFAULT);
              return S_OK;
            })
            .Get(),
        &tokenPermissionRequested_);

    // 13b. Frame PermissionRequested -> For iframes (Zoom Web, Teams, Discord
    // Web)
    ComPtr<ICoreWebView2_4> webview4Frame;
    if (SUCCEEDED(webview_.As(&webview4Frame)) && webview4Frame) {
      webview4Frame->add_FrameCreated(
          Callback<
              ICoreWebView2FrameCreatedEventHandler>([this, alive](
                                                         ICoreWebView2 *sender,
                                                         ICoreWebView2FrameCreatedEventArgs
                                                             *args) -> HRESULT {
            (void)sender;
            if (!alive || !alive->load())
              return S_OK;
            ComPtr<ICoreWebView2Frame> frame;
            if (SUCCEEDED(args->get_Frame(&frame)) && frame) {
              ComPtr<ICoreWebView2Frame3> frame3;
              if (SUCCEEDED(frame.As(&frame3)) && frame3) {
                EventRegistrationToken fToken{};
                frame3->add_PermissionRequested(
                    Callback<ICoreWebView2FramePermissionRequestedEventHandler>(
                        [this, alive](ICoreWebView2Frame *senderFrame,
                                      ICoreWebView2PermissionRequestedEventArgs
                                          *fArgs) -> HRESULT {
                          (void)senderFrame;
                          if (!alive || !alive->load())
                            return S_OK;
                          COREWEBVIEW2_PERMISSION_KIND fKind;
                          if (FAILED(fArgs->get_PermissionKind(&fKind))) {
                            fArgs->put_State(
                                COREWEBVIEW2_PERMISSION_STATE_DEFAULT);
                            return S_OK;
                          }
                          PWSTR fUri = nullptr;
                          fArgs->get_Uri(&fUri);
                          std::wstring fOrigin = fUri ? fUri : L"";
                          if (fUri)
                            CoTaskMemFree(fUri);

                          if (TryAutoAllowTrustedInternalPermission(
                                  webview_.Get(), fArgs, fOrigin,
                                  currentUrl_)) {
                            return S_OK;
                          }

                          std::wstring fOriginBase =
                              ExtractSchemeAndOrigin(fOrigin);
                          if (auto permCb = onPermissionRequested_) {
                            ComPtr<ICoreWebView2PermissionRequestedEventArgs3>
                                fArgs3;
                            fArgs->QueryInterface(IID_PPV_ARGS(&fArgs3));
                            ComPtr<ICoreWebView2PermissionRequestedEventArgs2>
                                fArgs2;
                            if (SUCCEEDED(fArgs->QueryInterface(
                                    IID_PPV_ARGS(&fArgs2))) &&
                                fArgs2) {
                              fArgs2->put_Handled(TRUE);
                            }
                            ComPtr<ICoreWebView2Deferral> fDeferral;
                            if (SUCCEEDED(fArgs->GetDeferral(&fDeferral)) &&
                                fDeferral) {
                              ComPtr<ICoreWebView2PermissionRequestedEventArgs>
                                  copy = fArgs;
                              ComPtr<ICoreWebView2_13> v13;
                              ComPtr<ICoreWebView2Profile> profile;
                              if (webview_ &&
                                  SUCCEEDED(webview_->QueryInterface(
                                      IID_PPV_ARGS(&v13))) &&
                                  v13) {
                                v13->get_Profile(&profile);
                              }
                              bool privCtx = isPrivateOrProxyContext_;
                              permCb(
                                  fOriginBase, static_cast<int>(fKind),
                                  [copy, fArgs3, profile, fDeferral, fKind,
                                   fOriginBase, privCtx](bool allow,
                                                         bool saveInProfile) {
                                    bool effSave = saveInProfile && !privCtx;
                                    if (fArgs3) {
                                      fArgs3->put_SavesInProfile(
                                          effSave ? TRUE : FALSE);
                                    }
                                    copy->put_State(
                                        allow
                                            ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                            : COREWEBVIEW2_PERMISSION_STATE_DENY);
                                    if (effSave && profile) {
                                      ComPtr<ICoreWebView2Profile4> prof4;
                                      if (SUCCEEDED(profile.As(&prof4)) &&
                                          prof4) {
                                        prof4->SetPermissionState(
                                            fKind, fOriginBase.c_str(),
                                            allow
                                                ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                                : COREWEBVIEW2_PERMISSION_STATE_DENY,
                                            nullptr);
                                      }
                                    }
                                    fDeferral->Complete();
                                  });
                              return S_OK;
                            }
                          }
                          fArgs->put_State(
                              COREWEBVIEW2_PERMISSION_STATE_DEFAULT);
                          return S_OK;
                        })
                        .Get(),
                    &fToken);
                if (fToken.value) {
                  framePermissionTokens_.emplace_back(frame3, fToken);
                  EventRegistrationToken dToken{};
                  ICoreWebView2Frame *rawFrame = frame.Get();
                  if (SUCCEEDED(frame->add_Destroyed(
                          Callback<ICoreWebView2FrameDestroyedEventHandler>(
                              [this, alive, rawFrame](ICoreWebView2Frame *,
                                                       IUnknown *) -> HRESULT {
                                if (!alive || !alive->load())
                                  return S_OK;
                                for (auto it = framePermissionTokens_.begin();
                                     it != framePermissionTokens_.end(); ++it) {
                                  if (it->first.Get() == static_cast<IUnknown *>(rawFrame) ||
                                      [&]() {
                                        ComPtr<ICoreWebView2Frame> fCheck;
                                        return SUCCEEDED(it->first.As(&fCheck)) &&
                                               fCheck.Get() == rawFrame;
                                      }()) {
                                    if (it->second.value) {
                                      it->first->remove_PermissionRequested(it->second);
                                    }
                                    framePermissionTokens_.erase(it);
                                    break;
                                  }
                                }
                                for (auto it = frameDestroyedTokens_.begin();
                                     it != frameDestroyedTokens_.end(); ++it) {
                                  if (it->first.Get() == rawFrame) {
                                    if (it->second.value) {
                                      it->first->remove_Destroyed(it->second);
                                    }
                                    frameDestroyedTokens_.erase(it);
                                    break;
                                  }
                                }
                                return S_OK;
                              })
                              .Get(),
                          &dToken)) &&
                      dToken.value) {
                    frameDestroyedTokens_.emplace_back(frame, dToken);
                  }
                }
              }
            }
            return S_OK;
          }).Get(),
          &tokenFrameCreated_);
    }

    // 14. BasicAuthenticationRequested -> HTTP Basic Auth (Tomcat Manager,
    // routers, proxy)
    ComPtr<ICoreWebView2_10> webview10;
    if (SUCCEEDED(webview_.As(&webview10)) && webview10) {
      webview10->add_BasicAuthenticationRequested(
          Callback<ICoreWebView2BasicAuthenticationRequestedEventHandler>(
              [this, alive](ICoreWebView2 *sender,
                            ICoreWebView2BasicAuthenticationRequestedEventArgs
                                *args) -> HRESULT {
                (void)sender;
                if (!alive || !alive->load())
                  return S_OK;
                PWSTR uri = nullptr;
                args->get_Uri(&uri);
                std::wstring originUri = uri ? uri : L"";
                if (uri)
                  CoTaskMemFree(uri);

                PWSTR challenge = nullptr;
                args->get_Challenge(&challenge);
                std::wstring serverChallenge = challenge ? challenge : L"";
                if (challenge)
                  CoTaskMemFree(challenge);

                if (onBasicAuthenticationRequested_) {
                  ComPtr<ICoreWebView2Deferral> deferral;
                  if (FAILED(args->GetDeferral(&deferral)) || !deferral)
                    return S_OK;
                  ComPtr<ICoreWebView2BasicAuthenticationRequestedEventArgs>
                      argsCopy = args;
                  onBasicAuthenticationRequested_(
                      originUri, serverChallenge,
                      [argsCopy, deferral](const std::wstring &user,
                                           const std::wstring &pass,
                                           bool cancel) {
                        if (cancel) {
                          argsCopy->put_Cancel(TRUE);
                        } else {
                          ComPtr<ICoreWebView2BasicAuthenticationResponse> resp;
                          if (SUCCEEDED(argsCopy->get_Response(&resp)) &&
                              resp) {
                            resp->put_UserName(user.c_str());
                            resp->put_Password(pass.c_str());
                          }
                        }
                        if (deferral)
                          deferral->Complete();
                      });
                  return S_OK;
                }
                return S_OK;
              })
              .Get(),
          &tokenBasicAuthRequested_);
    }

    // 15. StatusBarTextChanged -> Link hover preview bubble
    ComPtr<ICoreWebView2_12> webview12;
    if (SUCCEEDED(webview_.As(&webview12)) && webview12) {
      webview12->add_StatusBarTextChanged(
          Callback<ICoreWebView2StatusBarTextChangedEventHandler>(
              [this, alive](ICoreWebView2 *sender, IUnknown *args) -> HRESULT {
                (void)args;
                if (!alive || !alive->load())
                  return S_OK;
                ComPtr<ICoreWebView2_12> v12;
                if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&v12))) &&
                    v12) {
                  LPWSTR statusText = nullptr;
                  if (SUCCEEDED(v12->get_StatusBarText(&statusText))) {
                    std::wstring txt = statusText ? statusText : L"";
                    if (statusText)
                      CoTaskMemFree(statusText);
                    if (auto sbCb = onStatusBarTextChanged_) {
                      sbCb(txt);
                    }
                  }
                }
                return S_OK;
              })
              .Get(),
          &tokenStatusBarChanged_);
    }

    // 16. WindowCloseRequested -> window.close() closes tab cleanly
    webview_->add_WindowCloseRequested(
        Callback<ICoreWebView2WindowCloseRequestedEventHandler>(
            [this, alive](ICoreWebView2 *sender, IUnknown *args) -> HRESULT {
              (void)sender;
              (void)args;
              if (!alive || !alive->load())
                return S_OK;
              auto closeCb = onWindowCloseRequested_;
              if (closeCb) {
                closeCb();
              }
              return S_OK;
            })
            .Get(),
        &tokenWindowCloseRequested_);

    // 17. ServerCertificateErrorDetected -> Allow only user-approved cert exceptions pinned by SHA-256 thumbprint
    ComPtr<ICoreWebView2_14> webview14;
    if (SUCCEEDED(webview_.As(&webview14)) && webview14) {
      webview14->add_ServerCertificateErrorDetected(
          Callback<ICoreWebView2ServerCertificateErrorDetectedEventHandler>(
              [this, alive](
                  ICoreWebView2 *sender,
                  ICoreWebView2ServerCertificateErrorDetectedEventArgs *args)
                  -> HRESULT {
                (void)sender;
                if (!alive || !alive->load() || !args)
                  return S_OK;
                PWSTR reqUri = nullptr;
                args->get_RequestUri(&reqUri);
                std::wstring uri = reqUri ? reqUri : L"";
                if (reqUri)
                  CoTaskMemFree(reqUri);

                std::wstring certPinHex;
                ComPtr<ICoreWebView2Certificate> cert;
                if (SUCCEEDED(args->get_ServerCertificate(&cert)) && cert) {
                  LPWSTR pem = nullptr;
                  if (SUCCEEDED(cert->ToPemEncoding(&pem)) && pem) {
                    certPinHex = ComputeSha256HexFromWide(pem);
                    CoTaskMemFree(pem);
                  }
                }
                bool trustedHost = (!uri.empty() && !certPinHex.empty() &&
                                    IsTrustedCertificateHost(uri, certPinHex,
                                                             isPrivateOrProxyContext_));
                LogDebug(L"ServerCertificateErrorDetected: uri=" + uri +
                         L", trusted=" + (trustedHost ? L"1" : L"0"));
                if (trustedHost) {
                  lastCertErrorUrl_.clear();
                  lastCertErrorPin_.clear();
                  args->put_Action(
                      COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_ALWAYS_ALLOW);
                } else {
                  COREWEBVIEW2_WEB_ERROR_STATUS certErr =
                      COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID;
                  args->get_ErrorStatus(&certErr);
                  std::wstring reqHost = ToLowerAscii(ShieldsEngine::ExtractHost(uri));
                  std::wstring navHost = ToLowerAscii(ShieldsEngine::ExtractHost(pendingNavUrl_));
                  if ((!navHost.empty() && reqHost == navHost) ||
                      (navHost.empty() && lastCertErrorUrl_.empty())) {
                    lastCertErrorUrl_ = uri;
                    lastCertErrorPin_ = certPinHex;
                    lastCertErrorStatus_ = certErr;
                  }
                  args->put_Action(
                      COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_DEFAULT);
                }
                return S_OK;
              })
              .Get(),
          &tokenServerCertError_);
    }
  }

  void ShowErrorPage(const std::wstring &rawFailedUrl,
                     COREWEBVIEW2_WEB_ERROR_STATUS errorStatus) {
    if (!webview_)
      return;

    std::wstring failedUrl = rawFailedUrl;
    if (failedUrl.rfind(L"data:", 0) == 0 ||
        failedUrl.find(L"error.html") != std::wstring::npos ||
        failedUrl.empty() || failedUrl == L"about:blank") {
      if (pendingNavUrl_.rfind(L"data:", 0) != 0 &&
          pendingNavUrl_.find(L"error.html") == std::wstring::npos &&
          !pendingNavUrl_.empty() && pendingNavUrl_ != L"about:blank") {
        failedUrl = pendingNavUrl_;
      } else if (currentUrl_.rfind(L"data:", 0) != 0 &&
                 currentUrl_.find(L"error.html") == std::wstring::npos &&
                 !currentUrl_.empty() && currentUrl_ != L"about:blank") {
        failedUrl = currentUrl_;
      } else {
        failedUrl = L"adenix://error";
      }
    }

    // Retain clean destination URL in state
    if (failedUrl != L"adenix://error" && failedUrl.rfind(L"data:", 0) != 0) {
      currentUrl_ = failedUrl;
      pendingNavUrl_ = failedUrl;
    }

    // Generate nonce BEFORE serializing it into the HTML template!
    errorPageNonce_ = GenerateHexNonceW();

    std::wstring errName = L"ERR_CONNECTION_FAILED";
    std::wstring errDesc =
        L"The server refused connection or the URL is currently inaccessible.";

    switch (errorStatus) {
    case COREWEBVIEW2_WEB_ERROR_STATUS_CANNOT_CONNECT:
      errName = L"ERR_CONNECTION_REFUSED";
      errDesc = L"The target machine actively refused the connection. The "
                L"service might not be running on that port.";
      break;
    case COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE:
      errName = L"ERR_ADDRESS_UNREACHABLE";
      errDesc =
          L"The server IP address or host is unreachable from your network.";
      break;
    case COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT:
      errName = L"ERR_CONNECTION_TIMED_OUT";
      errDesc = L"The connection timed out before the server could respond.";
      break;
    case COREWEBVIEW2_WEB_ERROR_STATUS_HOST_NAME_NOT_RESOLVED:
      errName = L"ERR_NAME_NOT_RESOLVED";
      errDesc = L"The DNS server could not resolve the hostname.";
      break;
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_COMMON_NAME_IS_INCORRECT:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_EXPIRED:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CLIENT_CERTIFICATE_CONTAINS_ERRORS:
      errName = L"ERR_SSL_PROTOCOL_ERROR";
      errDesc = L"A secure SSL/TLS connection could not be established. If "
                L"this is a local server, it may only support plain HTTP.";
      break;
    case COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_RESET:
      errName = L"ERR_CONNECTION_RESET";
      errDesc =
          L"The connection was forcibly closed or reset by the remote server.";
      break;
    default:
      break;
    }

    bool isCertError =
        (errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_COMMON_NAME_IS_INCORRECT ||
         errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_EXPIRED ||
         errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID ||
         errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED ||
         errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_CLIENT_CERTIFICATE_CONTAINS_ERRORS);
    std::wstring failedHost = ShieldsEngine::ExtractHost(failedUrl);
    bool isLanHost = IsPrivateLanHost(failedHost);
    if (isCertError) {
      if (isLanHost) {
        errDesc =
            L"Sertifikat SSL server lokal (" + failedHost +
            L") bersifat self-signed / tidak diterbitkan oleh CA publik. "
            L"Klik tombol di bawah untuk menyetujui sertifikat server lokal ini "
            L"dan membukanya langsung (seperti opsi 'Accept the Risk' di Firefox).";
      } else {
        errDesc =
            L"Sertifikat SSL/TLS server ini tidak dipercaya, self-signed, atau "
            L"nama host tidak cocok. Jika Anda memercayai server ini, klik "
            L"tombol Lanjutkan di bawah.";
      }
    }

    std::string anycastBlockedIp;
    std::string anycastHealthyIp;
    bool isOnionHost = ToLowerAscii(failedHost).ends_with(L".onion");
    // NEVER probe OS DNS / clearnet TCP when in Tor/Proxy/Private mode or for .onion hosts!
    // Check in-memory non-blocking cache synchronously (0ms UI block); probe async in background.
    if (!isPrivateOrProxyContext_ && !isOnionHost && !isLanHost &&
        (errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT ||
         errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE ||
         errorStatus == COREWEBVIEW2_WEB_ERROR_STATUS_CANNOT_CONNECT)) {
      if (TryGetCachedAnycastFallback(failedHost, anycastBlockedIp,
                                      anycastHealthyIp)) {
        SaveAnycastBypassRule(failedHost, anycastHealthyIp);
        errName = L"ERR_CONNECTION_TIMED_OUT (ISP_ROUTE_BLOCKED)";
        errDesc =
            L"IP server tujuan (" + WidenAscii(anycastBlockedIp) +
            L") diblokir atau time-out pada jaringan/ISP Anda, namun node Anycast resmi (" +
            WidenAscii(anycastHealthyIp) +
            L") merespons normal. Klik tombol Node Alternatif di bawah untuk membukanya.";
      } else {
        QueueAsyncAnycastProbe(failedHost);
      }
    }

    bool isHttps = (failedUrl.rfind(L"https://", 0) == 0);
    std::wstring httpUrl = isHttps ? (L"http://" + failedUrl.substr(8)) : L"";
    std::wstring trustCertBtn =
        (isHttps && isCertError)
            ? L"<button class=\"btn btn-primary\" id=\"btnTrustCert\">🔓 "
              L"Tetap Lanjutkan Buka Situs (Izinkan Sertifikat)</button>"
            : L"";
    std::wstring anycastFallbackBtn =
        !anycastHealthyIp.empty()
            ? L"<button class=\"btn btn-primary\" id=\"btnAnycastBypass\">⚡ "
              L"Buka via Node Alternatif (" +
                  WidenAscii(anycastHealthyIp) + L")</button>"
            : L"";
    std::wstring httpFallbackBtn =
        isHttps ? L"<button class=\"btn btn-http\" id=\"btnHttpFallback\">🌐 "
                  L"Coba Buka via HTTP (Unencrypted)</button>"
                : L"";
    std::wstring torBtnHtml =
        isLanHost
            ? L""
            : L"<button class=\"btn btn-tor\" id=\"btnTor\">🛡️ Buka Tanpa "
              L"VPN (Tor Exit SG/Global)</button>";

    // Do not auto-redirect tabs into an empty Tor/fallback profile on transient network errors,
    // which would drop active cookies/login sessions (e.g. WhatsApp Web, GitHub, Gmail).
    // Keep the one-click Tor button on the error page so users opt in explicitly.
    bool smartGeoAuto = false;

    std::wostringstream html;
    html << LR"raw(<!DOCTYPE html>
<html lang="id">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>Situs Tidak Dapat Dijangkau - Adenix Browser</title>
  <style>
    :root {
      --bg: #0f1117;
      --card-bg: #161822;
      --card-border: #282d40;
      --text-main: #ffffff;
      --text-sub: #9ca3af;
      --accent: #00f2fe;
      --accent-blue: #2563eb;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; font-family: 'Segoe UI Variable Display', 'Segoe UI', system-ui, sans-serif; }
    body { background: var(--bg); color: var(--text-main); min-height: 100vh; display: flex; flex-direction: column; align-items: center; justify-content: center; padding: 2rem; }
    .card { background: var(--card-bg); border: 1px solid var(--card-border); border-radius: 20px; padding: 2.8rem 2.2rem; max-width: 580px; width: 100%; text-align: center; box-shadow: 0 20px 50px rgba(0,0,0,0.6); }
    .logo-container { margin-bottom: 1.2rem; display: flex; justify-content: center; }
    .logo-img { width: 72px; height: 72px; filter: drop-shadow(0 0 16px rgba(0, 242, 254, 0.45)); }
    h1 { font-size: 1.65rem; font-weight: 700; margin-bottom: 0.6rem; color: var(--text-main); }
    .url-badge { display: inline-block; background: #202434; border: 1px solid #32394e; border-radius: 8px; padding: 0.4rem 0.9rem; font-family: Consolas, monospace; font-size: 0.88rem; color: #38bdf8; word-break: break-all; margin-bottom: 1rem; max-width: 90%; }
    p.desc { color: var(--text-sub); font-size: 0.95rem; line-height: 1.55; margin-bottom: 0.8rem; }
    .error-tag { display: inline-block; font-size: 0.78rem; font-weight: 600; color: #ef4444; background: rgba(239, 68, 68, 0.12); border: 1px solid rgba(239, 68, 68, 0.3); border-radius: 6px; padding: 0.25rem 0.65rem; margin-bottom: 1.8rem; font-family: Consolas, monospace; }
    .actions { display: flex; gap: 0.8rem; justify-content: center; flex-wrap: wrap; }
    button, a.btn { padding: 0.75rem 1.4rem; font-size: 0.92rem; font-weight: 600; border-radius: 9999px; cursor: pointer; text-decoration: none; transition: all 0.2s ease; display: inline-flex; align-items: center; gap: 0.5rem; }
    .btn-primary { background: linear-gradient(135deg, var(--accent), var(--accent-blue)); color: #ffffff; border: none; box-shadow: 0 4px 15px rgba(0, 242, 254, 0.3); }
    .btn-primary:hover { opacity: 0.92; transform: translateY(-2px); }
    .btn-http { background: linear-gradient(135deg, #f59e0b, #d97706); color: #ffffff; border: none; box-shadow: 0 4px 15px rgba(245, 158, 11, 0.3); }
    .btn-http:hover { opacity: 0.92; transform: translateY(-2px); }
    .btn-secondary { background: #202432; color: var(--text-main); border: 1px solid var(--card-border); }
    .btn-secondary:hover { background: #2c3246; transform: translateY(-2px); }
    .btn-tor { background: linear-gradient(135deg, #7c3aed, #9333ea); color: #ffffff; border: none; box-shadow: 0 4px 15px rgba(124, 58, 237, 0.35); }
    .btn-tor:hover { opacity: 0.92; transform: translateY(-2px); }
    .footer { margin-top: 2rem; font-size: 0.82rem; color: var(--text-sub); display: flex; align-items: center; justify-content: center; gap: 0.5rem; }
  </style>
</head>
<body>
  <div class="card">
    <div class="logo-container">
      <svg class="logo-img" viewBox="0 0 512 512" fill="none" xmlns="http://www.w3.org/2000/svg">
        <rect width="512" height="512" rx="112" fill="#161822" stroke="#282d40" stroke-width="4"/>
        <path d="M 256 80 L 396 144 C 396 264 344 362 256 414 C 168 362 116 264 116 144 Z" stroke="#00F2FE" stroke-width="14" stroke-linejoin="round"/>
        <path d="M 256 130 L 170 330 L 210 330 L 238 260 L 274 260 L 256 215 Z" fill="#00F2FE"/>
        <path d="M 256 130 L 274 215 L 302 215 L 274 260 L 302 330 L 342 330 Z" fill="#3B82F6"/>
        <polygon points="256,195 274,240 256,252 238,240" fill="#FFFFFF"/>
      </svg>
    </div>
    <h1>Situs Tidak Dapat Dijangkau</h1>
    <div class="url-badge">)raw"
         << EscapeHtml(failedUrl) << LR"raw(</div>
    <p class="desc">)raw"
         << EscapeHtml(errDesc) << LR"raw(</p>
    <div><span class="error-tag">)raw"
         << EscapeHtml(errName) << LR"raw(</span></div>
    <div class="actions">
      )raw"
         << trustCertBtn << anycastFallbackBtn << httpFallbackBtn << torBtnHtml << LR"raw(
      <button class="btn btn-primary" id="btnRetry">↻ Coba Lagi</button>
      <button class="btn btn-secondary" id="btnNewTab">🏠 Tab Baru</button>
    </div>
    <div class="footer">
      <span>🛡️ Adenix Shields Active</span>
      <span>•</span>
      <span>Adenix Core Engine</span>
    </div>
  </div>
  <script>
    const failedUrl = ")raw"
         << EscapeJs(failedUrl) << LR"raw(";
    const httpFallbackUrl = ")raw"
         << EscapeJs(httpUrl) << LR"raw(";
    const errNonce = ")raw"
         << EscapeJs(errorPageNonce_) << LR"raw(";
    function openUrl(target) {
      if (!target) return;
      if (window.chrome && window.chrome.webview) {
        window.chrome.webview.postMessage(JSON.stringify({action: 'navigate', nonce: errNonce, url: target}));
      } else {
        window.location.href = target;
      }
    }
    const anycastHealthy = )raw"
         << (!anycastHealthyIp.empty() ? L"true" : L"false") << LR"raw(;
    const smartGeoAuto = )raw"
         << (smartGeoAuto ? L"true" : L"false") << LR"raw(;
    document.getElementById('btnTrustCert')?.addEventListener('click', () => {
      if (window.chrome && window.chrome.webview && failedUrl && failedUrl !== 'about:blank' && failedUrl !== 'adenix://error') {
        window.chrome.webview.postMessage(JSON.stringify({action: 'trustCertificateAndNavigate', nonce: errNonce, url: failedUrl}));
      }
    });
    document.getElementById('btnAnycastBypass')?.addEventListener('click', () => {
      if (window.chrome && window.chrome.webview && failedUrl && failedUrl !== 'about:blank' && failedUrl !== 'adenix://error') {
        window.chrome.webview.postMessage(JSON.stringify({action: 'openAnycastBypass', nonce: errNonce, url: failedUrl, auto: '0'}));
      }
    });
    if (anycastHealthy && window.chrome && window.chrome.webview && failedUrl && failedUrl !== 'about:blank' && failedUrl !== 'adenix://error') {
      setTimeout(() => {
        window.chrome.webview.postMessage(JSON.stringify({action: 'openAnycastBypass', nonce: errNonce, url: failedUrl, auto: '1'}));
      }, 60);
    } else if (smartGeoAuto && window.chrome && window.chrome.webview && failedUrl && failedUrl !== 'about:blank' && failedUrl !== 'adenix://error') {
      setTimeout(() => {
        window.chrome.webview.postMessage(JSON.stringify({action: 'openGeoBypass', nonce: errNonce, url: failedUrl, country: 'auto', auto: '1'}));
      }, 150);
    }
    document.getElementById('btnHttpFallback')?.addEventListener('click', () => {
      if (!httpFallbackUrl) return;
      if (window.chrome && window.chrome.webview) {
        window.chrome.webview.postMessage(JSON.stringify({action: 'openHttpFallback', nonce: errNonce, url: httpFallbackUrl}));
      } else {
        window.location.href = httpFallbackUrl;
      }
    });
    document.getElementById('btnRetry').addEventListener('click', () => openUrl(failedUrl));
    document.getElementById('btnNewTab').addEventListener('click', () => openUrl('adenix://newtab'));
    document.getElementById('btnTor')?.addEventListener('click', () => {
      if (window.chrome && window.chrome.webview) {
        const dest = (failedUrl && failedUrl !== 'about:blank' && failedUrl !== 'adenix://error') ? failedUrl : 'adenix://newtab';
        window.chrome.webview.postMessage(JSON.stringify({action: 'openGeoBypass', nonce: errNonce, url: dest, country: 'auto', auto: '0'}));
      }
    });
  </script>
</body>
</html>)raw";

    isShowingErrorPage_ = true;
    webview_->NavigateToString(html.str().c_str());
  }

  std::wstring GetEffectiveUserAgent() const {
    if (!userAgentOverride_.empty()) {
      return userAgentOverride_;
    }
    if (webview_) {
      ComPtr<ICoreWebView2Settings> settings;
      if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
        ComPtr<ICoreWebView2Settings2> settings2;
        if (SUCCEEDED(settings.As(&settings2)) && settings2) {
          PWSTR ua = nullptr;
          if (SUCCEEDED(settings2->get_UserAgent(&ua)) && ua) {
            std::wstring res(ua);
            CoTaskMemFree(ua);
            if (!res.empty()) {
              return res;
            }
          }
        }
      }
    }
    return L"";
  }

  static std::wstring FormatCookieListHeader(ICoreWebView2CookieList *list) {
    if (!list)
      return L"";
    UINT count = 0;
    if (FAILED(list->get_Count(&count)) || count == 0)
      return L"";
    std::wstring header;
    for (UINT i = 0; i < count; ++i) {
      ComPtr<ICoreWebView2Cookie> cookie;
      if (FAILED(list->GetValueAtIndex(i, &cookie)) || !cookie)
        continue;
      PWSTR cName = nullptr;
      PWSTR cVal = nullptr;
      std::wstring name, val;
      if (SUCCEEDED(cookie->get_Name(&cName)) && cName) {
        name = cName;
        CoTaskMemFree(cName);
      }
      if (SUCCEEDED(cookie->get_Value(&cVal)) && cVal) {
        val = cVal;
        CoTaskMemFree(cVal);
      }
      if (!name.empty()) {
        if (!header.empty())
          header += L"; ";
        header += name + L"=" + val;
      }
    }
    return header;
  }

  static void SyncDownloadOperationState(
      uint64_t dlId, ICoreWebView2DownloadOperation *opSender,
      const std::shared_ptr<std::atomic<bool>> &finalized,
      const std::shared_ptr<std::atomic<bool>> &resumableInterrupted,
      const std::shared_ptr<std::atomic<int>> &activeCountPtr,
      const std::shared_ptr<std::atomic<bool>> &alive,
      std::atomic<bool> *isDownloadInProgressPtr,
      const std::function<void(uint64_t, bool, bool)> &updateCb,
      bool fromBytesEvent, bool fromPoll) {
    if (!opSender || !finalized)
      return;
    COREWEBVIEW2_DOWNLOAD_STATE state = COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS;
    if (FAILED(opSender->get_State(&state)))
      return;

    int64_t rec = 0, tot = 0;
    opSender->get_BytesReceived(&rec);
    opSender->get_TotalBytesToReceive(&tot);

    auto finalizeCompleted = [&]() {
      if (resumableInterrupted) resumableInterrupted->store(false);
      if (finalized->exchange(true))
        return;
      if (activeCountPtr) activeCountPtr->fetch_sub(1);
      PWSTR finPath = nullptr;
      if (SUCCEEDED(opSender->get_ResultFilePath(&finPath)) && finPath) {
        DownloadManager::Instance().SetTargetPath(
            dlId, std::filesystem::path(finPath));
        CoTaskMemFree(finPath);
      }
      if (rec > 0 || tot > 0) {
        DownloadManager::Instance().UpdateProgress(dlId, rec, tot);
      }
      DownloadManager::Instance().MarkCompleted(dlId);
      if (alive && alive->load() && isDownloadInProgressPtr) {
        *isDownloadInProgressPtr =
            (DownloadManager::Instance().GetActiveCount() > 0);
      }
      if (updateCb) {
        updateCb(dlId, false, true);
      }
    };

    if (state == COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS) {
      if (finalized->load()) {
        if (!(resumableInterrupted && resumableInterrupted->load())) {
          return;
        }
        // WebView2 download resumed from Interrupted/Failed back to InProgress
        resumableInterrupted->store(false);
        if (finalized->exchange(false) && activeCountPtr) {
          activeCountPtr->fetch_add(1);
        }
        DownloadManager::Instance().MarkResumed(dlId);
      }
      if (rec > 0 || tot > 0) {
        DownloadManager::Instance().UpdateProgress(dlId, rec, tot);
      }
      if (!fromBytesEvent && !fromPoll) {
        DownloadManager::Instance().MarkResumed(dlId);
      }
      if (alive && alive->load() && isDownloadInProgressPtr) {
        *isDownloadInProgressPtr = true;
      }
      if (!fromPoll && updateCb) {
        updateCb(dlId, false, false);
      }
    } else if (state == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
      finalizeCompleted();
    } else if (state == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED) {
      COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason =
          COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NONE;
      opSender->get_InterruptReason(&reason);
      BOOL canRes = FALSE;
      opSender->get_CanResume(&canRes);
      if (reason == COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_PAUSED) {
        if (finalized->load())
          return;
        auto cur = DownloadManager::Instance().GetDownload(dlId);
        bool wasPaused = (cur && cur->state == DownloadState::Paused);
        DownloadManager::Instance().MarkPaused(dlId, canRes == TRUE);
        if (alive && alive->load() && isDownloadInProgressPtr) {
          *isDownloadInProgressPtr =
              (DownloadManager::Instance().GetActiveCount() > 0);
        }
        if ((!fromPoll || !wasPaused) && updateCb) {
          updateCb(dlId, false, false);
        }
      } else if (!finalized->exchange(true)) {
        if (activeCountPtr) activeCountPtr->fetch_sub(1);
        if (reason == COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_CANCELED) {
          if (resumableInterrupted) resumableInterrupted->store(false);
          DownloadManager::Instance().CancelDownload(dlId);
        } else {
          if (resumableInterrupted) resumableInterrupted->store(canRes == TRUE);
          DownloadManager::Instance().MarkFailed(dlId, canRes == TRUE);
        }
        if (alive && alive->load() && isDownloadInProgressPtr) {
          *isDownloadInProgressPtr =
              (DownloadManager::Instance().GetActiveCount() > 0);
        }
        if (updateCb) {
          updateCb(dlId, false, false);
        }
      }
    }
  }

  void AttachNativeDownloadTracking(ICoreWebView2DownloadStartingEventArgs *args,
                                    ICoreWebView2DownloadOperation *op,
                                    const std::wstring &dUrl,
                                    const std::wstring &sFilename,
                                    const std::wstring &mimeTypeW = L"") {
    if (!args || !op)
      return;

    std::string mimeUtf8;
    if (!mimeTypeW.empty()) {
      int n = WideCharToMultiByte(CP_UTF8, 0, mimeTypeW.data(), static_cast<int>(mimeTypeW.size()),
                                  nullptr, 0, nullptr, nullptr);
      if (n > 0) {
        mimeUtf8.resize(static_cast<size_t>(n));
        WideCharToMultiByte(CP_UTF8, 0, mimeTypeW.data(), static_cast<int>(mimeTypeW.size()),
                            mimeUtf8.data(), n, nullptr, nullptr);
      }
    }

    int64_t totalBytes = 0;
    op->get_TotalBytesToReceive(&totalBytes);
    uint64_t dlId =
        DownloadManager::Instance().CreateDownload(dUrl, sFilename, totalBytes, mimeUtf8);

    std::filesystem::path targetBaseDir;
    if (DownloadManager::Instance().IsSortByCategoryEnabled()) {
      targetBaseDir = DownloadManager::Instance().ResolveTargetDirForDownload(sFilename, mimeUtf8);
    } else if (!customDownloadFolder_.empty()) {
      targetBaseDir = std::filesystem::path(customDownloadFolder_);
    }

    PWSTR currentResPath = nullptr;
    std::wstring existingPathStr;
    if (SUCCEEDED(args->get_ResultFilePath(&currentResPath)) &&
        currentResPath) {
      existingPathStr = currentResPath;
      CoTaskMemFree(currentResPath);
    }
    std::filesystem::path existingParent =
        existingPathStr.empty()
            ? std::filesystem::path{}
            : std::filesystem::path(existingPathStr).parent_path();

    // Respect explicit user-chosen folders from "Save image as..." / "Save as..." (e.g. Desktop).
    // Only apply automatic category sorting or customDownloadFolder_ when WebView2 proposes a default Downloads dir.
    bool isDefaultDownloadParent = existingParent.empty();
    if (!isDefaultDownloadParent) {
      auto eqDir = [](const std::filesystem::path &a, const std::filesystem::path &b) {
        if (a.empty() || b.empty()) return false;
        std::error_code ec;
        if (std::filesystem::equivalent(a, b, ec) && !ec) return true;
        std::wstring wa = a.lexically_normal().wstring();
        std::wstring wb = b.lexically_normal().wstring();
        while (wa.size() > 1 && (wa.back() == L'\\' || wa.back() == L'/')) wa.pop_back();
        while (wb.size() > 1 && (wb.back() == L'\\' || wb.back() == L'/')) wb.pop_back();
        return _wcsicmp(wa.c_str(), wb.c_str()) == 0;
      };
      PWSTR osDlPtr = nullptr;
      std::filesystem::path osDlDir;
      if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &osDlPtr)) && osDlPtr) {
        osDlDir = osDlPtr;
        CoTaskMemFree(osDlPtr);
      }
      if (eqDir(existingParent, osDlDir) ||
          eqDir(existingParent, customDownloadFolder_) ||
          eqDir(existingParent, DownloadManager::Instance().GetDefaultDownloadDir())) {
        isDefaultDownloadParent = true;
      }
    }

    if (isDefaultDownloadParent && !targetBaseDir.empty() && !sFilename.empty()) {
      std::error_code ecEq;
      if (existingParent.empty() ||
          !std::filesystem::equivalent(existingParent, targetBaseDir, ecEq) ||
          ecEq) {
        std::filesystem::path customTarget =
            DownloadManager::SanitizeAndDeduplicate(targetBaseDir, sFilename);
        args->put_ResultFilePath(customTarget.wstring().c_str());
        DownloadManager::Instance().SetTargetPath(dlId, customTarget);
      } else {
        DownloadManager::Instance().SetTargetPath(
            dlId, std::filesystem::path(existingPathStr));
      }
    } else if (!existingPathStr.empty()) {
      DownloadManager::Instance().SetTargetPath(
          dlId, std::filesystem::path(existingPathStr));
    }

    ComPtr<ICoreWebView2DownloadOperation> opCtrl(op);
    auto alive = alive_;
    auto finalized = std::make_shared<std::atomic<bool>>(false);
    auto resumableInterrupted = std::make_shared<std::atomic<bool>>(false);
    auto activeCountPtr = activeNativeDownloadCount_;
    if (activeCountPtr) activeCountPtr->fetch_add(1);
    if (isSuspended_) {
      Resume();
    } else {
      SetLowMemoryTarget(false);
    }
    auto updateCb = onDownloadUpdated_;
    auto *progFlagPtr = &isDownloadInProgress_;

    EventRegistrationToken tokenBytes{};
    EventRegistrationToken tokenState{};
    auto tokBytesPtr = std::make_shared<EventRegistrationToken>(tokenBytes);
    auto tokStatePtr = std::make_shared<EventRegistrationToken>(tokenState);
    // Do NOT capture ComPtr<ICoreWebView2DownloadOperation> inside event handlers (breaks COM cycle);
    // use raw opSender when detaching inside handlers and register a Close()-time cleanup on `this`.
    auto detachDownloadTokens = [tokBytesPtr, tokStatePtr, finalized,
                                 resumableInterrupted](ICoreWebView2DownloadOperation *targetOp,
                                                       bool forceDetach = false) {
      if ((forceDetach ||
           (finalized && finalized->load() &&
            !(resumableInterrupted && resumableInterrupted->load()))) &&
          targetOp) {
        if (tokBytesPtr && tokBytesPtr->value) {
          targetOp->remove_BytesReceivedChanged(*tokBytesPtr);
          tokBytesPtr->value = 0;
        }
        if (tokStatePtr && tokStatePtr->value) {
          targetOp->remove_StateChanged(*tokStatePtr);
          tokStatePtr->value = 0;
        }
      }
    };

    DownloadManager::Instance().SetOperationControls(
        dlId,
        [alive, progFlagPtr, updateCb, dlId, opCtrl]() {
          if (opCtrl && SUCCEEDED(opCtrl->Pause())) {
            BOOL canRes = FALSE;
            opCtrl->get_CanResume(&canRes);
            DownloadManager::Instance().MarkPaused(dlId, canRes == TRUE);
            if (alive && alive->load()) {
              *progFlagPtr =
                  (DownloadManager::Instance().GetActiveCount() > 0);
            }
            if (updateCb)
              updateCb(dlId, false, false);
          }
        },
        [alive, progFlagPtr, updateCb, finalized, resumableInterrupted, activeCountPtr, dlId, opCtrl]() {
          if (opCtrl && SUCCEEDED(opCtrl->Resume())) {
            if (resumableInterrupted) resumableInterrupted->store(false);
            if (finalized->exchange(false) && activeCountPtr) {
              activeCountPtr->fetch_add(1);
            }
            DownloadManager::Instance().MarkResumed(dlId);
            if (alive && alive->load()) {
              *progFlagPtr = true;
            }
            if (updateCb)
              updateCb(dlId, false, false);
          }
        },
        [alive, progFlagPtr, updateCb, finalized, resumableInterrupted, activeCountPtr, detachDownloadTokens, dlId, opCtrl]() {
          bool wasResumableFailed = resumableInterrupted && resumableInterrupted->exchange(false);
          if (opCtrl)
            opCtrl->Cancel();
          bool firstFinalize = !finalized->exchange(true);
          if (firstFinalize && activeCountPtr) {
            activeCountPtr->fetch_sub(1);
          }
          if (firstFinalize || wasResumableFailed) {
            if (DownloadManager::Instance().CancelDownload(dlId)) {
              if (alive && alive->load()) {
                *progFlagPtr =
                    (DownloadManager::Instance().GetActiveCount() > 0);
              }
              if (updateCb)
                updateCb(dlId, false, false);
            }
          }
          detachDownloadTokens(opCtrl.Get(), true);
        },
        [alive, progFlagPtr, updateCb, finalized, resumableInterrupted, activeCountPtr, detachDownloadTokens, dlId, opCtrl]() {
          if (opCtrl) {
            SyncDownloadOperationState(dlId, opCtrl.Get(), finalized, resumableInterrupted, activeCountPtr, alive,
                                       progFlagPtr, updateCb, true, true);
            detachDownloadTokens(opCtrl.Get());
          }
        });
    downloadCleanupCallbacks_.push_back(
        [opCtrl, detachDownloadTokens]() {
          detachDownloadTokens(opCtrl.Get(), true);
        });
    op->add_BytesReceivedChanged(
        Callback<ICoreWebView2BytesReceivedChangedEventHandler>(
            [alive, progFlagPtr, updateCb, finalized, resumableInterrupted, activeCountPtr, detachDownloadTokens,
             dlId](ICoreWebView2DownloadOperation *opSender,
                   IUnknown *) -> HRESULT {
              SyncDownloadOperationState(dlId, opSender, finalized, resumableInterrupted, activeCountPtr, alive,
                                         progFlagPtr, updateCb, true, false);
              detachDownloadTokens(opSender);
              return S_OK;
            })
            .Get(),
        tokBytesPtr.get());

    op->add_StateChanged(
        Callback<ICoreWebView2StateChangedEventHandler>(
            [alive, progFlagPtr, updateCb, finalized, resumableInterrupted, activeCountPtr, detachDownloadTokens,
             dlId](ICoreWebView2DownloadOperation *opSender,
                   IUnknown *) -> HRESULT {
              SyncDownloadOperationState(dlId, opSender, finalized, resumableInterrupted, activeCountPtr, alive,
                                         progFlagPtr, updateCb, false, false);
              detachDownloadTokens(opSender);
              return S_OK;
            })
            .Get(),
        tokStatePtr.get());

    // Prevent Edge's crash-prone DirectComposition native download flyout on AMD graphics
    args->put_Handled(TRUE);
    if (auto lCb = onLoadingChanged_) {
      lCb(false);
    }

    if (updateCb) {
      updateCb(dlId, true, false);
    }

    // Reconcile immediately if operation already completed synchronously
    COREWEBVIEW2_DOWNLOAD_STATE initState =
        COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS;
    if (SUCCEEDED(op->get_State(&initState)) &&
        initState != COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS) {
      SyncDownloadOperationState(dlId, op, finalized, resumableInterrupted, activeCountPtr, alive, progFlagPtr,
                                 updateCb, false, false);
      detachDownloadTokens(op);
    }
  }

  void StartDirectHttpDownload(ICoreWebView2DownloadStartingEventArgs *args,
                               ICoreWebView2DownloadOperation *op,
                               const std::wstring &dUrl,
                               const std::wstring &sFilename,
                               const std::wstring &referrer,
                               const std::wstring &cookieHeader,
                               const std::wstring &userAgent,
                               const std::wstring &mimeTypeW) {
    if (!op) {
      return;
    }

    int64_t totalBytes = 0;
    op->get_TotalBytesToReceive(&totalBytes);
    if (totalBytes < 0) {
      totalBytes = 0;
    }

    std::string mimeUtf8;
    if (!mimeTypeW.empty()) {
      int n = WideCharToMultiByte(CP_UTF8, 0, mimeTypeW.data(), static_cast<int>(mimeTypeW.size()),
                                  nullptr, 0, nullptr, nullptr);
      if (n > 0) {
        mimeUtf8.resize(static_cast<size_t>(n));
        WideCharToMultiByte(CP_UTF8, 0, mimeTypeW.data(), static_cast<int>(mimeTypeW.size()),
                            mimeUtf8.data(), n, nullptr, nullptr);
      }
    }

    uint64_t dlId = DownloadManager::Instance().CreateDownload(
        dUrl, sFilename, totalBytes, mimeUtf8);

    std::filesystem::path targetDir = DownloadManager::Instance().IsSortByCategoryEnabled()
        ? DownloadManager::Instance().ResolveTargetDirForDownload(sFilename, mimeUtf8)
        : (!customDownloadFolder_.empty()
            ? std::filesystem::path(customDownloadFolder_)
            : DownloadManager::Instance().GetDefaultDownloadDir());

    if (targetDir.empty() && args) {
      PWSTR resPath = nullptr;
      if (SUCCEEDED(args->get_ResultFilePath(&resPath)) && resPath) {
        targetDir = std::filesystem::path(resPath).parent_path();
        CoTaskMemFree(resPath);
      }
    }

    std::filesystem::path targetPath;
    if (!targetDir.empty()) {
      targetPath = DownloadManager::SanitizeAndDeduplicate(
          targetDir, sFilename.empty() ? L"download.bin" : sFilename);
      // Avoid filename collisions with concurrently active transfers in targetDir
      auto existing = DownloadManager::Instance().GetAllDownloads();
      for (int attempt = 0; attempt < 200; ++attempt) {
        bool clash = false;
        std::wstring candLower = ToLowerAscii(targetPath.wstring());
        for (const auto &it : existing) {
          if (it && it->id != dlId &&
              (it->state == DownloadState::InProgress || it->state == DownloadState::Paused) &&
              ToLowerAscii(it->targetPath.wstring()) == candLower) {
            clash = true;
            break;
          }
        }
        if (!clash) break;
        std::wstring stem = targetPath.stem().wstring();
        std::wstring ext = targetPath.extension().wstring();
        targetPath = targetDir / (stem + L" (" + std::to_wstring(attempt + 1) + L")" + ext);
      }
      if (!DownloadManager::IsSafePath(targetPath, targetDir)) {
        targetPath = DownloadManager::SanitizeAndDeduplicate(targetDir, L"download.bin");
      }
    } else {
      auto item = DownloadManager::Instance().GetDownload(dlId);
      targetPath = item ? item->targetPath : std::filesystem::path(L"download.bin");
    }

    DownloadManager::Instance().SetTargetPath(dlId, targetPath);

    auto state = std::make_shared<DirectHttpDownloadState>();
    state->dlId = dlId;
    state->url = dUrl;
    state->initialOrigin = ExtractSchemeAndOrigin(dUrl);
    state->referrer = referrer;
    state->cookieHeader = cookieHeader;
    state->userAgent = userAgent;
    state->targetPath = targetPath;
    state->partPath = std::filesystem::path(targetPath.wstring() + L".adenixpart");
    state->allowedBaseDir = targetDir;
    state->totalBytes.store(totalBytes);
    state->engineAlive = engineAlive_;

    auto alive = alive_;
    auto activeCountPtr = activeNativeDownloadCount_;
    if (activeCountPtr) activeCountPtr->fetch_add(1);
    if (isSuspended_) {
      Resume();
    } else {
      SetLowMemoryTarget(false);
    }
    auto updateCb = onDownloadUpdated_;
    auto *progFlagPtr = &isDownloadInProgress_;
    *progFlagPtr = true;

    auto lastRec = std::make_shared<int64_t>(-1);
    auto lastTot = std::make_shared<int64_t>(-1);
    auto lastRanges = std::make_shared<bool>(false);

    DownloadManager::Instance().SetOperationControls(
        dlId,
        [alive, progFlagPtr, updateCb, activeCountPtr, state, dlId]() {
          if (state->finished.load() || state->paused.load()) {
            return;
          }
          state->pauseRequested.store(true);
          state->paused.store(true);
          state->runGen.fetch_add(1);
          bool canRes = state->acceptsRanges.load();
          DownloadManager::Instance().MarkPaused(dlId, canRes);
          if (alive && alive->load()) {
            *progFlagPtr = (DownloadManager::Instance().GetActiveCount() > 0);
          }
          if (updateCb) updateCb(dlId, false, false);
        },
        [alive, progFlagPtr, updateCb, activeCountPtr, state, dlId, lastRec]() {
          if (state->succeeded.load() || state->cancelRequested.load() ||
              state->cancelled.load()) {
            return;
          }
          state->pauseRequested.store(false);
          state->paused.store(false);
          state->finished.store(false);
          state->reportedFinal.store(false);
          state->cancelled.store(false);
          *lastRec = -1;
          if (state->activeCountDecremented.exchange(false) && activeCountPtr) {
            activeCountPtr->fetch_add(1);
          }
          uint64_t nextGen = state->runGen.fetch_add(1) + 1;
          DownloadManager::Instance().MarkResumed(dlId);
          if (alive && alive->load()) {
            *progFlagPtr = true;
          }
          if (updateCb) updateCb(dlId, false, false);
          std::thread([state, nextGen]() {
            try {
              RunDirectHttpDownloadWorker(state, nextGen, true);
            } catch (const std::exception &ex) {
              std::string w = ex.what() ? ex.what() : "";
              AppLogger::LogError(L"DownloadWorker", L"Resume thread exception: " + std::wstring(w.begin(), w.end()));
            } catch (...) {
              AppLogger::LogError(L"DownloadWorker", L"Unknown exception in resume thread");
            }
          }).detach();
        },
        [alive, progFlagPtr, updateCb, activeCountPtr, state, dlId]() {
          if (state->succeeded.load()) {
            return;
          }
          state->cancelRequested.store(true);
          state->pauseRequested.store(false);
          state->paused.store(false);
          state->runGen.fetch_add(1);
          state->cancelled.store(true);
          state->finished.store(true);
          state->reportedFinal.store(true);
          if (!state->activeCountDecremented.exchange(true) && activeCountPtr) {
            activeCountPtr->fetch_sub(1);
          }
          if (DownloadManager::Instance().CancelDownload(dlId)) {
            if (alive && alive->load()) {
              *progFlagPtr = (DownloadManager::Instance().GetActiveCount() > 0);
            }
            if (updateCb) updateCb(dlId, false, false);
          }
          std::error_code ec;
          std::filesystem::remove(state->partPath, ec);
        },
        [alive, progFlagPtr, updateCb, activeCountPtr, state, dlId,
         lastRec, lastTot, lastRanges]() {
          if (state->reportedFinal.load()) {
            return;
          }
          bool ranges = state->acceptsRanges.load();
          if (ranges != *lastRanges) {
            *lastRanges = ranges;
            DownloadManager::Instance().SetActiveSegments(dlId, 1, ranges);
          }
          int64_t rec = state->receivedBytes.load();
          int64_t tot = state->totalBytes.load();
          if (rec != *lastRec || tot != *lastTot) {
            *lastRec = rec;
            *lastTot = tot;
            DownloadManager::Instance().UpdateProgress(dlId, rec, tot);
            if (!state->finished.load() && !state->paused.load() && updateCb) {
              updateCb(dlId, false, false);
            }
          }
          if (state->finished.load() && !state->reportedFinal.exchange(true)) {
            if (!state->activeCountDecremented.exchange(true) && activeCountPtr) {
              activeCountPtr->fetch_sub(1);
            }
            if (state->succeeded.load()) {
              std::filesystem::path resolvedFinal;
              {
                std::lock_guard<std::mutex> pLock(state->pathMutex);
                resolvedFinal = state->targetPath;
              }
              DownloadManager::Instance().SetTargetPath(dlId, resolvedFinal);
              DownloadManager::Instance().UpdateProgress(
                  dlId, rec, (tot > 0 ? tot : rec));
              DownloadManager::Instance().MarkCompleted(dlId);
              if (alive && alive->load()) {
                *progFlagPtr = (DownloadManager::Instance().GetActiveCount() > 0);
              }
              if (updateCb) updateCb(dlId, false, true);
            } else if (state->cancelled.load()) {
              DownloadManager::Instance().CancelDownload(dlId);
              if (alive && alive->load()) {
                *progFlagPtr = (DownloadManager::Instance().GetActiveCount() > 0);
              }
              if (updateCb) updateCb(dlId, false, false);
            } else {
              bool canResumeFailed = state->acceptsRanges.load() &&
                                     (state->receivedBytes.load() > 0) &&
                                     !state->partPath.empty();
              DownloadManager::Instance().MarkFailed(dlId, canResumeFailed);
              if (alive && alive->load()) {
                *progFlagPtr = (DownloadManager::Instance().GetActiveCount() > 0);
              }
              if (updateCb) updateCb(dlId, false, false);
            }
          }
        });

    if (updateCb) {
      updateCb(dlId, true, false);
    }

    uint64_t initGen = state->runGen.load();
    std::thread([state, initGen]() {
      try {
        RunDirectHttpDownloadWorker(state, initGen, false);
      } catch (const std::exception &ex) {
        std::string w = ex.what() ? ex.what() : "";
        AppLogger::LogError(L"DownloadWorker", L"Download thread exception: " + std::wstring(w.begin(), w.end()));
      } catch (...) {
        AppLogger::LogError(L"DownloadWorker", L"Unknown exception in download thread");
      }
    }).detach();
  }

  std::shared_ptr<std::atomic<bool>> alive_ =
      std::make_shared<std::atomic<bool>>(true);
  std::shared_ptr<std::atomic<bool>> engineAlive_ =
      std::make_shared<std::atomic<bool>>(true);
  bool isProxyMode_ = false;
  ComPtr<ICoreWebView2Environment> env_;
  ComPtr<ICoreWebView2Controller> controller_;
  ComPtr<ICoreWebView2> webview_;

  std::wstring currentUrl_;
  std::wstring pendingNavUrl_;
  std::wstring currentTitle_;
  std::wstring userAgentOverride_;
  bool isEmulatingDevice_ = false;
  int emulatedWidth_ = 0;
  int emulatedHeight_ = 0;
  double emulatedDpr_ = 1.0;
  bool emulatedMobile_ = false;
  bool emulatedTouch_ = false;
  int emulatedAngle_ = 0;
  bool isSuspended_ = false;
  bool isVisible_ = false;
  RECT lastBounds_{0, 0, 0, 0};
  uint64_t suspendGen_ = 0;
  bool isDarkTheme_ = true;
  bool isPlayingAudio_ = false;
  bool isMuted_ = false;
  bool shieldsEnabled_ = true;
  bool isNexaDownEnabled_ =
      (adenix::DatabaseManager::Instance().IsOpen()
           ? (adenix::DatabaseManager::Instance().GetSetting("nexadown_enabled",
                                                             "true") != "false")
           : true);
  std::wstring nexaInitScriptId_;
  bool isWaBlurEnabled_ =
      (adenix::DatabaseManager::Instance().IsOpen()
           ? (adenix::DatabaseManager::Instance().GetSetting("wa_blur_enabled",
                                                             "false") == "true")
           : false);
  bool waBlurPopupTrusted_ = false;
  std::wstring waBlurExpectedExtensionId_;
  std::wstring waBlurInitScriptId_;
  int connectionResetRetryCount_ = 0;
  int crashCount_ = 0;
  std::chrono::steady_clock::time_point lastCrashTime_{};
  UINT64 latestNavigationId_ = 0;
  std::wstring customDownloadFolder_;
  std::atomic<bool> isDownloadInProgress_{false};
  std::shared_ptr<std::atomic<int>> activeNativeDownloadCount_ =
      std::make_shared<std::atomic<int>>(0);
  std::chrono::steady_clock::time_point lastDownloadTime_{};
  std::wstring lastDownloadUrl_;
  std::wstring lastCertErrorUrl_;
  std::wstring lastCertErrorPin_;
  COREWEBVIEW2_WEB_ERROR_STATUS lastCertErrorStatus_ =
      COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID;
  void InjectVideoWatchTracker(const std::wstring &pageUrl) {
    if (!webview_ || isPrivateOrProxyContext_ || isShowingErrorPage_ || isPdfDocument_)
      return;
    if (!DatabaseManager::Instance().IsOpen() ||
        DatabaseManager::Instance().GetSetting("video_watch_history", "true") == "false")
      return;
    std::wstring low = ToLowerAscii(pageUrl);
    if (low.rfind(L"https://", 0) != 0 && low.rfind(L"http://", 0) != 0)
      return;
    if (low.find(L".onion") != std::wstring::npos)
      return;
    if (watchNonce_.empty()) {
      watchNonce_ = GenerateHexNonceW();
    }
    std::wstring wKey = DatabaseManager::BuildVideoWatchKey(pageUrl);
    double resumeSec = 0.0;
    if (!wKey.empty()) {
      DatabaseManager::VideoWatchItem saved;
      if (DatabaseManager::Instance().GetVideoWatchProgress(wKey, &saved)) {
        if (saved.positionSec >= 5.0 &&
            (saved.durationSec <= 0.0 || saved.positionSec < saved.durationSec - 10.0)) {
          resumeSec = saved.positionSec;
        }
      }
    }
    bool isIndo = (DatabaseManager::Instance().GetSetting("language", "id-ID") == "id-ID");
    std::wostringstream js;
    js << std::fixed << std::setprecision(1);
    js << LR"raw((function(){
  if (window.top !== window) return;
  const NONCE = ")raw" << EscapeJs(watchNonce_) << LR"raw(";
  const INIT_RESUME = )raw" << resumeSec << LR"raw(;
  const IS_INDO = )raw" << (isIndo ? L"true" : L"false") << LR"raw(;
  function fmtTime(s){
    s = Math.max(0, Math.floor(s || 0));
    const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
    const p = (n) => (n < 10 ? '0' + n : '' + n);
    return h > 0 ? (h + ':' + p(m) + ':' + p(sec)) : (m + ':' + p(sec));
  }
  function hasExplicitTime(){
    try {
      const u = new URL(location.href);
      return u.searchParams.has('t') || u.searchParams.has('start') || /[#&]t=\d+/.test(u.hash || '');
    } catch(_){ return false; }
  }
  function pickVideo(){
    const vs = document.querySelectorAll('video');
    let best = null, bestArea = 0;
    for (let i = 0; i < vs.length; ++i){
      const v = vs[i];
      if (!v) continue;
      const d = v.duration;
      if (isFinite(d) && d > 0 && d < 20) continue;
      const r = v.getBoundingClientRect();
      const area = Math.max(0, r.width) * Math.max(0, r.height);
      if (area >= bestArea || !best){ bestArea = area; best = v; }
    }
    return best;
  }
  function showToast(sec, videoEl, frameWin){
    if (document.getElementById('__adenix_watch_toast__')) return;
    const el = document.createElement('div');
    el.id = '__adenix_watch_toast__';
    el.style.cssText = 'position:fixed;left:18px;bottom:22px;z-index:2147483640;background:rgba(15,23,42,0.92);color:#f8fafc;border:1px solid rgba(124,165,240,0.45);border-radius:999px;padding:8px 14px;font:600 12px/1.2 Segoe UI,system-ui,sans-serif;display:flex;align-items:center;gap:10px;box-shadow:0 8px 24px rgba(0,0,0,0.35);backdrop-filter:blur(8px);';
    const txt = document.createElement('span');
    txt.textContent = (IS_INDO ? '\u25B6 Melanjutkan dari ' : '\u25B6 Resumed at ') + fmtTime(sec);
    const btn = document.createElement('button');
    btn.textContent = IS_INDO ? '\u21BA Ulang 0:00' : '\u21BA Start over';
    btn.style.cssText = 'background:rgba(124,165,240,0.22);color:#93c5fd;border:1px solid rgba(124,165,240,0.4);border-radius:999px;padding:3px 9px;font:600 11px Segoe UI,system-ui,sans-serif;cursor:pointer;';
    btn.onclick = function(){
      try {
        if (videoEl) { videoEl.currentTime = 0; }
        else if (frameWin && frameWin.postMessage) { frameWin.postMessage({ __adenixWatchCmd: 'seek', sec: 0 }, '*'); }
        el.remove();
      } catch(_){}
    };
    el.appendChild(txt); el.appendChild(btn);
    (document.body || document.documentElement).appendChild(el);
    setTimeout(function(){ try { el.remove(); } catch(_){} }, 6500);
  }
  function sendRawProgress(pos, dur){
    try {
      if (!window.chrome || !window.chrome.webview) return;
      pos = Number(pos || 0);
      dur = isFinite(dur) ? Number(dur || 0) : 0;
      if (!isFinite(pos) || pos < 5) return;
      if (dur > 0 && dur < 20) return;
      const cleanTitle = (document.title || '').replace(/^\(\d+\)\s*/, '').replace(/\s*-\s*YouTube\s*$/i, '').trim();
      window.chrome.webview.postMessage(JSON.stringify({
        action: 'saveVideoWatchProgress',
        nonce: NONCE,
        url: location.href,
        title: cleanTitle || location.href,
        pos: Math.round(pos * 10) / 10,
        dur: Math.round(dur * 10) / 10
      }));
    } catch(_){}
  }
  function sendProgress(v){
    if (!v) return;
    sendRawProgress(v.currentTime, v.duration);
  }
  function bindVideo(v, resumeTarget){
    if (!v) return;
    if (v.__adenixWatchUrl !== location.href){
      v.__adenixWatchUrl = location.href;
      v.__adenixWatchLastSent = 0;
      v.__adenixResumed = false;
    }
    if (!v.__adenixWatchEvents){
      v.__adenixWatchEvents = true;
      v.addEventListener('timeupdate', function(){
        const now = Date.now();
        if (now - (v.__adenixWatchLastSent || 0) >= 8000){
          v.__adenixWatchLastSent = now;
          sendProgress(v);
        }
      }, { passive: true });
      v.addEventListener('pause', function(){ sendProgress(v); }, { passive: true });
      v.addEventListener('ended', function(){ sendProgress(v); }, { passive: true });
    }
    if (resumeTarget >= 5 && !v.__adenixResumed && !hasExplicitTime()){
      const trySeek = function(){
        if (v.__adenixResumed) return;
        const d = v.duration;
        if (isFinite(d) && d > 0 && (d < 20 || resumeTarget >= d - 10)) { v.__adenixResumed = true; return; }
        if (v.readyState >= 1){
          try {
            v.currentTime = resumeTarget;
            v.__adenixResumed = true;
            showToast(resumeTarget, v);
          } catch(_){}
        }
      };
      if (v.readyState >= 1) trySeek();
      else v.addEventListener('loadedmetadata', trySeek, { once: true });
    }
  }
  window.__adenixWatchResumeSec = INIT_RESUME;
  window.__adenixWatchFrameResumed = false;
  window.__adenixWatchLastFrameSent = window.__adenixWatchLastFrameSent || 0;
  if (!window.__adenixWatchGlobalBound){
    window.__adenixWatchGlobalBound = true;
    const flush = function(){ const v = pickVideo(); if (v) sendProgress(v); };
    window.addEventListener('pagehide', flush, { passive: true });
    window.addEventListener('beforeunload', flush, { passive: true });
    document.addEventListener('visibilitychange', function(){ if (document.hidden) flush(); }, { passive: true });
    window.addEventListener('yt-navigate-finish', function(){
      setTimeout(function(){ const v = pickVideo(); if (v) bindVideo(v, 0); }, 900);
    }, { passive: true });
    // Receive relayed progress/ready signals from cross-origin video iframes (e.g. embedded players)
    window.addEventListener('message', function(ev){
      try {
        if (!ev || ev.source === window || !ev.data || ev.data.__adenixWatchFrame !== true) return;
        const d = ev.data;
        if (d.type === 'ready'){
          const target = Number(window.__adenixWatchResumeSec || 0);
          if (target >= 5 && !window.__adenixWatchFrameResumed && !hasExplicitTime() && ev.source && ev.source.postMessage){
            window.__adenixWatchFrameResumed = true;
            ev.source.postMessage({ __adenixWatchCmd: 'seek', sec: target }, '*');
            showToast(target, null, ev.source);
          }
        } else if (d.type === 'progress'){
          const pos = Number(d.pos);
          const dur = isFinite(Number(d.dur)) ? Number(d.dur) : 0;
          if (!isFinite(pos) || pos < 5) return;
          if (dur > 0 && dur < 20) return;
          const now = Date.now();
          if (!d.force && (now - (window.__adenixWatchLastFrameSent || 0)) < 4500) return;
          window.__adenixWatchLastFrameSent = now;
          sendRawProgress(pos, dur);
        }
      } catch(_){}
    }, false);
  }
  let tries = 0;
  function attempt(){
    const v = pickVideo();
    if (v){ bindVideo(v, INIT_RESUME); return; }
    if (++tries < 15) setTimeout(attempt, 1000);
  }
  attempt();
})();)raw";
    ExecuteScript(js.str(), nullptr);
  }

  std::wstring errorPageNonce_;
  std::wstring watchNonce_;
  std::chrono::steady_clock::time_point lastBgTabOpenTime_{};
  bool httpsOnlyEnabled_ = false;
  std::wstring allowedHttpDowngradeHost_;
  std::wstring lastHttpsUpgradeHost_;
  int httpsUpgradeAttemptCount_ = 0;
  bool lastWebMessageTrusted_ = false;
  bool isPrivateOrProxyContext_ = false;
  bool isPopupWindow_ = false;
  bool hasCommittedDocument_ = false;
  bool isShowingErrorPage_ = false;
  bool isPdfDocument_ = false;
  bool cdpCertIgnoreActive_ = false;
  bool deleteProfileOnClose_ = false;

  std::vector<std::pair<ComPtr<ICoreWebView2Frame3>, EventRegistrationToken>>
      framePermissionTokens_;
  std::vector<std::pair<ComPtr<ICoreWebView2Frame>, EventRegistrationToken>>
      frameDestroyedTokens_;
  std::vector<std::function<void()>> downloadCleanupCallbacks_;

  EventRegistrationToken tokenSourceChanged_{};
  EventRegistrationToken tokenNavigationStarting_{};
  EventRegistrationToken tokenNavigationCompleted_{};
  EventRegistrationToken tokenTitleChanged_{};
  EventRegistrationToken tokenWebResourceRequested_{};
  EventRegistrationToken tokenAcceleratorKey_{};
  EventRegistrationToken tokenDownloadStarting_{};
  EventRegistrationToken tokenDefaultDownloadDialog_{};
  EventRegistrationToken tokenWebMessageReceived_{};
  EventRegistrationToken tokenNewWindowRequested_{};
  EventRegistrationToken tokenContextMenuRequested_{};
  EventRegistrationToken tokenProcessFailed_{};
  EventRegistrationToken tokenFullScreenChanged_{};
  EventRegistrationToken tokenAudioChanged_{};
  EventRegistrationToken tokenZoomFactorChanged_{};
  EventRegistrationToken tokenFaviconChanged_{};
  EventRegistrationToken tokenPermissionRequested_{};
  EventRegistrationToken tokenFrameCreated_{};
  EventRegistrationToken tokenBasicAuthRequested_{};
  EventRegistrationToken tokenStatusBarChanged_{};
  EventRegistrationToken tokenWindowCloseRequested_{};
  EventRegistrationToken tokenServerCertError_{};

  std::function<void(const std::wstring &)> onNavigationStarting_;
  std::function<void(bool, int)> onNavigationCompleted_;
  std::function<void(const std::wstring &)> onTitleChanged_;
  std::function<void(const std::wstring &)> onSourceChanged_;
  std::function<void(bool)> onLoadingChanged_;
  std::function<void(const std::wstring &, const std::vector<uint8_t> &)>
      onFaviconReceived_;
  std::function<void(const std::wstring &)> onTrackerBlocked_;
  std::function<bool(UINT, bool, bool, bool)> onAcceleratorKey_;
  std::function<bool(const std::wstring &, const std::wstring &)>
      onDownloadStarting_;
  std::function<bool(const std::wstring &, const std::wstring &,
                     const std::wstring &, const std::wstring &,
                     const std::wstring &)>
      onDownloadStartingWithContext_;
  std::function<void(uint64_t, bool, bool)> onDownloadUpdated_;
  std::function<void(const std::wstring &)> onWebMessageReceived_;
  std::function<void(const std::wstring &,
                     std::function<void(std::shared_ptr<IBrowserView>)>)>
      onCreatePopupTab_;
  std::function<void(const std::wstring &)> onNewWindowRequested_;
  std::function<void(const std::wstring &)> onOpenLinkInNewTab_;
  std::function<void(const std::wstring &)> onOpenLinkInNewWindow_;
  std::function<void(const std::wstring &)> onOpenLinkInNewPrivateWindow_;
  std::function<void(bool)> onFullScreenChanged_;
  std::function<void(bool)> onAudioStateChanged_;
  std::function<void(const std::wstring &)> onTranslatePage_;
  std::function<void(double)> onZoomChanged_;
  std::function<void(const std::wstring &, int,
                     std::function<void(bool, bool)>)>
      onPermissionRequested_;
  std::function<void(
      const std::wstring &, const std::wstring &,
      std::function<void(const std::wstring &, const std::wstring &, bool)>)>
      onBasicAuthenticationRequested_;
  std::function<void(const std::wstring &)> onStatusBarTextChanged_;
  std::function<void()> onWindowCloseRequested_;
};

namespace {
std::string NarrowAscii(const std::wstring &w) {
  std::string out;
  out.reserve(w.size());
  for (wchar_t ch : w) {
    if (ch > 0 && ch < 128)
      out.push_back(static_cast<char>(ch));
  }
  return out;
}

std::wstring WidenAscii(const std::string &s) {
  return std::wstring(s.begin(), s.end());
}

void EnsureWinsockInitialized() {
  static std::once_flag s_wsaOnce;
  std::call_once(s_wsaOnce, []() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
  });
}

bool IsValidAsciiHostname(const std::wstring &host) {
  if (host.empty() || host.size() > 253)
    return false;
  if (host.find(L'.') == std::wstring::npos)
    return false;
  for (wchar_t ch : host) {
    bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
              (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-';
    if (!ok)
      return false;
  }
  return true;
}

bool IsValidIPv4Literal(const std::string &ip) {
  if (ip.empty() || ip.size() > 15)
    return false;
  struct in_addr addr{};
  return inet_pton(AF_INET, ip.c_str(), &addr) == 1;
}

std::vector<std::string> ResolveHostIPv4(const std::wstring &host) {
  std::vector<std::string> ips;
  if (!IsValidAsciiHostname(host))
    return ips;
  EnsureWinsockInitialized();

  ADDRINFOW hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  ADDRINFOW *res = nullptr;
  if (GetAddrInfoW(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
    return ips;
  }
  for (ADDRINFOW *p = res; p != nullptr; p = p->ai_next) {
    if (p->ai_family == AF_INET && p->ai_addrlen >= sizeof(sockaddr_in)) {
      char buf[INET_ADDRSTRLEN] = {};
      auto *sin = reinterpret_cast<sockaddr_in *>(p->ai_addr);
      if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
        std::string ip(buf);
        if (std::find(ips.begin(), ips.end(), ip) == ips.end()) {
          ips.push_back(ip);
        }
      }
    }
  }
  FreeAddrInfoW(res);
  return ips;
}

bool CanConnectTcpPort(const std::string &ip, uint16_t port, int timeoutMs) {
  if (!IsValidIPv4Literal(ip))
    return false;
  EnsureWinsockInitialized();

  SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == INVALID_SOCKET)
    return false;

  u_long nonBlocking = 1;
  ioctlsocket(sock, FIONBIO, &nonBlocking);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
    closesocket(sock);
    return false;
  }

  int rc = connect(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
  bool connected = false;
  if (rc == 0) {
    connected = true;
  } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
    fd_set writeSet;
    FD_ZERO(&writeSet);
    FD_SET(sock, &writeSet);
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    int sel = select(0, nullptr, &writeSet, nullptr, &tv);
    if (sel > 0 && FD_ISSET(sock, &writeSet)) {
      int soErr = 0;
      int errLen = sizeof(soErr);
      if (getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soErr),
                     &errLen) == 0 &&
          soErr == 0) {
        connected = true;
      }
    }
  }
  closesocket(sock);
  return connected;
}

std::vector<std::pair<std::string, std::string>>
ParseAnycastBypassRules(const std::string &raw) {
  std::vector<std::pair<std::string, std::string>> rules;
  std::stringstream ss(raw);
  std::string item;
  while (std::getline(ss, item, ';')) {
    size_t eq = item.find('=');
    if (eq == std::string::npos)
      continue;
    std::string h = item.substr(0, eq);
    std::string ip = item.substr(eq + 1);
    std::transform(h.begin(), h.end(), h.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    if (IsValidAsciiHostname(WidenAscii(h)) && IsValidIPv4Literal(ip)) {
      bool replaced = false;
      for (auto &kv : rules) {
        if (kv.first == h) {
          kv.second = ip;
          replaced = true;
          break;
        }
      }
      if (!replaced)
        rules.emplace_back(h, ip);
    }
  }
  return rules;
}

void SaveAnycastBypassRule(const std::wstring &host,
                           const std::string &healthyIp) {
  if (!DatabaseManager::Instance().IsOpen() || !IsValidAsciiHostname(host) ||
      !IsValidIPv4Literal(healthyIp)) {
    return;
  }
  std::string h = NarrowAscii(host);
  std::transform(h.begin(), h.end(), h.begin(),
                 [](unsigned char c) { return static_cast<char>(::tolower(c)); });
  auto rules = ParseAnycastBypassRules(
      DatabaseManager::Instance().GetSetting("anycast_bypass_rules", ""));
  auto upsert = [&rules](const std::string &name, const std::string &ip) {
    for (auto &kv : rules) {
      if (kv.first == name) {
        kv.second = ip;
        return;
      }
    }
    if (rules.size() >= 32)
      rules.erase(rules.begin());
    rules.emplace_back(name, ip);
  };
  upsert(h, healthyIp);

  // Also cover www.<apex> if it shares the same unreachable 76.76.21.21 IP
  if (h.rfind("www.", 0) != 0) {
    std::wstring wwwHost = L"www." + WidenAscii(h);
    auto wwwIps = ResolveHostIPv4(wwwHost);
    if (wwwIps.size() == 1 && wwwIps[0] == "76.76.21.21") {
      upsert("www." + h, healthyIp);
    }
  }

  std::ostringstream out;
  for (size_t i = 0; i < rules.size(); ++i) {
    if (i > 0)
      out << ';';
    out << rules[i].first << '=' << rules[i].second;
  }
  DatabaseManager::Instance().SetSetting("anycast_bypass_rules", out.str());
}

bool ProbeVercelAnycastFallback(const std::wstring &host,
                                std::string &outBlockedIp,
                                std::string &outHealthyIp) {
  outBlockedIp.clear();
  outHealthyIp.clear();
  if (!IsValidAsciiHostname(host))
    return false;

  auto ips = ResolveHostIPv4(host);
  if (ips.size() != 1 || ips[0] != "76.76.21.21") {
    return false;
  }
  // Confirm direct 76.76.21.21:443 is actually unreachable on this network
  if (CanConnectTcpPort("76.76.21.21", 443, 1200)) {
    LogDebug(L"ProbeVercelAnycastFallback: 76.76.21.21:443 reachable directly");
    return false;
  }

  // Probe official Vercel CNAME Anycast targets dynamically
  auto altIps = ResolveHostIPv4(L"cname.vercel-dns.com");
  for (const auto &ip : altIps) {
    if (ip != "76.76.21.21" && CanConnectTcpPort(ip, 443, 1200)) {
      LogDebug(L"ProbeVercelAnycastFallback: found healthy IP " + WidenAscii(ip) +
               L" for " + host);
      outBlockedIp = "76.76.21.21";
      outHealthyIp = ip;
      return true;
    }
  }
  LogDebug(L"ProbeVercelAnycastFallback: no working alternate Vercel IP for " + host);
  return false;
}

std::mutex g_anycastProbeCacheMutex;
std::unordered_map<std::wstring, std::pair<std::string, std::string>>
    g_anycastProbeCache;
std::unordered_set<std::wstring> g_anycastProbeInFlight;

bool TryGetCachedAnycastFallback(const std::wstring &host,
                                 std::string &outBlockedIp,
                                 std::string &outHealthyIp) {
  std::wstring key = host;
  std::transform(key.begin(), key.end(), key.begin(), ::towlower);
  std::lock_guard<std::mutex> lock(g_anycastProbeCacheMutex);
  auto it = g_anycastProbeCache.find(key);
  if (it != g_anycastProbeCache.end() && !it->second.second.empty()) {
    outBlockedIp = it->second.first;
    outHealthyIp = it->second.second;
    return true;
  }
  return false;
}

void QueueAsyncAnycastProbe(const std::wstring &host) {
  if (!IsValidAsciiHostname(host))
    return;
  std::wstring key = host;
  std::transform(key.begin(), key.end(), key.begin(), ::towlower);
  {
    std::lock_guard<std::mutex> lock(g_anycastProbeCacheMutex);
    if (g_anycastProbeCache.contains(key) ||
        g_anycastProbeInFlight.contains(key) ||
        g_anycastProbeInFlight.size() >= 8) {
      return;
    }
    g_anycastProbeInFlight.insert(key);
  }
  std::thread([host, key]() {
    try {
      std::string blockedIp, healthyIp;
      ProbeVercelAnycastFallback(host, blockedIp, healthyIp);
      std::lock_guard<std::mutex> lock(g_anycastProbeCacheMutex);
      g_anycastProbeInFlight.erase(key);
      g_anycastProbeCache[key] = std::make_pair(blockedIp, healthyIp);
    } catch (const std::exception &ex) {
      std::lock_guard<std::mutex> lock(g_anycastProbeCacheMutex);
      g_anycastProbeInFlight.erase(key);
      std::string w = ex.what() ? ex.what() : "";
      AppLogger::LogError(L"AnycastProbe", L"Probe exception: " + std::wstring(w.begin(), w.end()));
    } catch (...) {
      std::lock_guard<std::mutex> lock(g_anycastProbeCacheMutex);
      g_anycastProbeInFlight.erase(key);
      AppLogger::LogError(L"AnycastProbe", L"Unknown exception in anycast probe thread");
    }
  }).detach();
}

static bool IsSafeDohTemplateList(const std::wstring &s) {
  if (s.empty() || s.size() > 512) return false;
  for (wchar_t c : s) {
    if (c < 0x20 || c == L'"' || c == L'\'' || c == L'\\' || c == L';' || c == L'`')
      return false;
  }
  return s.rfind(L"https://", 0) == 0;
}

void ReadEdgeDoHPolicy(std::wstring &outMode, std::wstring &outTemplates) {
  outMode = L"automatic";
  outTemplates = L"https://chrome.cloudflare-dns.com/dns-query "
                 L"https://dns.google/dns-query";
  // Use RegGetValueW with RRF_RT_REG_SZ (guarantees NUL termination & type safety)
  wchar_t modeBuf[64] = {};
  DWORD modeCb = sizeof(modeBuf);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Policies\\Microsoft\\Edge",
                   L"DnsOverHttpsMode", RRF_RT_REG_SZ, nullptr, modeBuf,
                   &modeCb) == ERROR_SUCCESS) {
    if (_wcsicmp(modeBuf, L"off") == 0)
      outMode = L"off";
    else if (_wcsicmp(modeBuf, L"secure") == 0)
      outMode = L"secure";
    else if (_wcsicmp(modeBuf, L"automatic") == 0)
      outMode = L"automatic";
  }
  wchar_t tmplBuf[512] = {};
  DWORD tmplCb = sizeof(tmplBuf);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Policies\\Microsoft\\Edge",
                   L"DnsOverHttpsTemplates", RRF_RT_REG_SZ, nullptr, tmplBuf,
                   &tmplCb) == ERROR_SUCCESS &&
      IsSafeDohTemplateList(tmplBuf)) {
    outTemplates = tmplBuf;
  }
}

void EnforceDnsOverHttpsRegistryPolicy(bool enabled,
                                       const std::wstring &templates = L"") {
  // Do NOT silently downgrade or tamper with system-wide Microsoft Edge policies!
  (void)enabled;
  (void)templates;
}

// Finds matching '}' for an opening '{' at openBracePos while skipping JSON
// string literals.
size_t FindJsonObjectEnd(const std::string &json, size_t openBracePos) {
  if (openBracePos >= json.size() || json[openBracePos] != '{')
    return std::string::npos;
  int depth = 1;
  bool inString = false;
  bool escaped = false;
  for (size_t i = openBracePos + 1; i < json.size(); ++i) {
    char c = json[i];
    if (inString) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        inString = false;
      }
      continue;
    }
    if (c == '"') {
      inString = true;
    } else if (c == '{') {
      depth++;
    } else if (c == '}') {
      depth--;
      if (depth == 0)
        return i;
    }
  }
  return std::string::npos;
}

void InjectOrUpdateDoHInJson(std::string &json, const std::string &dohMode,
                             const std::string &templateUrls) {
  const std::string targetKey = "\"dns_over_https\"";
  std::string newBlock = "\"dns_over_https\":{\"mode\":\"" + dohMode +
                         "\",\"templates\":\"" + templateUrls + "\"}";
  size_t pos = json.find(targetKey);
  if (pos != std::string::npos) {
    size_t openBrace = json.find('{', pos);
    if (openBrace != std::string::npos) {
      size_t closeBrace = FindJsonObjectEnd(json, openBrace);
      if (closeBrace != std::string::npos) {
        json.replace(pos, (closeBrace - pos + 1), newBlock);
        return;
      }
    }
  }
  // If not found, insert right after root opening brace
  size_t root = json.find('{');
  if (root != std::string::npos) {
    size_t nextNonWs = root + 1;
    while (nextNonWs < json.size() &&
           (json[nextNonWs] == ' ' || json[nextNonWs] == '\t' ||
            json[nextNonWs] == '\r' || json[nextNonWs] == '\n')) {
      ++nextNonWs;
    }
    bool isEmptyObj = (nextNonWs < json.size() && json[nextNonWs] == '}');
    json.insert(root + 1, "\n" + newBlock + (isEmptyObj ? "\n" : ","));
  }
}
bool WriteStringAtomically(const std::filesystem::path &target,
                           const std::string &content) {
  std::error_code ec;
  std::filesystem::create_directories(target.parent_path(), ec);
  std::filesystem::path tmp = target;
  tmp += L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out.good()) return false;
  }
  return MoveFileExW(tmp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
} // namespace

void ConfigureBrowserProfilePreferences(
    const std::filesystem::path &userDataDir, bool isProxyMode) {
  // 1. Populate default Edge DoH Policy only if missing (respect user toggles)
  static bool s_regDoHEnforced = false;
  if (!isProxyMode && !s_regDoHEnforced) {
    EnforceDnsOverHttpsRegistryPolicy(true);
    s_regDoHEnforced = true;
  }

  std::wstring wDohMode, wDohTemplates;
  ReadEdgeDoHPolicy(wDohMode, wDohTemplates);
  std::string dohMode = NarrowAscii(wDohMode);
  if (dohMode.empty())
    dohMode = "automatic";
  std::string activeTemplates = NarrowAscii(wDohTemplates);
  if (activeTemplates.empty()) {
    activeTemplates =
        "https://chrome.cloudflare-dns.com/dns-query https://dns.google/dns-query";
  }
  const std::string expectedDoHPrefix = "\"dns_over_https\":{\"mode\":\"" + dohMode + "\"";

  std::wstring dirName = userDataDir.filename().wstring();
  bool isEphemeralDir = (dirName.rfind(L"CleanIncognito_", 0) == 0 ||
                         dirName.rfind(L"Onion_", 0) == 0);

  // 2. Configure Local State files (skip DoH override in Tor/proxy or DoH-off mode)
  if (!isProxyMode && dohMode != "off") {
    std::vector<std::filesystem::path> localStatePaths;
    localStatePaths.push_back(userDataDir / "EBWebView" / "Local State");
    if (!isEphemeralDir) {
      localStatePaths.push_back(userDataDir / "Local State");
    }

    for (const auto &lsFile : localStatePaths) {
      std::error_code ec;
      if (!std::filesystem::exists(lsFile, ec) || ec) {
        std::ostringstream oss;
        oss << "{\n"
            << "  \"dns_over_https\": {\n"
            << "    \"mode\": \"" << dohMode << "\",\n"
            << "    \"templates\": \"" << activeTemplates << "\"\n"
            << "  }\n"
            << "}\n";
        WriteStringAtomically(lsFile, oss.str());
      } else {
        std::ifstream in(lsFile, std::ios::binary);
        if (in.is_open()) {
          std::stringstream buffer;
          buffer << in.rdbuf();
          std::string content = buffer.str();
          in.close();

          if (content.find(expectedDoHPrefix) != std::string::npos) {
            continue;
          }
          std::string original = content;
          InjectOrUpdateDoHInJson(content, dohMode, activeTemplates);
          if (content != original) {
            WriteStringAtomically(lsFile, content);
          }
        }
      }
    }
  }

  // 3. Configure Preferences files
  std::vector<std::filesystem::path> prefPaths;
  prefPaths.push_back(userDataDir / "EBWebView" / "Default" / "Preferences");
  if (!isEphemeralDir) {
    prefPaths.push_back(userDataDir / "Default" / "Preferences");
  }

  for (const auto &prefFile : prefPaths) {
    std::error_code ec;
    if (!std::filesystem::exists(prefFile, ec) || ec) {
      std::ostringstream oss;
      oss << "{\n"
          << "  \"devtools\": {\n"
          << "    \"preferences\": {\n"
          << "      \"cloud-release-notes\": "
             "\"{\\\"edgeVersion\\\":999,\\\"shouldOpenWelcome\\\":false}\","
             "\n"
          << "      \"panel-selectedTab\": \"\\\"elements\\\"\",\n"
          << "      \"help.show-release-note\": \"false\"\n"
          << "    }\n"
          << "  }";
      if (!isProxyMode && dohMode != "off") {
        oss << ",\n"
            << "  \"dns_over_https\": {\n"
            << "    \"mode\": \"" << dohMode << "\",\n"
            << "    \"templates\": \"" << activeTemplates << "\"\n"
            << "  }\n";
      } else {
        oss << "\n";
      }
      oss << "}\n";
      WriteStringAtomically(prefFile, oss.str());
    } else {
      std::ifstream in(prefFile, std::ios::binary);
      if (in.is_open()) {
        std::stringstream buffer;
        buffer << in.rdbuf();
        std::string content = buffer.str();
        in.close();

        bool needsWelcomeFix = (content.find("\"shouldOpenWelcome\":true") != std::string::npos);
        bool needsPanelTab = (content.find("\"panel-selectedTab\"") == std::string::npos);
        bool needsDoH = (!isProxyMode && dohMode != "off" &&
                         content.find(expectedDoHPrefix) == std::string::npos);
        if (!needsWelcomeFix && !needsPanelTab && !needsDoH) {
          continue;
        }

        size_t pos = content.find("\"shouldOpenWelcome\":true");
        if (pos != std::string::npos) {
          content.replace(pos, 24, "\"shouldOpenWelcome\":false");
        }
        if (needsPanelTab) {
          size_t pPos = content.find("\"preferences\":{");
          if (pPos == std::string::npos)
            pPos = content.find("\"preferences\": {");
          if (pPos != std::string::npos) {
            size_t brace = content.find('{', pPos);
            if (brace != std::string::npos) {
              content.insert(brace + 1,
                             "\n\"panel-selectedTab\":\"\\\"elements\\\"\",");
            }
          }
        }
        // Preserve user's explicit camera/mic permission denials (do NOT wipe media_stream_camera / media_stream_mic on launch!)
        if (needsDoH) {
          InjectOrUpdateDoHInJson(content, dohMode, activeTemplates);
        }
        WriteStringAtomically(prefFile, content);
      }
    }
  }
}

class WebView2BrowserEngineAdapter : public IBrowserEngineAdapter {
public:
  WebView2BrowserEngineAdapter() = default;
  ~WebView2BrowserEngineAdapter() override { Shutdown(); }

  bool Initialize(const std::filesystem::path &userDataDir,
                  std::function<void(bool success)> onInitComplete,
                  const std::wstring &extraBrowserArgs = L"") override {
    std::wstring leaf = userDataDir.filename().wstring();
    if (leaf.rfind(L"Recovery_", 0) != 0) {
      primaryUserDataDir_ = userDataDir;
      primaryBrowserArgs_ = extraBrowserArgs;
    }
    return InitializeInternal(userDataDir, std::move(onInitComplete),
                              extraBrowserArgs, true);
  }

  void SetOnBrowserProcessExited(std::function<void()> callback) override {
    onBrowserProcessExited_ = std::move(callback);
  }

  bool InitializeInternal(const std::filesystem::path &userDataDir,
                          std::function<void(bool success)> onInitComplete,
                          const std::wstring &extraBrowserArgs,
                          bool allowRecoveryFallback) {
    if (isInitializing_) {
      if (onInitComplete) {
        pendingInitWaiters_.push_back(std::move(onInitComplete));
      }
      return true;
    }
    isInitializing_ = true;
    if (onInitComplete) {
      pendingInitWaiters_.push_back(std::move(onInitComplete));
    }
    userDataDir_ = userDataDir;
    extraBrowserArgs_ = extraBrowserArgs;
    UnregisterEnvironmentHandlers();
    environment_.Reset();
    needsEnvReset_.store(false);
    bool isProxyMode =
        (extraBrowserArgs.find(L"--proxy-server") != std::wstring::npos);
    isProxyMode_ = isProxyMode;
    ConfigureBrowserProfilePreferences(userDataDir_, isProxyMode);

    // Resolve permanent built-in extensions (NexaFetch + WA Privacy Blur)
    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
    auto resolveExtDir = [&](const char *folderName) {
      std::error_code extEc;
      std::filesystem::path p = exeDir / "resources" / "extensions" / folderName;
      if (!std::filesystem::exists(p, extEc) || extEc) {
        p = exeDir.parent_path().parent_path() / "resources" / "extensions" /
            folderName;
      }
      if (!std::filesystem::exists(p, extEc) || extEc) {
        p.clear();
      }
      return p;
    };
    nexaFetchExtPath_ = resolveExtDir("nexafetch");
    waBlurExtPath_ = resolveExtDir("whatsapp-blur");

    // Hardware-adaptive ultra-lean tuning
    MEMORYSTATUSEX memStatus{};
    memStatus.dwLength = sizeof(memStatus);
    int rendererLimit = 3;
    uint64_t ramGb = 8;
    if (GlobalMemoryStatusEx(&memStatus)) {
      ramGb = memStatus.ullTotalPhys / (1024ULL * 1024ULL * 1024ULL);
      if (ramGb <= 4) {
        rendererLimit = 2; // Ultra-Lean RAM mode
      } else if (ramGb <= 8) {
        rendererLimit = 3; // Lean Balanced mode
      } else {
        rendererLimit = 4; // Capped Lean mode (Performance lifts to 5 below)
      }
    }

    unsigned int cpuCores = std::thread::hardware_concurrency();
    if (cpuCores == 0)
      cpuCores = 4;
    int rasterThreads = (cpuCores <= 2) ? 1 : ((cpuCores >= 8) ? 3 : 2);

    // Runtime DXGI GPU capability probing so rendering stays smooth on any VGA/iGPU/CPU
    struct GpuCapProfile {
      bool hasHardwareGpu = true;
      bool isSoftwareOnly = false;
      bool isLowVram = false;
      uint64_t dedicatedVramMb = 0;
    } gpuCap;
    if (HMODULE hDxgi = LoadLibraryW(L"dxgi.dll")) {
      using FnCreateFactory1 = HRESULT(WINAPI *)(REFIID, void **);
      auto pCreateFactory1 = reinterpret_cast<FnCreateFactory1>(
          GetProcAddress(hDxgi, "CreateDXGIFactory1"));
      if (pCreateFactory1) {
        ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(pCreateFactory1(__uuidof(IDXGIFactory1),
                                      reinterpret_cast<void **>(factory.GetAddressOf()))) &&
            factory) {
          bool foundHw = false;
          bool sawSw = false;
          uint64_t bestDedMb = 0;
          for (UINT i = 0; i < 8; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(i, &adapter) != S_OK || !adapter) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc))) continue;
            bool isSw = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
                        (desc.VendorId == 0x1414 && desc.DeviceId == 0x008C);
            if (isSw) {
              sawSw = true;
              continue;
            }
            foundHw = true;
            uint64_t dedMb = static_cast<uint64_t>(desc.DedicatedVideoMemory) / (1024ULL * 1024ULL);
            if (dedMb > bestDedMb) bestDedMb = dedMb;
          }
          gpuCap.hasHardwareGpu = foundHw;
          gpuCap.isSoftwareOnly = (!foundHw && sawSw);
          gpuCap.dedicatedVramMb = bestDedMb;
          gpuCap.isLowVram = foundHw && (bestDedMb > 0 && bestDedMb < 512ULL);
        }
      }
      FreeLibrary(hDxgi);
    }

    // Cap disk cache at 100 MB (64 MB on <=4 GB RAM devices) and keep media cache lean
    uint64_t diskCacheBytes =
        (ramGb <= 4) ? 67108864ULL : 104857600ULL;
    uint64_t mediaCacheBytes =
        (ramGb <= 4) ? 16777216ULL
                     : ((ramGb <= 8) ? 25165824ULL : 33554432ULL);

    std::wstring activeDohMode, activeDohTemplates;
    ReadEdgeDoHPolicy(activeDohMode, activeDohTemplates);

    bool userDisabledGpu = (extraBrowserArgs.find(L"--disable-gpu") != std::wstring::npos);

    bool isUltraLean = false;
    bool isPerformance = false;
    bool nexaDownEnabled = true;
    if (DatabaseManager::Instance().IsOpen()) {
      std::string mt = DatabaseManager::Instance().GetSetting("memory_target", "balanced");
      isUltraLean = (mt == "ultra" || mt == "ultralean");
      isPerformance = (mt == "performance");
      nexaDownEnabled = (DatabaseManager::Instance().GetSetting("nexadown_enabled", "true") != "false");
    }
    // Restrict aggressive GPU rasterization + OOP canvas pools strictly to Performance mode.
    // On hybrid laptops (e.g. Intel Iris Xe + dGPU), forcing GPU rasterization inflates gpu-process
    // shared system RAM to ~250-300 MB even on 2D apps like WhatsApp Web; keeping Chromium defaults
    // preserves smooth hardware compositing and hardware video decode at a fraction of the RAM.
    bool useGpuRaster = (isPerformance && !userDisabledGpu && gpuCap.hasHardwareGpu &&
                         !gpuCap.isLowVram &&
                         (gpuCap.dedicatedVramMb >= 512ULL || ramGb >= 8));
    if (isUltraLean) {
      rendererLimit = 2;
    } else if (isPerformance && ramGb >= 16) {
      rendererLimit = 5;
    }

    std::wstring enableFeatures =
        L"FluentScrollbar,FluentOverlayScrollbar,OverlayScrollbar,"
        L"QuickIntensiveWakeUpThrottlingAfterLoading,ParallelDownloading";
    if (isPerformance && ramGb >= 16) {
      enableFeatures += L",BackForwardCache";
    }
    if (useGpuRaster) {
      enableFeatures += L",CanvasOopRasterization";
    }
    if (!isProxyMode && activeDohMode != L"off") {
      enableFeatures += L",DnsOverHttps";
    }

    std::wstring disableFeatures =
        L"Translate,OptimizationHints,MediaRouter,"
        L"InterestFeedContentSuggestions,"
        L"PreloadMediaEngagementData,CertificateTransparencyComponentUpdater,"
        L"SpareRendererForSitePerProcess,Prerender2";
    if (!isPerformance || ramGb <= 8) {
      disableFeatures += L",BackForwardCache";
    }

    std::wstring browserArgs =
        L"--renderer-process-limit=" + std::to_wstring(rendererLimit) +
        L" "
        L"--process-per-site "
        L"--disable-breakpad "
        L"--disable-crash-reporter "
        L"--no-crash-upload "
        L"--disable-background-networking "
        L"--enable-smooth-scrolling "
        L"--autoplay-policy=no-user-gesture-required "
        L"--enable-features=" +
        enableFeatures +
        L" "
        L"--disable-features=" +
        disableFeatures +
        L" "
        L"--disable-component-update "
        L"--disk-cache-size=" +
        std::to_wstring(diskCacheBytes) +
        L" "
        L"--media-cache-size=" +
        std::to_wstring(mediaCacheBytes) +
        L" "
        L"--num-raster-threads=" +
        std::to_wstring(rasterThreads) +
        L" "
        L"--disable-domain-reliability "
        L"--no-pings "
        L"--disable-speech-api "
        L"--disable-default-apps";

    if (!userDisabledGpu) {
      if (gpuCap.isSoftwareOnly) {
        browserArgs += L" --use-gl=angle --use-angle=swiftshader";
      } else if (useGpuRaster) {
        browserArgs += L" --enable-gpu-rasterization";
        if (gpuCap.dedicatedVramMb >= 1024ULL && ramGb >= 8) {
          browserArgs += L" --enable-zero-copy";
        }
      }
      if (gpuCap.isLowVram || ramGb <= 4 || isUltraLean) {
        browserArgs += L" --force-gpu-mem-available-mb=256";
      } else if (!isPerformance) {
        browserArgs += L" --force-gpu-mem-available-mb=384";
      }
    }
    if (isUltraLean) {
      browserArgs += L" --js-flags=--optimize-for-size";
    }

    if (isProxyMode) {
      browserArgs += L" --disable-ipv6";
    } else {
      std::wstring resolverRules;
      if (activeDohMode != L"off") {
        browserArgs += L" --dns-over-https-mode=" + activeDohMode +
                       L" --dns-over-https-templates=\"" + activeDohTemplates +
                       L"\"";
        resolverRules = L"MAP chrome.cloudflare-dns.com 1.1.1.1, "
                        L"MAP cloudflare-dns.com 1.1.1.1, "
                        L"MAP dns.google 8.8.8.8, "
                        L"MAP dns.adguard-dns.com 94.140.14.14, "
                        L"MAP dns.quad9.net 9.9.9.9";
      }

      if (DatabaseManager::Instance().IsOpen()) {
        std::string savedBypass =
            DatabaseManager::Instance().GetSetting("anycast_bypass_rules", "");
        auto bypassRules = ParseAnycastBypassRules(savedBypass);
        if (!bypassRules.empty()) {
          for (const auto &kv : bypassRules) {
            if (!resolverRules.empty())
              resolverRules += L", ";
            resolverRules +=
                L"MAP " + WidenAscii(kv.first) + L" " + WidenAscii(kv.second);
          }
          // Silently re-verify on tracked background thread whether 76.76.21.21 became reachable
          auto aliveInit = alive_;
          if (anycastStartupThread_.joinable()) {
            anycastStartupThread_.join();
          }
          anycastStartupThread_ = std::thread([aliveInit]() {
            try {
              if (!aliveInit || !aliveInit->load())
                return;
              if (CanConnectTcpPort("76.76.21.21", 443, 650) &&
                  aliveInit && aliveInit->load() &&
                  DatabaseManager::Instance().IsOpen()) {
                DatabaseManager::Instance().SetSetting("anycast_bypass_rules", "");
              }
            } catch (const std::exception &ex) {
              std::string w = ex.what() ? ex.what() : "";
              AppLogger::LogError(L"AnycastStartup", L"Exception: " + std::wstring(w.begin(), w.end()));
            } catch (...) {
              AppLogger::LogError(L"AnycastStartup", L"Unknown exception in startup probe");
            }
          });
        }
      }

      if (!resolverRules.empty()) {
        browserArgs += L" --host-resolver-rules=\"" + resolverRules + L"\"";
      }
    }

    if (!extraBrowserArgs.empty()) {
      browserArgs += L" " + extraBrowserArgs;
    }

    // Enforce WebRTC leak protection for Private/CleanIncognito/Proxy sessions without disabling the Chromium sandbox
    std::wstring uDirName = userDataDir_.filename().wstring();
    bool isEphemeralSessionDir = (uDirName.rfind(L"CleanIncognito_", 0) == 0 ||
                                  uDirName.rfind(L"Onion_", 0) == 0 ||
                                  uDirName.rfind(L"Private_", 0) == 0);
    if (isProxyMode || isEphemeralSessionDir) {
      if (browserArgs.find(L"disable_non_proxied_udp") == std::wstring::npos) {
        browserArgs += L" --force-webrtc-ip-handling-policy=disable_non_proxied_udp";
      }
    }

    std::wstring loadExtList;
    auto appendBuiltInExt = [&](const std::filesystem::path &extDir) {
      if (extDir.empty()) return;
      std::error_code chkEc;
      if (std::filesystem::exists(extDir / "manifest.json", chkEc) && !chkEc) {
        if (!loadExtList.empty()) loadExtList += L",";
        loadExtList += extDir.wstring();
      }
    };
    // Skip side-loaded extensions inside Tor/proxy environments so extension surfaces cannot fingerprint sessions,
    // and only load NexaFetch (which keeps a background service worker alive) when nexadown_enabled is true.
    if (!isProxyMode) {
      if (nexaDownEnabled) {
        appendBuiltInExt(nexaFetchExtPath_);
      }
      appendBuiltInExt(waBlurExtPath_);
    }
    if (!loadExtList.empty()) {
      browserArgs += L" --load-extension=\"" + loadExtList + L"\"";
    }

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_AdditionalBrowserArguments(browserArgs.c_str());
    options->put_EnableTrackingPrevention(TRUE);
    options->put_AreBrowserExtensionsEnabled(TRUE);
    options->put_ScrollBarStyle(COREWEBVIEW2_SCROLLBAR_STYLE_FLUENT_OVERLAY);

    auto alive = alive_;
    auto finishPendingInit = [this](bool ok) {
      isInitializing_ = false;
      auto waiters = std::move(pendingInitWaiters_);
      pendingInitWaiters_.clear();
      for (auto &w : waiters) {
        if (w) w(ok);
      }
    };
    auto tryStartupRecovery = [this, alive, userDataDir, extraBrowserArgs, allowRecoveryFallback, finishPendingInit](HRESULT failHr) -> bool {
      if (!allowRecoveryFallback || !alive || !alive->load())
        return false;
      std::wstring leaf = userDataDir.filename().wstring();
      if (leaf.rfind(L"Recovery_", 0) == 0)
        return false;
      PWSTR installedVer = nullptr;
      HRESULT verHr = GetAvailableCoreWebView2BrowserVersionString(nullptr, &installedVer);
      if (installedVer)
        CoTaskMemFree(installedVer);
      if (FAILED(verHr))
        return false; // WebView2 Runtime genuinely missing

      std::filesystem::path baseParent = userDataDir.parent_path();
      if (baseParent.empty()) {
        wchar_t tempBuf[MAX_PATH] = {0};
        GetTempPathW(MAX_PATH, tempBuf);
        baseParent = std::filesystem::path(tempBuf) / L"AdenixRecovery";
      }
      std::filesystem::path fbDir =
          baseParent /
          (L"Recovery_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
           std::to_wstring(++recoverySeq_));
      std::error_code ec;
      std::filesystem::create_directories(fbDir, ec);
      recoveryUserDataDirs_.push_back(fbDir);
      wchar_t msg[192] = {};
      swprintf_s(msg,
                 L"Environment init failed (hr=0x%08X); recovering with isolated userDataDir: %s",
                 static_cast<unsigned int>(failHr), fbDir.c_str());
      AppLogger::LogError(L"WebView2", msg);
      isInitializing_ = false;
      return InitializeInternal(fbDir, nullptr, extraBrowserArgs, false);
    };

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, // Use Evergreen runtime
        userDataDir_.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this, alive, finishPendingInit, tryStartupRecovery](
                HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
              if (!alive || !alive->load()) {
                pendingInitWaiters_.clear();
                isInitializing_ = false;
                return S_OK;
              }
              if (SUCCEEDED(result) && env) {
                UnregisterEnvironmentHandlers();
                environment_ = env;
                needsEnvReset_.store(false);
                RegisterEnvironmentHandlers(env);
                PWSTR version = nullptr;
                if (SUCCEEDED(env->get_BrowserVersionString(&version)) &&
                    version) {
                  version_ = version;
                  CoTaskMemFree(version);
                }
                finishPendingInit(true);
              } else {
                AppLogger::LogError(L"WebView2", L"CreateCoreWebView2EnvironmentWithOptions failed result=" + std::to_wstring(static_cast<long>(result)));
                if (tryStartupRecovery(result)) {
                  return S_OK;
                }
                finishPendingInit(false);
              }
              return S_OK;
            })
            .Get());

    if (FAILED(hr)) {
      AppLogger::LogError(L"WebView2", L"CreateCoreWebView2EnvironmentWithOptions synchronous failure hr=" + std::to_wstring(static_cast<long>(hr)));
      if (tryStartupRecovery(hr)) {
        return true;
      }
      finishPendingInit(false);
    }

    return SUCCEEDED(hr);
  }

  bool IsInitialized() const override { return environment_ != nullptr; }

  std::vector<EngineProcessInfo> GetEngineProcessInfos() const override {
    std::vector<EngineProcessInfo> result;
    if (!environment_)
      return result;
    ComPtr<ICoreWebView2Environment8> env8;
    if (FAILED(environment_.As(&env8)) || !env8)
      return result;
    ComPtr<ICoreWebView2ProcessInfoCollection> collection;
    if (FAILED(env8->GetProcessInfos(&collection)) || !collection)
      return result;
    UINT32 count = 0;
    if (FAILED(collection->get_Count(&count)))
      return result;
    result.reserve(count);
    for (UINT32 i = 0; i < count; ++i) {
      ComPtr<ICoreWebView2ProcessInfo> info;
      if (SUCCEEDED(collection->GetValueAtIndex(i, &info)) && info) {
        INT32 pid = 0;
        COREWEBVIEW2_PROCESS_KIND kind = COREWEBVIEW2_PROCESS_KIND_BROWSER;
        if (SUCCEEDED(info->get_ProcessId(&pid)) && pid > 0 &&
            SUCCEEDED(info->get_Kind(&kind))) {
          result.push_back({static_cast<uint32_t>(pid), static_cast<int>(kind)});
        }
      }
    }
    return result;
  }

  void CreateBrowserView(HWND parentWindow,
                         const std::filesystem::path &profileDir,
                         const std::wstring &initialUrl,
                         std::function<void(std::shared_ptr<IBrowserView>)>
                             onViewCreated,
                         bool isPrivate = false,
                         bool isCleanIncognito = false,
                         const std::wstring &customProfileName = L"") override {
    CreateBrowserViewImpl(parentWindow, profileDir, initialUrl,
                          std::move(onViewCreated), isPrivate, isCleanIncognito,
                          customProfileName, 0);
  }

  void Shutdown() override {
    if (alive_)
      alive_->store(false);
    isInitializing_ = false;
    auto waiters = std::move(pendingInitWaiters_);
    pendingInitWaiters_.clear();
    for (auto &w : waiters) {
      if (w) w(false);
    }
    onBrowserProcessExited_ = nullptr;
    if (anycastStartupThread_.joinable()) {
      anycastStartupThread_.join();
    }
    UnregisterEnvironmentHandlers();
    environment_ = nullptr;
    for (const auto &rDir : recoveryUserDataDirs_) {
      std::error_code ec;
      std::filesystem::remove_all(rDir, ec);
    }
    recoveryUserDataDirs_.clear();
  }

  std::wstring GetEngineVersion() const override {
    return version_.empty() ? L"Microsoft Edge WebView2 Evergreen" : version_;
  }

private:
  void UnregisterEnvironmentHandlers() {
    if (!environment_) {
      tokenNewBrowserVersion_.value = 0;
      tokenBrowserProcessExited_.value = 0;
      return;
    }
    if (tokenNewBrowserVersion_.value) {
      environment_->remove_NewBrowserVersionAvailable(tokenNewBrowserVersion_);
      tokenNewBrowserVersion_.value = 0;
    }
    if (tokenBrowserProcessExited_.value) {
      ComPtr<ICoreWebView2Environment5> env5;
      if (SUCCEEDED(environment_.As(&env5)) && env5) {
        env5->remove_BrowserProcessExited(tokenBrowserProcessExited_);
      }
      tokenBrowserProcessExited_.value = 0;
    }
  }

  void RegisterEnvironmentHandlers(ICoreWebView2Environment *env) {
    if (!env)
      return;
    auto alive = alive_;
    env->add_NewBrowserVersionAvailable(
        Callback<ICoreWebView2NewBrowserVersionAvailableEventHandler>(
            [this, alive](ICoreWebView2Environment * /*sender*/,
                          IUnknown * /*args*/) -> HRESULT {
              if (!alive || !alive->load())
                return S_OK;
              needsEnvReset_.store(true);
              AppLogger::LogInfo(
                  L"WebView2",
                  L"NewBrowserVersionAvailable signaled; scheduling environment refresh.");
              return S_OK;
            })
            .Get(),
        &tokenNewBrowserVersion_);

    ComPtr<ICoreWebView2Environment5> env5;
    if (SUCCEEDED(env->QueryInterface(IID_PPV_ARGS(&env5))) && env5) {
      env5->add_BrowserProcessExited(
          Callback<ICoreWebView2BrowserProcessExitedEventHandler>(
              [this, alive, env](
                  ICoreWebView2Environment * /*sender*/,
                  ICoreWebView2BrowserProcessExitedEventArgs *args) -> HRESULT {
                if (!alive || !alive->load())
                  return S_OK;
                COREWEBVIEW2_BROWSER_PROCESS_EXIT_KIND kind =
                    COREWEBVIEW2_BROWSER_PROCESS_EXIT_KIND_NORMAL;
                UINT32 pid = 0;
                if (args) {
                  args->get_BrowserProcessExitKind(&kind);
                  args->get_BrowserProcessId(&pid);
                }
                AppLogger::LogError(
                    L"WebView2",
                    L"BrowserProcessExited kind=" +
                        std::to_wstring(static_cast<int>(kind)) + L" pid=" +
                        std::to_wstring(pid));
                needsEnvReset_.store(true);
                if (environment_.Get() == env) {
                  UnregisterEnvironmentHandlers();
                  environment_.Reset();
                }
                if (auto exitedCb = onBrowserProcessExited_) {
                  exitedCb();
                }
                return S_OK;
              })
              .Get(),
          &tokenBrowserProcessExited_);
    }
  }

  bool IsLiveParentWindow(HWND hwnd) const {
    return hwnd && IsWindow(hwnd) &&
           GetPropW(hwnd, L"AdenixWindowClosing") == nullptr;
  }

  void RecoverAndRetryCreateView(
      HWND parentWindow, const std::filesystem::path &profileDir,
      const std::wstring &initialUrl,
      std::function<void(std::shared_ptr<IBrowserView>)> onViewCreated,
      bool isPrivate, bool isCleanIncognito,
      const std::wstring &customProfileName, int nextAttempt) {
    if (!alive_ || !alive_->load() || !IsLiveParentWindow(parentWindow) ||
        nextAttempt > 2) {
      if (onViewCreated)
        onViewCreated(nullptr);
      return;
    }

    auto alive = alive_;
    std::filesystem::path realDir = !primaryUserDataDir_.empty() ? primaryUserDataDir_ : userDataDir_;
    std::wstring realArgs = !primaryUserDataDir_.empty() ? primaryBrowserArgs_ : extraBrowserArgs_;
    std::filesystem::path targetDir = realDir;
    std::wstring targetArgs = realArgs;
    std::wstring nextCustomProfile = customProfileName;
    if (nextAttempt == 1) {
      if (isCleanIncognito && !customProfileName.empty()) {
        nextCustomProfile =
            customProfileName + L"_r" + std::to_wstring(++recoverySeq_);
      }
      if (targetDir.empty()) {
        nextAttempt = 2;
      } else if (needsEnvReset_.load()) {
        // Allow exiting msedgewebview2.exe a short settle window before re-opening the persistent profile dir
        Sleep(160);
      }
    }

    if (nextAttempt >= 2) {
      if (isCleanIncognito) {
        nextCustomProfile =
            (customProfileName.empty() ? L"CleanIncognito" : customProfileName) +
            L"_r" + std::to_wstring(++recoverySeq_);
      } else {
        nextCustomProfile.clear();
      }
      std::filesystem::path baseParent = !realDir.empty() ? realDir.parent_path() : userDataDir_.parent_path();
      if (baseParent.empty()) {
        wchar_t tempBuf[MAX_PATH] = {0};
        GetTempPathW(MAX_PATH, tempBuf);
        baseParent = std::filesystem::path(tempBuf) / L"AdenixRecovery";
      }
      targetDir = baseParent /
                  (L"Recovery_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                   std::to_wstring(++recoverySeq_));
      std::error_code ec;
      std::filesystem::create_directories(targetDir, ec);
      recoveryUserDataDirs_.push_back(targetDir);
      AppLogger::LogError(
          L"WebView2",
          L"Switching to clean recovery userDataDir: " + targetDir.wstring());
    } else {
      AppLogger::LogError(
          L"WebView2",
          L"Re-initializing WebView2 environment (attempt 1) in: " +
              targetDir.wstring());
    }

    bool okInit = InitializeInternal(
        targetDir,
        [this, alive, parentWindow, profileDir, initialUrl, onViewCreated,
         isPrivate, isCleanIncognito, nextCustomProfile,
         nextAttempt](bool initOk) {
          if (!alive || !alive->load() || !IsLiveParentWindow(parentWindow)) {
            if (onViewCreated)
              onViewCreated(nullptr);
            return;
          }
          if (initOk && environment_) {
            CreateBrowserViewImpl(parentWindow, profileDir, initialUrl,
                                  onViewCreated, isPrivate, isCleanIncognito,
                                  nextCustomProfile, nextAttempt);
          } else if (nextAttempt < 2) {
            RecoverAndRetryCreateView(parentWindow, profileDir, initialUrl,
                                      onViewCreated, isPrivate, isCleanIncognito,
                                      isCleanIncognito ? nextCustomProfile : L"", 2);
          } else if (onViewCreated) {
            onViewCreated(nullptr);
          }
        },
        targetArgs, nextAttempt == 1);
    if (!okInit && nextAttempt < 2) {
      RecoverAndRetryCreateView(parentWindow, profileDir, initialUrl,
                                onViewCreated, isPrivate, isCleanIncognito, L"",
                                2);
    }
  }

  void CreateBrowserViewImpl(
      HWND parentWindow, const std::filesystem::path &profileDir,
      const std::wstring &initialUrl,
      std::function<void(std::shared_ptr<IBrowserView>)> onViewCreated,
      bool isPrivate, bool isCleanIncognito,
      const std::wstring &customProfileName, int attempt) {
    if (!alive_ || !alive_->load() || !IsLiveParentWindow(parentWindow)) {
      if (onViewCreated)
        onViewCreated(nullptr);
      return;
    }
    if (!environment_) {
      if (isInitializing_) {
        auto aliveWait = alive_;
        pendingInitWaiters_.push_back(
            [this, aliveWait, parentWindow, profileDir, initialUrl,
             onViewCreated, isPrivate, isCleanIncognito, customProfileName,
             attempt](bool initOk) {
              if (!aliveWait || !aliveWait->load() ||
                  !IsLiveParentWindow(parentWindow)) {
                if (onViewCreated) onViewCreated(nullptr);
                return;
              }
              if (initOk && environment_) {
                CreateBrowserViewImpl(parentWindow, profileDir, initialUrl,
                                      onViewCreated, isPrivate,
                                      isCleanIncognito, customProfileName,
                                      attempt);
              } else {
                RecoverAndRetryCreateView(parentWindow, profileDir, initialUrl,
                                          onViewCreated, isPrivate,
                                          isCleanIncognito, customProfileName,
                                          (std::max)(1, attempt + 1));
              }
            });
        return;
      }
      AppLogger::LogError(L"WebView2",
                          L"CreateBrowserView: environment_ is null; attempting recovery.");
      RecoverAndRetryCreateView(parentWindow, profileDir, initialUrl,
                                onViewCreated, isPrivate, isCleanIncognito,
                                customProfileName, (std::max)(1, attempt + 1));
      return;
    }

    // Check only the profile folder leaf name (not full user path!) and cast to unsigned char for ::tolower
    std::string pLeaf = profileDir.filename().string();
    for (auto &c : pLeaf)
      c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    bool effectiveClean = isCleanIncognito ||
        (pLeaf.find("cleanincognito") != std::string::npos ||
         pLeaf.find("clean_incognito") != std::string::npos ||
         pLeaf.find("onion") != std::string::npos);
    bool effectivePrivate = isPrivate || effectiveClean ||
        (pLeaf.find("private") != std::string::npos);
    bool effectivePrivateOrProxy = effectivePrivate || isProxyMode_;

    auto alive = alive_;
    auto onControllerCreated =
        [this, alive, parentWindow, profileDir, initialUrl, onViewCreated,
         isPrivate, isCleanIncognito, customProfileName, effectivePrivate,
         effectivePrivateOrProxy, attempt](
            HRESULT result, ICoreWebView2Controller *controller) -> HRESULT {
      if (!alive || !alive->load()) {
        if (controller)
          controller->Close();
        return S_OK;
      }
      if (SUCCEEDED(result) && controller) {
        ComPtr<ICoreWebView2Controller2> controller2;
        if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) &&
            controller2) {
          COREWEBVIEW2_COLOR defaultBg = IsInternalDarkSurfaceUrl(initialUrl)
              ? COREWEBVIEW2_COLOR{255, 30, 34, 45}
              : COREWEBVIEW2_COLOR{255, 255, 255, 255};
          controller2->put_DefaultBackgroundColor(defaultBg);
        }
        ComPtr<ICoreWebView2Controller3> controller3;
        if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller3))) &&
            controller3) {
          controller3->put_ShouldDetectMonitorScaleChanges(TRUE);
          controller3->put_BoundsMode(COREWEBVIEW2_BOUNDS_MODE_USE_RAW_PIXELS);
        }

        ComPtr<ICoreWebView2> webview;
        controller->get_CoreWebView2(&webview);
        if (webview) {
          ComPtr<ICoreWebView2_13> webview13;
          if (SUCCEEDED(webview.As(&webview13)) && webview13) {
            ComPtr<ICoreWebView2Profile> profile;
            if (SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
              std::filesystem::path dlDir =
                  DownloadManager::Instance().GetDefaultDownloadDir();
              if (!dlDir.empty()) {
                profile->put_DefaultDownloadFolderPath(dlDir.wstring().c_str());
              }
            }
          }
          ComPtr<ICoreWebView2Settings> settings;
          if (SUCCEEDED(webview->get_Settings(&settings)) && settings) {
            settings->put_IsBuiltInErrorPageEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(TRUE);
            settings->put_IsScriptEnabled(TRUE);
            settings->put_AreDevToolsEnabled(TRUE);

            ComPtr<ICoreWebView2Settings3> settings3;
            if (SUCCEEDED(settings.As(&settings3)) && settings3) {
              settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
            }

            ComPtr<ICoreWebView2Settings4> settings4;
            if (SUCCEEDED(settings.As(&settings4)) && settings4) {
              bool dbAutosave =
                  !DatabaseManager::Instance().IsOpen() ||
                  DatabaseManager::Instance().GetSetting("password_autosave",
                                                         "true") != "false";
              if (effectivePrivate || !dbAutosave) {
                settings4->put_IsPasswordAutosaveEnabled(FALSE);
                settings4->put_IsGeneralAutofillEnabled(FALSE);
              } else {
                settings4->put_IsPasswordAutosaveEnabled(TRUE);
                settings4->put_IsGeneralAutofillEnabled(TRUE);
              }
            }

            // Custom download UI (put_Handled(TRUE) + CloseDefaultDownloadDialog()) suppresses
            // Edge's SmartScreen "Keep/Delete" confirmation prompt; leaving reputation checking
            // enabled holds .exe/.msi operations in IN_PROGRESS at 100% and deletes the file on close.
            // Adenix handles executable warnings natively via IsPotentiallyDangerousExtension().
            ComPtr<ICoreWebView2Settings8> settings8;
            if (SUCCEEDED(settings.As(&settings8)) && settings8) {
              settings8->put_IsReputationCheckingRequired(FALSE);
            }
          }

          auto view = std::make_shared<WebView2BrowserView>(
              environment_, controller, webview);
          view->SetPrivateOrProxyContext(effectivePrivateOrProxy);
          view->SetProxyMode(isProxyMode_);
          view->SetEngineAlive(alive_);
          view->SetPopupWindow(initialUrl == L"__adenix_popup_deferred__");
          // Deleting profile is triggered only once when the owning CleanIncognito window closes,
          // never on single tab close (which would mark shared folder ERROR_DELETE_PENDING 0x8007012F).
          view->SetDeleteProfileOnClose(false);
          view->SetLowMemoryTarget(true);
          view->SetTrackingPreventionLevel(
              1); // Basic: protect against known trackers without breaking
                  // SSO/auth cookies
          view->SetNexaDownEnabled(view->IsNexaDownEnabled());
          view->SetWhatsAppBlurEnabled(view->IsWhatsAppBlurEnabled());
          std::filesystem::path activeDl =
              DownloadManager::Instance().GetDefaultDownloadDir();
          if (!activeDl.empty()) {
            view->SetDefaultDownloadFolderPath(activeDl.wstring());
          }
          if (onViewCreated)
            onViewCreated(view);
          if (view->GetCurrentUrl().empty() && !initialUrl.empty() &&
              initialUrl != L"__adenix_popup_deferred__") {
            view->Navigate(initialUrl);
          }
          return S_OK;
        }
      }
      wchar_t errBuf[260] = {};
      swprintf_s(errBuf,
                 L"CreateBrowserView controller creation failed (hr=0x%08X, controller=%p, attempt=%d, hwnd=%p, liveHwnd=%d, url=%s).",
                 static_cast<unsigned int>(result), static_cast<void*>(controller), attempt,
                 static_cast<void*>(parentWindow), IsLiveParentWindow(parentWindow) ? 1 : 0,
                 initialUrl.substr(0, 64).c_str());
      AppLogger::LogError(L"WebView2", errBuf);
      if (!IsLiveParentWindow(parentWindow)) {
        if (onViewCreated) onViewCreated(nullptr);
        return S_OK;
      }
      // If the browser environment is still healthy and not marked for process reset, do NOT nuke
      // environment_ or hijack primaryUserDataDir_ into Recovery_ over a transient controller abort (E_ABORT / 0x80040205).
      const bool isTransientCtrlAbort =
          (result == E_ABORT || result == static_cast<HRESULT>(0x80040205));
      if (isTransientCtrlAbort && environment_ && !needsEnvReset_.load()) {
        if (attempt == 0) {
          CreateBrowserViewImpl(parentWindow, profileDir, initialUrl,
                                onViewCreated, isPrivate, isCleanIncognito,
                                customProfileName, 1);
          return S_OK;
        }
        if (onViewCreated) onViewCreated(nullptr);
        return S_OK;
      }
      if (attempt < 2) {
        RecoverAndRetryCreateView(parentWindow, profileDir, initialUrl,
                                  onViewCreated, isPrivate, isCleanIncognito,
                                  customProfileName, attempt + 1);
        return S_OK;
      }
      if (onViewCreated)
        onViewCreated(nullptr);
      return S_OK;
    };

    ComPtr<ICoreWebView2Environment10> env10;
    // Only enable WebView2 InPrivate isolation for Clean Incognito / Tor (or explicit named isolated profile).
    // Standard Private mode ("Keep Login") shares the active profile cookies so Google/user logins stay active.
    if ((effectiveClean || !customProfileName.empty()) &&
        SUCCEEDED(environment_.As(&env10)) && env10) {
      ComPtr<ICoreWebView2ControllerOptions> options;
      if (SUCCEEDED(env10->CreateCoreWebView2ControllerOptions(&options)) &&
          options) {
        if (!customProfileName.empty()) {
          options->put_ProfileName(customProfileName.c_str());
        }
        options->put_IsInPrivateModeEnabled(effectiveClean ? TRUE : FALSE);
        HRESULT hr = env10->CreateCoreWebView2ControllerWithOptions(
            parentWindow, options.Get(),
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                onControllerCreated)
                .Get());
        if (SUCCEEDED(hr)) {
          return;
        }
      }
    }

    HRESULT hrCtrl = environment_->CreateCoreWebView2Controller(
        parentWindow,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            onControllerCreated)
            .Get());
    if (FAILED(hrCtrl)) {
      wchar_t syncBuf[160] = {};
      swprintf_s(syncBuf,
                 L"CreateCoreWebView2Controller synchronous failure (hr=0x%08X, attempt=%d).",
                 static_cast<unsigned int>(hrCtrl), attempt);
      AppLogger::LogError(L"WebView2", syncBuf);
      if (IsLiveParentWindow(parentWindow) && attempt < 2) {
        RecoverAndRetryCreateView(parentWindow, profileDir, initialUrl,
                                  onViewCreated, isPrivate, isCleanIncognito,
                                  customProfileName, attempt + 1);
      } else if (onViewCreated) {
        onViewCreated(nullptr);
      }
    }
  }

  std::shared_ptr<std::atomic<bool>> alive_ =
      std::make_shared<std::atomic<bool>>(true);
  std::thread anycastStartupThread_;
  std::filesystem::path userDataDir_;
  std::filesystem::path primaryUserDataDir_;
  std::wstring extraBrowserArgs_;
  std::wstring primaryBrowserArgs_;
  bool isInitializing_ = false;
  std::vector<std::function<void(bool)>> pendingInitWaiters_;
  std::function<void()> onBrowserProcessExited_;
  std::vector<std::filesystem::path> recoveryUserDataDirs_;
  std::atomic<int> recoverySeq_{0};
  std::atomic<bool> needsEnvReset_{false};
  EventRegistrationToken tokenNewBrowserVersion_{};
  EventRegistrationToken tokenBrowserProcessExited_{};
  std::filesystem::path nexaFetchExtPath_;
  std::filesystem::path waBlurExtPath_;
  ComPtr<ICoreWebView2Environment> environment_;
  std::wstring version_;
  bool isProxyMode_ = false;
};

std::unique_ptr<IBrowserEngineAdapter> CreateDefaultBrowserEngine() {
  return std::make_unique<WebView2BrowserEngineAdapter>();
}

} // namespace adenix
