#include "translate/page_translator.h"
#include "../utils/platform_utils.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <chrono>
#include <thread>
#endif

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <sstream>

namespace adenix::translate {

namespace {

std::wstring Utf8ToWideTr(const std::string &utf8) {
  return adenix::platform::Utf8ToWide(utf8);
}

std::string WideToUtf8Tr(const std::wstring &wide) {
  return adenix::platform::WideToUtf8(wide);
}

std::string UrlEncodeUtf8(const std::string &input) {
  static const char HEX[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(input.size() * 3);
  for (unsigned char c : input) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(HEX[(c >> 4) & 0x0F]);
      out.push_back(HEX[c & 0x0F]);
    }
  }
  return out;
}

std::wstring ToLowerWide(const std::wstring &s) {
  std::wstring out = s;
  for (wchar_t &c : out) {
    c = static_cast<wchar_t>(std::towlower(c));
  }
  return out;
}

void SkipWs(const std::wstring &s, size_t &pos) {
  while (pos < s.size() &&
         (s[pos] == L' ' || s[pos] == L'\t' || s[pos] == L'\r' || s[pos] == L'\n')) {
    ++pos;
  }
}

bool ParseHex4(const std::wstring &s, size_t pos, uint32_t &outVal) {
  if (pos + 4 > s.size()) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < 4; ++i) {
    wchar_t c = s[pos + i];
    v <<= 4;
    if (c >= L'0' && c <= L'9') v |= static_cast<uint32_t>(c - L'0');
    else if (c >= L'a' && c <= L'f') v |= static_cast<uint32_t>(c - L'a' + 10);
    else if (c >= L'A' && c <= L'F') v |= static_cast<uint32_t>(c - L'A' + 10);
    else return false;
  }
  outVal = v;
  return true;
}

bool ReadJsonStringAt(const std::wstring &s, size_t &pos, std::wstring &out) {
  SkipWs(s, pos);
  if (pos >= s.size() || s[pos] != L'"') return false;
  ++pos;
  out.clear();
  while (pos < s.size()) {
    wchar_t ch = s[pos++];
    if (ch == L'"') {
      return true;
    }
    if (ch == L'\\') {
      if (pos >= s.size()) return false;
      wchar_t esc = s[pos++];
      switch (esc) {
      case L'"': out.push_back(L'"'); break;
      case L'\\': out.push_back(L'\\'); break;
      case L'/': out.push_back(L'/'); break;
      case L'b': out.push_back(L'\b'); break;
      case L'f': out.push_back(L'\f'); break;
      case L'n': out.push_back(L'\n'); break;
      case L'r': out.push_back(L'\r'); break;
      case L't': out.push_back(L'\t'); break;
      case L'u': {
        uint32_t code = 0;
        if (!ParseHex4(s, pos, code)) return false;
        pos += 4;
#ifdef _WIN32
        out.push_back(static_cast<wchar_t>(code));
#else
        if (code >= 0xD800 && code <= 0xDBFF && pos + 6 <= s.size() &&
            s[pos] == L'\\' && s[pos + 1] == L'u') {
          uint32_t low = 0;
          if (ParseHex4(s, pos + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
            pos += 6;
            uint32_t cp = 0x10000 + (((code - 0xD800) << 10) | (low - 0xDC00));
            out.push_back(static_cast<wchar_t>(cp));
            break;
          }
        }
        out.push_back(static_cast<wchar_t>(code));
#endif
        break;
      }
      default:
        out.push_back(esc);
        break;
      }
    } else {
      out.push_back(ch);
    }
  }
  return false;
}

bool SkipJsonValue(const std::wstring &s, size_t &pos) {
  SkipWs(s, pos);
  if (pos >= s.size()) return false;
  wchar_t c = s[pos];
  if (c == L'"') {
    std::wstring dummy;
    return ReadJsonStringAt(s, pos, dummy);
  }
  if (c == L'{' || c == L'[') {
    wchar_t openCh = c;
    wchar_t closeCh = (c == L'{') ? L'}' : L']';
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    while (pos < s.size()) {
      wchar_t ch = s[pos++];
      if (esc) {
        esc = false;
        continue;
      }
      if (ch == L'\\' && inStr) {
        esc = true;
        continue;
      }
      if (ch == L'"') {
        inStr = !inStr;
        continue;
      }
      if (!inStr) {
        if (ch == openCh) ++depth;
        else if (ch == closeCh) {
          --depth;
          if (depth == 0) return true;
        }
      }
    }
    return false;
  }
  // Primitive (number, true, false, null) — MUST advance pos or fail to prevent infinite loops
  size_t startPos = pos;
  while (pos < s.size()) {
    wchar_t ch = s[pos];
    if (ch == L',' || ch == L'}' || ch == L']' ||
        ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') {
      break;
    }
    ++pos;
  }
  return pos > startPos;
}

std::wstring TrimBatchEdge(const std::wstring &s) {
  size_t start = 0;
  while (start < s.size() && (s[start] == L'\r' || s[start] == L'\n' || s[start] == L' ' || s[start] == L'\t')) {
    ++start;
  }
  size_t end = s.size();
  while (end > start && (s[end - 1] == L'\r' || s[end - 1] == L'\n' || s[end - 1] == L' ' || s[end - 1] == L'\t')) {
    --end;
  }
  return s.substr(start, end - start);
}

struct FoundMarker {
  size_t index = 0;
  size_t startPos = 0;
  size_t endPos = 0;
};

// Matches [[#123]] allowing optional spaces inside brackets that translators may insert.
std::vector<FoundMarker> FindNumericMarkers(const std::wstring &text) {
  std::vector<FoundMarker> markers;
  size_t i = 0;
  while (i < text.size()) {
    if (text[i] != L'[') {
      ++i;
      continue;
    }
    size_t p = i + 1;
    while (p < text.size() && text[p] == L' ') ++p;
    if (p >= text.size() || text[p] != L'[') {
      ++i;
      continue;
    }
    ++p;
    while (p < text.size() && text[p] == L' ') ++p;
    if (p >= text.size() || text[p] != L'#') {
      ++i;
      continue;
    }
    ++p;
    while (p < text.size() && text[p] == L' ') ++p;
    if (p >= text.size() || text[p] < L'0' || text[p] > L'9') {
      ++i;
      continue;
    }
    size_t idx = 0;
    size_t digits = 0;
    bool overflow = false;
    while (p < text.size() && text[p] >= L'0' && text[p] <= L'9') {
      if (digits >= 6) {
        overflow = true;
      } else {
        idx = idx * 10 + static_cast<size_t>(text[p] - L'0');
      }
      ++digits;
      ++p;
    }
    if (overflow) {
      ++i;
      continue;
    }
    while (p < text.size() && text[p] == L' ') ++p;
    if (p >= text.size() || text[p] != L']') {
      ++i;
      continue;
    }
    ++p;
    while (p < text.size() && text[p] == L' ') ++p;
    if (p >= text.size() || text[p] != L']') {
      ++i;
      continue;
    }
    ++p;
    markers.push_back({idx, i, p});
    i = p;
  }
  return markers;
}

#ifdef _WIN32
bool HttpPostGoogleTranslate(HINTERNET hConnect,
                             const std::wstring &targetLang,
                             const std::string &queryUtf8,
                             std::string &outBodyUtf8,
                             DWORD &outStatusCode,
                             std::wstring &outErr) {
  outBodyUtf8.clear();
  outStatusCode = 0;
  outErr.clear();

  std::string tlUtf8 = WideToUtf8Tr(targetLang);
  std::wstring path = L"/translate_a/single?client=gtx&sl=auto&tl=" +
                      Utf8ToWideTr(UrlEncodeUtf8(tlUtf8)) + L"&dt=t&dj=1";

  HINTERNET hRequest = WinHttpOpenRequest(
      hConnect, L"POST", path.c_str(), nullptr,
      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
      WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH);
  if (!hRequest) {
    outErr = L"WinHttpOpenRequest failed";
    return false;
  }

  DWORD redirectOption = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
  WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectOption, sizeof(redirectOption));

  std::string formBody = "q=" + UrlEncodeUtf8(queryUtf8);
  const wchar_t *headers = L"Content-Type: application/x-www-form-urlencoded; charset=utf-8\r\n"
                           L"Accept: application/json\r\n";

  BOOL sent = WinHttpSendRequest(
      hRequest, headers, static_cast<DWORD>(-1),
      const_cast<char *>(formBody.data()),
      static_cast<DWORD>(formBody.size()),
      static_cast<DWORD>(formBody.size()), 0);

  if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
    outErr = L"WinHttp request/response failed";
    WinHttpCloseHandle(hRequest);
    return false;
  }

  DWORD statusSize = sizeof(outStatusCode);
  WinHttpQueryHeaders(hRequest,
                      WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &outStatusCode, &statusSize,
                      WINHTTP_NO_HEADER_INDEX);

  constexpr size_t kMaxTranslateResponseBytes = 2 * 1024 * 1024;
  DWORD bytesAvail = 0;
  char buf[4096];
  while (WinHttpQueryDataAvailable(hRequest, &bytesAvail) && bytesAvail > 0) {
    DWORD toRead = (std::min)(bytesAvail, static_cast<DWORD>(sizeof(buf)));
    DWORD bytesRead = 0;
    if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead) || bytesRead == 0) {
      break;
    }
    if (outBodyUtf8.size() + bytesRead > kMaxTranslateResponseBytes) {
      WinHttpCloseHandle(hRequest);
      outBodyUtf8.clear();
      outErr = L"Translation response exceeded 2 MB safety limit";
      return false;
    }
    outBodyUtf8.append(buf, bytesRead);
  }

  WinHttpCloseHandle(hRequest);
  if (outStatusCode != 200) {
    outErr = L"HTTP status " + std::to_wstring(outStatusCode);
    return false;
  }
  return !outBodyUtf8.empty();
}

bool TranslateSingleItem(HINTERNET hConnect,
                         const std::wstring &targetLang,
                         const std::wstring &text,
                         std::wstring &outTranslated,
                         std::wstring &outDetectedLang,
                         std::wstring &outErr) {
  std::string bodyUtf8;
  DWORD status = 0;
  std::string qUtf8 = WideToUtf8Tr(text);
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (HttpPostGoogleTranslate(hConnect, targetLang, qUtf8, bodyUtf8, status, outErr)) {
      std::wstring parsed;
      std::wstring src;
      if (ParseGoogleTranslateDj1Response(bodyUtf8, src, parsed)) {
        if (!src.empty()) outDetectedLang = src;
        outTranslated = TrimBatchEdge(parsed);
        return true;
      }
      outErr = L"Failed to parse response";
      return false;
    }
    if (status == 429 || status == 503 || status == 0) {
      Sleep(250);
    } else {
      break;
    }
  }
  return false;
}
#else
std::string DecodeChunkedBody(const std::string &raw) {
  std::string out;
  size_t pos = 0;
  while (pos < raw.size()) {
    size_t lineEnd = raw.find("\r\n", pos);
    if (lineEnd == std::string::npos) break;
    std::string sizeHex = raw.substr(pos, lineEnd - pos);
    size_t semi = sizeHex.find(';');
    if (semi != std::string::npos) sizeHex.resize(semi);
    size_t chunkLen = 0;
    try {
      chunkLen = std::stoul(sizeHex, nullptr, 16);
    } catch (...) {
      break;
    }
    pos = lineEnd + 2;
    if (chunkLen == 0) break;
    if (pos + chunkLen > raw.size()) {
      out.append(raw.data() + pos, raw.size() - pos);
      break;
    }
    out.append(raw.data() + pos, chunkLen);
    pos += chunkLen;
    if (pos + 2 <= raw.size() && raw[pos] == '\r' && raw[pos + 1] == '\n') {
      pos += 2;
    }
  }
  return out;
}

bool HttpPostGoogleTranslateLinux(const std::wstring &targetLang,
                                  const std::string &queryUtf8,
                                  std::string &outBodyUtf8,
                                  int &outStatusCode,
                                  std::wstring &outErr) {
  outBodyUtf8.clear();
  outStatusCode = 0;
  outErr.clear();

  const char *host = "translate.googleapis.com";
  struct addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = nullptr;
  if (::getaddrinfo(host, "443", &hints, &res) != 0 || !res) {
    outErr = L"DNS resolution failed";
    return false;
  }

  int sock = -1;
  for (struct addrinfo *p = res; p != nullptr; p = p->ai_next) {
    sock = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (sock < 0) continue;
    timeval tv{8, 0};
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (::connect(sock, p->ai_addr, p->ai_addrlen) == 0) {
      break;
    }
    ::close(sock);
    sock = -1;
  }
  ::freeaddrinfo(res);
  if (sock < 0) {
    outErr = L"TCP connect failed";
    return false;
  }

  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) {
    ::close(sock);
    outErr = L"SSL_CTX_new failed";
    return false;
  }
  SSL_CTX_set_default_verify_paths(ctx);
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);

  SSL *ssl = SSL_new(ctx);
  if (!ssl) {
    SSL_CTX_free(ctx);
    ::close(sock);
    outErr = L"SSL_new failed";
    return false;
  }
  SSL_set_fd(ssl, sock);
  SSL_set_tlsext_host_name(ssl, host);
  SSL_set1_host(ssl, host);
  if (SSL_connect(ssl) != 1 || SSL_get_verify_result(ssl) != X509_V_OK) {
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ::close(sock);
    outErr = L"TLS handshake/certificate verification failed";
    return false;
  }

  std::string tlUtf8 = WideToUtf8Tr(targetLang);
  std::string path = "/translate_a/single?client=gtx&sl=auto&tl=" +
                     UrlEncodeUtf8(tlUtf8) + "&dt=t&dj=1";
  std::string formBody = "q=" + UrlEncodeUtf8(queryUtf8);

  std::ostringstream req;
  req << "POST " << path << " HTTP/1.1\r\n"
      << "Host: " << host << "\r\n"
      << "User-Agent: Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36\r\n"
      << "Content-Type: application/x-www-form-urlencoded; charset=utf-8\r\n"
      << "Accept: application/json\r\n"
      << "Content-Length: " << formBody.size() << "\r\n"
      << "Connection: close\r\n\r\n"
      << formBody;

  std::string reqStr = req.str();
  size_t totalWritten = 0;
  while (totalWritten < reqStr.size()) {
    int n = SSL_write(ssl, reqStr.data() + totalWritten,
                      static_cast<int>(reqStr.size() - totalWritten));
    if (n <= 0) break;
    totalWritten += static_cast<size_t>(n);
  }

  std::string rawResp;
  char buf[4096];
  while (true) {
    int n = SSL_read(ssl, buf, sizeof(buf));
    if (n <= 0) break;
    rawResp.append(buf, static_cast<size_t>(n));
    if (rawResp.size() > 2 * 1024 * 1024) break;
  }

  SSL_shutdown(ssl);
  SSL_free(ssl);
  SSL_CTX_free(ctx);
  ::close(sock);

  size_t hdrEnd = rawResp.find("\r\n\r\n");
  if (hdrEnd == std::string::npos) {
    outErr = L"Invalid HTTP response";
    return false;
  }

  std::string headers = rawResp.substr(0, hdrEnd);
  std::string body = rawResp.substr(hdrEnd + 4);

  // Parse status code from first line: HTTP/1.1 200 OK
  size_t sp1 = headers.find(' ');
  if (sp1 != std::string::npos) {
    try {
      outStatusCode = std::stoi(headers.substr(sp1 + 1));
    } catch (...) {
      outStatusCode = 0;
    }
  }

  std::string lowerHdr = headers;
  std::transform(lowerHdr.begin(), lowerHdr.end(), lowerHdr.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (lowerHdr.find("transfer-encoding: chunked") != std::string::npos) {
    outBodyUtf8 = DecodeChunkedBody(body);
  } else {
    outBodyUtf8 = std::move(body);
  }

  if (outStatusCode != 200) {
    outErr = L"HTTP status " + std::to_wstring(outStatusCode);
    return false;
  }
  return !outBodyUtf8.empty();
}

bool TranslateSingleItemLinux(const std::wstring &targetLang,
                              const std::wstring &text,
                              std::wstring &outTranslated,
                              std::wstring &outDetectedLang,
                              std::wstring &outErr) {
  std::string bodyUtf8;
  int status = 0;
  std::string qUtf8 = WideToUtf8Tr(text);
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (HttpPostGoogleTranslateLinux(targetLang, qUtf8, bodyUtf8, status, outErr)) {
      std::wstring parsed;
      std::wstring src;
      if (ParseGoogleTranslateDj1Response(bodyUtf8, src, parsed)) {
        if (!src.empty()) outDetectedLang = src;
        outTranslated = TrimBatchEdge(parsed);
        return true;
      }
      outErr = L"Failed to parse response";
      return false;
    }
    if (status == 429 || status == 503 || status == 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    } else {
      break;
    }
  }
  return false;
}
#endif

} // namespace

std::wstring GetLanguageDisplayName(const std::wstring &code, bool isIndonesian) {
  std::wstring low = ToLowerWide(code);
  if (low == L"id") return L"Bahasa Indonesia";
  if (low == L"en") return L"English";
  if (low == L"ja") return isIndonesian ? L"日本語 (Jepang)" : L"日本語 (Japanese)";
  if (low == L"zh-cn" || low == L"zh") return isIndonesian ? L"中文 (Mandarin)" : L"中文 (Chinese)";
  if (low == L"zh-tw") return L"繁體中文";
  if (low == L"ar") return isIndonesian ? L"العربية (Arab)" : L"العربية (Arabic)";
  if (low == L"es") return isIndonesian ? L"Español (Spanyol)" : L"Español (Spanish)";
  if (low == L"ko") return isIndonesian ? L"한국어 (Korea)" : L"한국어 (Korean)";
  if (low == L"fr") return isIndonesian ? L"Français (Prancis)" : L"Français (French)";
  if (low == L"de") return isIndonesian ? L"Deutsch (Jerman)" : L"Deutsch (German)";
  if (low == L"ru") return isIndonesian ? L"Русский (Rusia)" : L"Русский (Russian)";
  if (low.empty()) return L"Bahasa Indonesia";
  return code;
}

bool IsLanguageMatch(const std::wstring &pageLang, const std::wstring &targetLang) {
  std::wstring p = ToLowerWide(pageLang);
  std::wstring t = ToLowerWide(targetLang);
  if (p.empty() || t.empty()) return false;
  if (p == t) return true;

  auto baseLang = [](const std::wstring &tag) -> std::wstring {
    size_t dash = tag.find_first_of(L"-_");
    return (dash == std::wstring::npos) ? tag : tag.substr(0, dash);
  };

  std::wstring pb = baseLang(p);
  std::wstring tb = baseLang(t);
  if (pb == tb) {
    // Distinguish zh-tw / zh-hk / zh-hant from zh-cn / zh-hans when both specify region/script
    if (pb == L"zh") {
      bool pTrad = (p.find(L"tw") != std::wstring::npos || p.find(L"hk") != std::wstring::npos ||
                    p.find(L"hant") != std::wstring::npos);
      bool tTrad = (t.find(L"tw") != std::wstring::npos || t.find(L"hk") != std::wstring::npos ||
                    t.find(L"hant") != std::wstring::npos);
      return pTrad == tTrad;
    }
    return true;
  }
  return false;
}

std::wstring EscapeJsonWide(const std::wstring &str) {
  std::wstring out;
  out.reserve(str.size() + 16);
  for (wchar_t c : str) {
    switch (c) {
    case L'"': out += L"\\\""; break;
    case L'\\': out += L"\\\\"; break;
    case L'\b': out += L"\\b"; break;
    case L'\f': out += L"\\f"; break;
    case L'\n': out += L"\\n"; break;
    case L'\r': out += L"\\r"; break;
    case L'\t': out += L"\\t"; break;
    default:
      if (static_cast<unsigned int>(c) < 0x20u) {
        wchar_t buf[8];
        swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"\\u%04x", static_cast<unsigned int>(c));
        out += buf;
      } else {
        out.push_back(c);
      }
      break;
    }
  }
  return out;
}

std::vector<std::wstring> ParseJsonStringArray(const std::wstring &jsonArray) {
  std::vector<std::wstring> result;
  size_t pos = 0;
  SkipWs(jsonArray, pos);
  if (pos >= jsonArray.size() || jsonArray[pos] != L'[') return result;
  ++pos;
  SkipWs(jsonArray, pos);
  if (pos < jsonArray.size() && jsonArray[pos] == L']') return result;

  while (pos < jsonArray.size()) {
    SkipWs(jsonArray, pos);
    if (pos < jsonArray.size() && jsonArray[pos] == L'"') {
      std::wstring item;
      if (!ReadJsonStringAt(jsonArray, pos, item)) break;
      result.push_back(std::move(item));
    } else {
      if (!SkipJsonValue(jsonArray, pos)) break;
      result.push_back(L"");
    }
    SkipWs(jsonArray, pos);
    if (pos < jsonArray.size() && jsonArray[pos] == L',') {
      ++pos;
    } else {
      break;
    }
  }
  return result;
}

bool ParseExtractResponse(const std::wstring &resultJson,
                          uint64_t &outGen,
                          std::wstring &outPageLang,
                          std::vector<std::wstring> &outTexts) {
  outGen = 0;
  outPageLang.clear();
  outTexts.clear();

  size_t pos = 0;
  SkipWs(resultJson, pos);
  if (pos >= resultJson.size() || resultJson[pos] != L'{') return false;
  ++pos;

  bool hasOk = false;
  bool okVal = false;

  while (pos < resultJson.size()) {
    SkipWs(resultJson, pos);
    if (pos < resultJson.size() && resultJson[pos] == L'}') break;

    std::wstring key;
    if (!ReadJsonStringAt(resultJson, pos, key)) return false;
    SkipWs(resultJson, pos);
    if (pos >= resultJson.size() || resultJson[pos] != L':') return false;
    ++pos;
    SkipWs(resultJson, pos);

    if (key == L"ok") {
      hasOk = true;
      if (resultJson.compare(pos, 4, L"true") == 0) {
        okVal = true;
        pos += 4;
      } else if (resultJson.compare(pos, 5, L"false") == 0) {
        okVal = false;
        pos += 5;
      } else {
        if (!SkipJsonValue(resultJson, pos)) return false;
      }
    } else if (key == L"gen") {
      if (pos < resultJson.size() && resultJson[pos] >= L'0' && resultJson[pos] <= L'9') {
        uint64_t g = 0;
        while (pos < resultJson.size() && resultJson[pos] >= L'0' && resultJson[pos] <= L'9') {
          g = g * 10 + static_cast<uint64_t>(resultJson[pos] - L'0');
          ++pos;
        }
        outGen = g;
      } else {
        if (!SkipJsonValue(resultJson, pos)) return false;
      }
    } else if (key == L"pageLang") {
      if (!ReadJsonStringAt(resultJson, pos, outPageLang)) return false;
    } else if (key == L"texts") {
      size_t arrStart = pos;
      if (!SkipJsonValue(resultJson, pos)) return false;
      outTexts = ParseJsonStringArray(resultJson.substr(arrStart, pos - arrStart));
    } else {
      if (!SkipJsonValue(resultJson, pos)) return false;
    }

    SkipWs(resultJson, pos);
    if (pos < resultJson.size() && resultJson[pos] == L',') {
      ++pos;
    } else {
      break;
    }
  }

  return hasOk && okVal;
}

bool ParseGoogleTranslateDj1Response(const std::string &jsonUtf8,
                                     std::wstring &outDetectedLang,
                                     std::wstring &outTranslatedText) {
  outDetectedLang.clear();
  outTranslatedText.clear();
  std::wstring wjson = Utf8ToWideTr(jsonUtf8);
  if (wjson.empty()) return false;

  size_t pos = 0;
  SkipWs(wjson, pos);
  if (pos >= wjson.size() || wjson[pos] != L'{') return false;
  ++pos;

  bool foundSentences = false;

  while (pos < wjson.size()) {
    SkipWs(wjson, pos);
    if (pos < wjson.size() && wjson[pos] == L'}') break;

    std::wstring key;
    if (!ReadJsonStringAt(wjson, pos, key)) return false;
    SkipWs(wjson, pos);
    if (pos >= wjson.size() || wjson[pos] != L':') return false;
    ++pos;
    SkipWs(wjson, pos);

    if (key == L"src") {
      if (pos < wjson.size() && wjson[pos] == L'"') {
        if (!ReadJsonStringAt(wjson, pos, outDetectedLang)) return false;
      } else {
        if (!SkipJsonValue(wjson, pos)) return false;
      }
    } else if (key == L"sentences" && pos < wjson.size() && wjson[pos] == L'[') {
      foundSentences = true;
      ++pos;
      SkipWs(wjson, pos);
      while (pos < wjson.size() && wjson[pos] != L']') {
        SkipWs(wjson, pos);
        if (pos < wjson.size() && wjson[pos] == L'{') {
          ++pos;
          while (pos < wjson.size()) {
            SkipWs(wjson, pos);
            if (pos < wjson.size() && wjson[pos] == L'}') {
              ++pos;
              break;
            }
            std::wstring sKey;
            if (!ReadJsonStringAt(wjson, pos, sKey)) return false;
            SkipWs(wjson, pos);
            if (pos >= wjson.size() || wjson[pos] != L':') return false;
            ++pos;
            SkipWs(wjson, pos);
            if (sKey == L"trans" && pos < wjson.size() && wjson[pos] == L'"') {
              std::wstring chunk;
              if (!ReadJsonStringAt(wjson, pos, chunk)) return false;
              outTranslatedText += chunk;
            } else {
              if (!SkipJsonValue(wjson, pos)) return false;
            }
            SkipWs(wjson, pos);
            if (pos < wjson.size() && wjson[pos] == L',') ++pos;
          }
        } else {
          if (!SkipJsonValue(wjson, pos)) return false;
        }
        SkipWs(wjson, pos);
        if (pos < wjson.size() && wjson[pos] == L',') {
          ++pos;
        } else if (pos < wjson.size() && wjson[pos] == L']') {
          break;
        } else {
          return false;
        }
      }
      if (pos < wjson.size() && wjson[pos] == L']') ++pos;
    } else {
      if (!SkipJsonValue(wjson, pos)) return false;
    }

    SkipWs(wjson, pos);
    if (pos < wjson.size() && wjson[pos] == L',') {
      ++pos;
    } else {
      break;
    }
  }

  return foundSentences;
}

std::vector<std::wstring> SplitBatchTranslation(const std::wstring &fullTranslated,
                                                size_t expectedCount) {
  if (expectedCount == 0) return {};
  if (expectedCount == 1) {
    return {TrimBatchEdge(fullTranslated)};
  }

  std::vector<FoundMarker> rawMarkers = FindNumericMarkers(fullTranslated);
  // Expect markers 0 .. expectedCount - 2 in strictly ascending order
  size_t neededMarkers = expectedCount - 1;
  std::vector<FoundMarker> ordered;
  ordered.reserve(neededMarkers);
  size_t nextWanted = 0;
  for (const auto &m : rawMarkers) {
    if (m.index == nextWanted) {
      ordered.push_back(m);
      ++nextWanted;
      if (nextWanted == neededMarkers) break;
    }
  }

  if (ordered.size() == neededMarkers) {
    std::vector<std::wstring> parts;
    parts.reserve(expectedCount);
    size_t prevEnd = 0;
    for (size_t i = 0; i < neededMarkers; ++i) {
      parts.push_back(TrimBatchEdge(fullTranslated.substr(prevEnd, ordered[i].startPos - prevEnd)));
      prevEnd = ordered[i].endPos;
    }
    parts.push_back(TrimBatchEdge(fullTranslated.substr(prevEnd)));
    return parts;
  }

  // Fallback: if exact line count matches expectedCount without blank lines
  std::vector<std::wstring> lines;
  size_t lineStart = 0;
  for (size_t i = 0; i <= fullTranslated.size(); ++i) {
    if (i == fullTranslated.size() || fullTranslated[i] == L'\n') {
      std::wstring line = TrimBatchEdge(fullTranslated.substr(lineStart, i - lineStart));
      if (!line.empty()) lines.push_back(std::move(line));
      lineStart = i + 1;
    }
  }
  if (lines.size() == expectedCount) {
    return lines;
  }

  return {};
}

std::vector<std::vector<std::pair<int, std::wstring>>> CreateBatches(
    const std::vector<TranslateSegment> &segments,
    size_t maxItems,
    size_t maxChars) {
  std::vector<std::vector<std::pair<int, std::wstring>>> batches;
  std::vector<std::pair<int, std::wstring>> cur;
  size_t curChars = 0;

  for (const auto &seg : segments) {
    if (seg.text.empty()) continue;
    size_t addedChars = seg.text.size() + 10;
    if (!cur.empty() && (cur.size() >= maxItems || curChars + addedChars > maxChars)) {
      batches.push_back(std::move(cur));
      cur.clear();
      curChars = 0;
    }
    cur.emplace_back(seg.id, seg.text);
    curChars += addedChars;
  }
  if (!cur.empty()) {
    batches.push_back(std::move(cur));
  }
  return batches;
}

TranslateBatchResult TranslateBatchViaWinHttp(
    const std::vector<std::pair<int, std::wstring>> &batch,
    const std::wstring &targetLang,
    bool blockDirectInTorMode) {
  TranslateBatchResult res;
  if (batch.empty()) {
    res.success = true;
    return res;
  }
  if (blockDirectInTorMode) {
    res.errorMessage = L"Translation blocked in Tor mode to prevent direct clearnet IP leaks";
    return res;
  }

#ifdef _WIN32
  HINTERNET hSession = WinHttpOpen(
      L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
      WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME,
      WINHTTP_NO_PROXY_BYPASS, 0);
  if (!hSession) {
    res.errorMessage = L"WinHttpOpen failed";
    return res;
  }

  WinHttpSetTimeouts(hSession, 5000, 5000, 8000, 15000);
  HINTERNET hConnect = WinHttpConnect(hSession, L"translate.googleapis.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  if (!hConnect) {
    WinHttpCloseHandle(hSession);
    res.errorMessage = L"WinHttpConnect failed";
    return res;
  }

  if (batch.size() == 1) {
    std::wstring translated;
    if (TranslateSingleItem(hConnect, targetLang, batch[0].second, translated,
                            res.detectedSourceLang, res.errorMessage)) {
      res.items.emplace_back(batch[0].first, translated);
      res.success = true;
    }
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
  }

  std::wstring joined;
  for (size_t i = 0; i < batch.size(); ++i) {
    if (i > 0) {
      joined += L"\n[[#" + std::to_wstring(i - 1) + L"]]\n";
    }
    joined += batch[i].second;
  }

  std::string bodyUtf8;
  DWORD status = 0;
  std::string qUtf8 = WideToUtf8Tr(joined);
  bool httpOk = false;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (HttpPostGoogleTranslate(hConnect, targetLang, qUtf8, bodyUtf8, status, res.errorMessage)) {
      httpOk = true;
      break;
    }
    if (status == 429 || status == 503 || status == 0) {
      Sleep(250);
    } else {
      break;
    }
  }

  if (httpOk) {
    std::wstring fullTranslated;
    if (ParseGoogleTranslateDj1Response(bodyUtf8, res.detectedSourceLang, fullTranslated)) {
      std::vector<std::wstring> parts = SplitBatchTranslation(fullTranslated, batch.size());
      if (parts.size() == batch.size()) {
        for (size_t i = 0; i < batch.size(); ++i) {
          if (!parts[i].empty()) {
            res.items.emplace_back(batch[i].first, parts[i]);
          }
        }
        res.success = !res.items.empty();
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return res;
      }
    }
  }

  size_t okCount = 0;
  for (const auto &entry : batch) {
    std::wstring translated;
    std::wstring srcLang;
    std::wstring itemErr;
    if (TranslateSingleItem(hConnect, targetLang, entry.second, translated, srcLang, itemErr)) {
      if (res.detectedSourceLang.empty() && !srcLang.empty()) {
        res.detectedSourceLang = srcLang;
      }
      if (!translated.empty()) {
        res.items.emplace_back(entry.first, translated);
        ++okCount;
      }
    } else if (res.errorMessage.empty()) {
      res.errorMessage = itemErr;
    }
  }
  res.success = (okCount > 0);

  WinHttpCloseHandle(hConnect);
  WinHttpCloseHandle(hSession);
  return res;
#else
  if (batch.size() == 1) {
    std::wstring translated;
    if (TranslateSingleItemLinux(targetLang, batch[0].second, translated,
                                 res.detectedSourceLang, res.errorMessage)) {
      res.items.emplace_back(batch[0].first, translated);
      res.success = true;
    }
    return res;
  }

  std::wstring joined;
  for (size_t i = 0; i < batch.size(); ++i) {
    if (i > 0) {
      joined += L"\n[[#" + std::to_wstring(i - 1) + L"]]\n";
    }
    joined += batch[i].second;
  }

  std::string bodyUtf8;
  int status = 0;
  std::string qUtf8 = WideToUtf8Tr(joined);
  bool httpOk = false;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (HttpPostGoogleTranslateLinux(targetLang, qUtf8, bodyUtf8, status, res.errorMessage)) {
      httpOk = true;
      break;
    }
    if (status == 429 || status == 503 || status == 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    } else {
      break;
    }
  }

  if (httpOk) {
    std::wstring fullTranslated;
    if (ParseGoogleTranslateDj1Response(bodyUtf8, res.detectedSourceLang, fullTranslated)) {
      std::vector<std::wstring> parts = SplitBatchTranslation(fullTranslated, batch.size());
      if (parts.size() == batch.size()) {
        for (size_t i = 0; i < batch.size(); ++i) {
          if (!parts[i].empty()) {
            res.items.emplace_back(batch[i].first, parts[i]);
          }
        }
        res.success = !res.items.empty();
        return res;
      }
    }
  }

  size_t okCount = 0;
  for (const auto &entry : batch) {
    std::wstring translated;
    std::wstring srcLang;
    std::wstring itemErr;
    if (TranslateSingleItemLinux(targetLang, entry.second, translated, srcLang, itemErr)) {
      if (res.detectedSourceLang.empty() && !srcLang.empty()) {
        res.detectedSourceLang = srcLang;
      }
      if (!translated.empty()) {
        res.items.emplace_back(entry.first, translated);
        ++okCount;
      }
    } else if (res.errorMessage.empty()) {
      res.errorMessage = itemErr;
    }
  }
  res.success = (okCount > 0);
  return res;
#endif
}

std::wstring BuildExtractAndBannerScript(uint64_t gen,
                                         const std::wstring &targetLang,
                                         const std::wstring &nonce,
                                         bool isIndonesian) {
  std::wostringstream oss;
  oss << LR"JS((function() {
  const gen = )JS" << gen << LR"JS(;
  const targetLang = ")JS" << EscapeJsonWide(targetLang) << LR"JS(";
  const nonce = ")JS" << EscapeJsonWide(nonce) << LR"JS(";
  const isIndo = )JS" << (isIndonesian ? L"true" : L"false") << LR"JS(;

  if (!document.body) return { ok: false, reason: 'no_body' };

  const prev = window.__adenixTr;
  const origMap = (prev && prev.origMap) ? prev.origMap : new WeakMap();
  const origPhMap = (prev && prev.origPhMap) ? prev.origPhMap : new WeakMap();
  const hasOrigTitle = (prev && prev.hasOrigTitle) ? true : false;
  const origTitle = hasOrigTitle ? prev.origTitle : document.title;

  if (prev && prev.observer) {
    try { prev.observer.disconnect(); } catch (e) {}
  }

  const state = {
    gen: gen,
    targetLang: targetLang,
    isIndo: isIndo,
    active: false,
    applying: false,
    origMap: origMap,
    origPhMap: origPhMap,
    hasOrigTitle: true,
    origTitle: origTitle,
    entries: [],
    dynamicPasses: 0,
    observer: null
  };
  window.__adenixTr = state;

  const IGNORE = new Set([
    'SCRIPT','STYLE','NOSCRIPT','CODE','PRE','TEXTAREA','INPUT','SELECT','OPTION',
    'SVG','CANVAS','VIDEO','AUDIO','KBD','SAMP','VAR','MATH','IFRAME','TEMPLATE'
  ]);
  const LETTER_RE = /\p{L}/u;

  function isIgnoredEl(el) {
    if (!el || el.nodeType !== 1) return false;
    if (el.id === '__adenix_tr_banner') return true;
    if (IGNORE.has(el.tagName)) return true;
    if (el.isContentEditable) return true;
    if (el.getAttribute) {
      const tr = el.getAttribute('translate');
      if (tr === 'no' || tr === 'false') return true;
      const ce = el.getAttribute('contenteditable');
      if (ce === 'true' || ce === '') return true;
    }
    if (el.classList && el.classList.contains('notranslate')) return true;
    return false;
  }

  const texts = [];

  // Title entry
  if (origTitle && LETTER_RE.test(origTitle)) {
    state.entries.push({ type: 'title', orig: origTitle });
    texts.push(origTitle.trim());
  }

  function collectFrom(node) {
    if (!node) return;
    if (node.nodeType === 1) {
      const el = node;
      if (el.id === '__adenix_tr_banner') return;
      if ((el.tagName === 'INPUT' || el.tagName === 'TEXTAREA') && el.placeholder) {
        if (!el.closest || !el.closest('.notranslate,[translate="no"]')) {
          const origPh = origPhMap.has(el) ? origPhMap.get(el) : el.placeholder;
          const cleanPh = origPh.replace(/[\r\n\t]+/g, ' ').trim();
          if (cleanPh && LETTER_RE.test(cleanPh)) {
            origPhMap.set(el, origPh);
            state.entries.push({ type: 'placeholder', node: el, orig: origPh });
            texts.push(cleanPh);
          }
        }
      }
      if (isIgnoredEl(el)) return;
      if (el.shadowRoot) collectFrom(el.shadowRoot);
      for (let c = el.firstChild; c; c = c.nextSibling) {
        collectFrom(c);
      }
    } else if (node.nodeType === 11) {
      for (let c = node.firstChild; c; c = c.nextSibling) {
        collectFrom(c);
      }
    } else if (node.nodeType === 3) {
      const orig = origMap.has(node) ? origMap.get(node) : node.nodeValue;
      if (!orig) return;
      const m = orig.match(/^(\s*)([\s\S]*?)(\s*)$/);
      if (!m || !m[2]) return;
      const cleanCore = m[2].replace(/[\r\n\t]+/g, ' ').replace(/ {2,}/g, ' ').trim();
      if (!cleanCore || !LETTER_RE.test(cleanCore)) return;
      origMap.set(node, orig);
      state.entries.push({ type: 'text', node: node, lead: m[1], trail: m[3], orig: orig });
      texts.push(cleanCore);
    }
  }

  collectFrom(document.body);

  // Create or update Trusted-Types-safe floating banner (DOM APIs only)
  let banner = document.getElementById('__adenix_tr_banner');
  let txtSpan = document.getElementById('__adenix_tr_txt');
  let restoreBtn = document.getElementById('__adenix_tr_btn');
  let closeBtn = document.getElementById('__adenix_tr_cls');

  if (!banner) {
    banner = document.createElement('div');
    banner.id = '__adenix_tr_banner';
    banner.setAttribute('translate', 'no');
    banner.className = 'notranslate';
    banner.style.cssText = 'position:fixed;top:12px;right:16px;z-index:2147483647;background:#0f172a;color:#f8fafc;padding:8px 14px;border-radius:24px;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;font-size:13px;display:flex;align-items:center;gap:10px;box-shadow:0 8px 32px rgba(0,0,0,0.42);border:1px solid #00d2ff;';

    txtSpan = document.createElement('span');
    txtSpan.id = '__adenix_tr_txt';

    restoreBtn = document.createElement('button');
    restoreBtn.id = '__adenix_tr_btn';
    restoreBtn.type = 'button';
    restoreBtn.style.cssText = 'background:#0284c7;color:#fff;border:none;padding:4px 12px;border-radius:12px;cursor:pointer;font-size:12px;font-weight:600;display:none;';

    closeBtn = document.createElement('button');
    closeBtn.id = '__adenix_tr_cls';
    closeBtn.type = 'button';
    closeBtn.textContent = '\u2715';
    closeBtn.style.cssText = 'background:transparent;color:#94a3b8;border:none;cursor:pointer;font-size:15px;line-height:1;padding:2px 4px;';

    banner.appendChild(txtSpan);
    banner.appendChild(restoreBtn);
    banner.appendChild(closeBtn);
    document.body.appendChild(banner);
  } else {
    banner.style.display = 'flex';
  }

  txtSpan.textContent = isIndo ? '\uD83C\uDF10 Menerjemahkan halaman...' : '\uD83C\uDF10 Translating page...';
  restoreBtn.textContent = isIndo ? 'Tampilkan Asli' : 'Show Original';
  restoreBtn.style.display = 'none';

  restoreBtn.onclick = function() {
    const st = window.__adenixTr;
    if (st) {
      st.active = false;
      st.applying = true;
      st.gen = st.gen + 1;
      if (st.observer) {
        try { st.observer.disconnect(); } catch (e) {}
        st.observer = null;
      }
      if (st.hasOrigTitle) document.title = st.origTitle;
      for (let i = 0; i < st.entries.length; i++) {
        const it = st.entries[i];
        if (!it) continue;
        if (it.type === 'text' && it.node) it.node.nodeValue = it.orig;
        else if (it.type === 'placeholder' && it.node) it.node.placeholder = it.orig;
      }
      st.applying = false;
    }
    const b = document.getElementById('__adenix_tr_banner');
    if (b) b.remove();
    if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
      window.chrome.webview.postMessage(JSON.stringify({ action: 'pageTranslationRestored', nonce: nonce }));
    }
  };

  closeBtn.onclick = function() {
    banner.style.display = 'none';
  };

  const pageLang = (document.documentElement.lang ||
    (document.querySelector('meta[http-equiv="content-language"]') || {}).content || '').trim();

  return {
    ok: true,
    gen: gen,
    pageLang: pageLang,
    texts: texts
  };
})())JS";
  return oss.str();
}

std::wstring BuildApplyBatchScript(
    uint64_t gen,
    const std::vector<std::pair<int, std::wstring>> &items) {
  std::wostringstream oss;
  oss << LR"JS((function() {
  const st = window.__adenixTr;
  if (!st || st.gen !== )JS" << gen << LR"JS() return;
  const pairs = [)JS";
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) oss << L",";
    oss << L"[" << items[i].first << L",\"" << EscapeJsonWide(items[i].second) << L"\"]";
  }
  oss << LR"JS(];
  st.applying = true;
  try {
    for (let i = 0; i < pairs.length; i++) {
      const idx = pairs[i][0];
      const val = pairs[i][1];
      const entry = st.entries[idx];
      if (!entry || !val) continue;
      if (entry.type === 'title') {
        document.title = val;
      } else if (entry.type === 'placeholder' && entry.node) {
        entry.node.placeholder = val;
      } else if (entry.type === 'text' && entry.node) {
        entry.node.nodeValue = (entry.lead || '') + val + (entry.trail || '');
      }
    }
  } finally {
    st.applying = false;
  }
})();)JS";
  return oss.str();
}

std::wstring BuildFinishBannerScript(uint64_t gen,
                                     const std::wstring &targetLang,
                                     const std::wstring &nonce,
                                     bool success,
                                     bool isIndonesian) {
  std::wstring langDisplay = GetLanguageDisplayName(targetLang, isIndonesian);
  std::wostringstream oss;
  oss << LR"JS((function() {
  const st = window.__adenixTr;
  if (!st || st.gen !== )JS" << gen << LR"JS() return;
  const txt = document.getElementById('__adenix_tr_txt');
  const btn = document.getElementById('__adenix_tr_btn');
  const success = )JS" << (success ? L"true" : L"false") << LR"JS(;
  const isIndo = )JS" << (isIndonesian ? L"true" : L"false") << LR"JS(;
  const langName = ")JS" << EscapeJsonWide(langDisplay) << LR"JS(";
  const nonce = ")JS" << EscapeJsonWide(nonce) << LR"JS(";

  if (!success) {
    st.active = false;
    if (txt) {
      txt.textContent = isIndo ? '\u26A0\uFE0F Gagal menerjemahkan halaman' : '\u26A0\uFE0F Failed to translate page';
    }
    if (btn) btn.style.display = 'none';
    return;
  }

  st.active = true;
  if (txt) {
    txt.textContent = isIndo ? '\uD83C\uDF10 Diterjemahkan ke ' : '\uD83C\uDF10 Translated to ';
    const strong = document.createElement('strong');
    strong.textContent = langName;
    txt.appendChild(strong);
  }
  if (btn) btn.style.display = 'inline-block';

  // Attach debounced MutationObserver for dynamically loaded SPA/infinite-scroll content
  if (!st.observer && document.body && typeof MutationObserver !== 'undefined') {
    const IGNORE = new Set([
      'SCRIPT','STYLE','NOSCRIPT','CODE','PRE','TEXTAREA','INPUT','SELECT','OPTION',
      'SVG','CANVAS','VIDEO','AUDIO','KBD','SAMP','VAR','MATH','IFRAME','TEMPLATE'
    ]);
    const LETTER_RE = /\p{L}/u;
    let timer = null;
    const pendingRoots = new Set();

    function isIgnoredEl(el) {
      if (!el || el.nodeType !== 1) return false;
      if (el.id === '__adenix_tr_banner') return true;
      if (IGNORE.has(el.tagName)) return true;
      if (el.isContentEditable) return true;
      if (el.getAttribute) {
        const tr = el.getAttribute('translate');
        if (tr === 'no' || tr === 'false') return true;
      }
      if (el.classList && el.classList.contains('notranslate')) return true;
      return false;
    }

    function hasIgnoredAncestor(node) {
      let p = node.parentElement;
      while (p && p !== document.body) {
        if (isIgnoredEl(p)) return true;
        p = p.parentElement;
      }
      return false;
    }

    function flushDynamic() {
      timer = null;
      if (!st.active || st.gen !== )JS" << gen << LR"JS() return;
      if (st.dynamicPasses >= 15) return;
      const newTexts = [];
      const startIdx = st.entries.length;

      function scanDynamic(node) {
        if (newTexts.length >= 200 || !node) return;
        if (node.nodeType === 1) {
          if (isIgnoredEl(node)) return;
          if (node.shadowRoot) scanDynamic(node.shadowRoot);
          for (let c = node.firstChild; c; c = c.nextSibling) {
            scanDynamic(c);
            if (newTexts.length >= 200) break;
          }
        } else if (node.nodeType === 11) {
          for (let c = node.firstChild; c; c = c.nextSibling) {
            scanDynamic(c);
            if (newTexts.length >= 200) break;
          }
        } else if (node.nodeType === 3) {
          if (st.origMap.has(node)) return;
          if (hasIgnoredAncestor(node)) return;
          const orig = node.nodeValue;
          if (!orig) return;
          const m = orig.match(/^(\s*)([\s\S]*?)(\s*)$/);
          if (!m || !m[2]) return;
          const cleanCore = m[2].replace(/[\r\n\t]+/g, ' ').replace(/ {2,}/g, ' ').trim();
          if (!cleanCore || !LETTER_RE.test(cleanCore)) return;
          st.origMap.set(node, orig);
          st.entries.push({ type: 'text', node: node, lead: m[1], trail: m[3], orig: orig });
          newTexts.push(cleanCore);
        }
      }

      pendingRoots.forEach(r => scanDynamic(r));
      pendingRoots.clear();

      if (newTexts.length > 0 && window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
        st.dynamicPasses++;
        window.chrome.webview.postMessage(JSON.stringify({
          action: 'translateDynamicBatch',
          nonce: nonce,
          gen: st.gen,
          targetLang: st.targetLang,
          startIdx: startIdx,
          texts: newTexts
        }));
      }
    }

    st.observer = new MutationObserver(function(mutations) {
      if (!st.active || st.applying || st.gen !== )JS" << gen << LR"JS() return;
      if (st.dynamicPasses >= 15) return;
      let added = false;
      for (let i = 0; i < mutations.length; i++) {
        const m = mutations[i];
        if (m.target && m.target.id === '__adenix_tr_banner') continue;
        if (m.target && m.target.closest && m.target.closest('#__adenix_tr_banner')) continue;
        for (let j = 0; j < m.addedNodes.length; j++) {
          const an = m.addedNodes[j];
          if (an.nodeType === 1 && an.id === '__adenix_tr_banner') continue;
          pendingRoots.add(an);
          added = true;
        }
      }
      if (added) {
        if (timer) clearTimeout(timer);
        timer = setTimeout(flushDynamic, 900);
      }
    });
    st.observer.observe(document.body, { childList: true, subtree: true });
  }
})();)JS";
  return oss.str();
}

std::wstring BuildRestoreScript(const std::wstring &nonce) {
  std::wostringstream oss;
  oss << LR"JS((function() {
  const nonce = ")JS" << EscapeJsonWide(nonce) << LR"JS(";
  const st = window.__adenixTr;
  if (st) {
    st.active = false;
    st.applying = true;
    st.gen = st.gen + 1;
    if (st.observer) {
      try { st.observer.disconnect(); } catch (e) {}
      st.observer = null;
    }
    if (st.hasOrigTitle) document.title = st.origTitle;
    if (st.entries) {
      for (let i = 0; i < st.entries.length; i++) {
        const it = st.entries[i];
        if (!it) continue;
        if (it.type === 'text' && it.node) it.node.nodeValue = it.orig;
        else if (it.type === 'placeholder' && it.node) it.node.placeholder = it.orig;
      }
    }
    st.applying = false;
  }
  const b = document.getElementById('__adenix_tr_banner');
  if (b) b.remove();
  if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
    window.chrome.webview.postMessage(JSON.stringify({ action: 'pageTranslationRestored', nonce: nonce }));
  }
})();)JS";
  return oss.str();
}

std::wstring BuildAutoDetectLangScript() {
  return LR"JS((function() {
  const raw = (document.documentElement.lang ||
    (document.querySelector('meta[http-equiv="content-language"]') || {}).content || '').trim().toLowerCase();
  let sample = '';
  if (document.body) {
    sample = (document.body.innerText || '').slice(0, 1500);
  }
  const countMatches = (re) => (sample.match(re) || []).length;
  const kanaCount = countMatches(/[\u3040-\u30FF]/g);
  const hangulCount = countMatches(/[\uAC00-\uD7AF]/g);
  const cjkCount = countMatches(/[\u4E00-\u9FFF]/g);
  const arabicCount = countMatches(/[\u0600-\u06FF]/g);
  const cyrillicCount = countMatches(/[\u0400-\u04FF]/g);
  let scriptLang = '';
  if (kanaCount >= 8) scriptLang = 'ja';
  else if (hangulCount >= 8) scriptLang = 'ko';
  else if (cjkCount >= 12) scriptLang = 'zh-cn';
  else if (arabicCount >= 12) scriptLang = 'ar';
  else if (cyrillicCount >= 15) scriptLang = 'ru';
  return scriptLang || raw;
})())JS";
}

} // namespace adenix::translate
