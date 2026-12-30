#include "browser_importer.h"
#include "../storage/database_manager.h"
#include "../utils/platform_utils.h"
#include "sqlite3.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

#include <fstream>
#include <functional>
#include <sstream>
#include <stack>
#include <chrono>
#include <algorithm>
#include <unordered_set>

namespace adenix {

namespace {

std::wstring UnescapeHtmlEntities(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'&') {
            if (s.compare(i, 5, L"&amp;") == 0) { out.push_back(L'&'); i += 4; continue; }
            if (s.compare(i, 4, L"&lt;") == 0) { out.push_back(L'<'); i += 3; continue; }
            if (s.compare(i, 4, L"&gt;") == 0) { out.push_back(L'>'); i += 3; continue; }
            if (s.compare(i, 6, L"&quot;") == 0) { out.push_back(L'"'); i += 5; continue; }
            if (s.compare(i, 5, L"&#39;") == 0 || s.compare(i, 6, L"&apos;") == 0) {
                out.push_back(L'\'');
                i += (s[i + 1] == L'#') ? 4 : 5;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string EscapeHtmlUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string EscapeJsonUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\b') out += "\\b";
        else if (c == '\f') out += "\\f";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) continue;
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

bool IsSafeHttpUrl(const std::wstring& url) {
    std::wstring low = url;
    for (auto& ch : low) ch = static_cast<wchar_t>(::towlower(ch));
    return low.rfind(L"https://", 0) == 0 || low.rfind(L"http://", 0) == 0;
}

// Lightweight recursive Chromium JSON Bookmarks tree parser
struct JsonCursor {
    const std::string& s;
    size_t i = 0;

    void skipWs() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }

    static void appendUtf8(std::string& dst, uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool readHex4(uint32_t& out) {
        if (i + 4 > s.size()) return false;
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        i += 4;
        out = v;
        return true;
    }

    bool readString(std::string& out) {
        skipWs();
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size()) {
            char ch = s[i++];
            if (ch == '"') return true;
            if (ch == '\\' && i < s.size()) {
                char esc = s[i++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (readHex4(cp)) {
                            // Combine UTF-16 surrogate pairs cleanly into real UTF-8 codepoint
                            if (cp >= 0xD800 && cp <= 0xDBFF && i + 2 <= s.size() &&
                                s[i] == '\\' && s[i + 1] == 'u') {
                                size_t saved = i;
                                i += 2;
                                uint32_t low = 0;
                                if (readHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                } else {
                                    i = saved;
                                }
                            }
                            appendUtf8(out, cp);
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(ch);
            }
        }
        return false;
    }

    bool skipValue() {
        skipWs();
        if (i >= s.size()) return false;
        char c = s[i];
        if (c == '"') {
            std::string dummy;
            return readString(dummy);
        }
        if (c == '{' || c == '[') {
            char open = c;
            char close = (c == '{') ? '}' : ']';
            int depth = 1;
            ++i;
            while (i < s.size() && depth > 0) {
                if (s[i] == '"') {
                    std::string dummy;
                    if (!readString(dummy)) return false;
                    continue;
                }
                if (s[i] == open) ++depth;
                else if (s[i] == close) --depth;
                ++i;
            }
            return depth == 0;
        }
        size_t st = i;
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' &&
               s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') {
            ++i;
        }
        return i > st;
    }

    int parseBookmarkNode(int64_t parentId, int depth, int maxImport) {
        if (depth > 16 || maxImport <= 0) {
            skipValue();
            return 0;
        }
        skipWs();
        if (i >= s.size() || s[i] != '{') return 0;
        ++i;

        std::string nodeType;
        std::string name;
        std::string url;
        std::vector<size_t> childrenArrays;

        while (i < s.size()) {
            skipWs();
            if (i >= s.size()) break;
            if (s[i] == '}') { ++i; break; }
            std::string key;
            if (!readString(key)) break;
            skipWs();
            if (i >= s.size() || s[i] != ':') break;
            ++i;
            skipWs();
            if (i >= s.size()) break;

            if (key == "type" && s[i] == '"') {
                readString(nodeType);
            } else if (key == "name" && s[i] == '"') {
                readString(name);
            } else if (key == "url" && s[i] == '"') {
                readString(url);
            } else if (key == "children" && s[i] == '[') {
                childrenArrays.push_back(i);
                if (!skipValue()) break;
            } else if (key == "roots" && s[i] == '{') {
                ++i;
                int imported = 0;
                while (i < s.size()) {
                    skipWs();
                    if (i >= s.size()) break;
                    if (s[i] == '}') { ++i; break; }
                    std::string rk;
                    if (!readString(rk)) break;
                    skipWs();
                    if (i >= s.size() || s[i] != ':') break;
                    ++i;
                    skipWs();
                    if (i < s.size() && s[i] == '{') {
                        imported += parseBookmarkNode(0, depth + 1, maxImport - imported);
                    } else {
                        if (!skipValue()) break;
                    }
                    skipWs();
                    if (i < s.size() && s[i] == ',') ++i;
                }
                skipWs();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                return imported;
            } else {
                if (!skipValue()) break;
            }
            skipWs();
            if (i < s.size() && s[i] == ',') ++i;
        }

        int imported = 0;
        int64_t nextParent = parentId;
        if (nodeType == "url") {
            std::wstring wUrl = platform::Utf8ToWide(url);
            std::wstring wName = platform::Utf8ToWide(name);
            if (IsSafeHttpUrl(wUrl) && !DatabaseManager::Instance().IsBookmarked(wUrl)) {
                if (DatabaseManager::Instance().AddBookmark(wName.empty() ? wUrl : wName, wUrl, parentId)) {
                    ++imported;
                }
            }
        } else if (nodeType == "folder" && !name.empty() && !childrenArrays.empty()) {
            // depth 0 = root object, depth 1 = chrome root buckets ("bookmark_bar", "other"), depth >= 2 = user folders
            if (depth > 1) {
                int64_t fid = 0;
                if (DatabaseManager::Instance().AddBookmark(platform::Utf8ToWide(name), L"", parentId, -1, &fid) && fid > 0) {
                    nextParent = fid;
                    ++imported;
                }
            }
        }

        size_t savePos = i;
        for (size_t arrPos : childrenArrays) {
            i = arrPos;
            skipWs();
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size()) {
                    skipWs();
                    if (i >= s.size()) break;
                    if (s[i] == ']') { ++i; break; }
                    if (s[i] == '{') {
                        imported += parseBookmarkNode(nextParent, depth + 1, maxImport - imported);
                    } else {
                        if (!skipValue()) break;
                    }
                    skipWs();
                    if (i < s.size() && s[i] == ',') ++i;
                }
            }
        }
        i = savePos;
        return imported;
    }
};

std::filesystem::path CreateSafeTempCopy(const std::filesystem::path& src) {
    std::error_code ec;
    if (!std::filesystem::exists(src, ec) || ec) return {};
#ifdef _WIN32
    wchar_t tmpDir[MAX_PATH] = {};
    DWORD len = GetTempPathW(MAX_PATH, tmpDir);
    if (len == 0 || len >= MAX_PATH) return {};
    auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path dst = std::filesystem::path(tmpDir) /
        (L"adenix_imp_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(tick) + L".db");
    if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) return {};
    // Also copy SQLite WAL/SHM sidecars if present so uncheckpointed history/bookmarks are preserved cleanly
    std::filesystem::path srcWal = src; srcWal += L"-wal";
    std::filesystem::path srcShm = src; srcShm += L"-shm";
    if (std::filesystem::exists(srcWal, ec)) {
        std::filesystem::path dstWal = dst; dstWal += L"-wal";
        CopyFileW(srcWal.c_str(), dstWal.c_str(), FALSE);
    }
    if (std::filesystem::exists(srcShm, ec)) {
        std::filesystem::path dstShm = dst; dstShm += L"-shm";
        CopyFileW(srcShm.c_str(), dstShm.c_str(), FALSE);
    }
    return dst;
#else
    auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path dst = std::filesystem::temp_directory_path(ec) / ("adenix_imp_" + std::to_string(tick) + ".db");
    if (!std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec)) return {};
    std::filesystem::path srcWal = src; srcWal += "-wal";
    std::filesystem::path srcShm = src; srcShm += "-shm";
    if (std::filesystem::exists(srcWal, ec)) {
        std::filesystem::path dstWal = dst; dstWal += "-wal";
        std::filesystem::copy_file(srcWal, dstWal, std::filesystem::copy_options::overwrite_existing, ec);
    }
    if (std::filesystem::exists(srcShm, ec)) {
        std::filesystem::path dstShm = dst; dstShm += "-shm";
        std::filesystem::copy_file(srcShm, dstShm, std::filesystem::copy_options::overwrite_existing, ec);
    }
    return dst;
#endif
}

void RemoveTempCopyWithSidecars(const std::filesystem::path& tmpDb) {
    if (tmpDb.empty()) return;
    std::error_code ec;
    std::filesystem::remove(tmpDb, ec);
    std::filesystem::path wal = tmpDb; wal += L"-wal";
    std::filesystem::path shm = tmpDb; shm += L"-shm";
    std::filesystem::remove(wal, ec);
    std::filesystem::remove(shm, ec);
}

std::filesystem::path GetExternalBrowserProfileDir(ExternalBrowserKind kind) {
#ifdef _WIN32
    std::error_code ec;
    if (kind == ExternalBrowserKind::Chrome || kind == ExternalBrowserKind::Edge) {
        PWSTR localApp = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
            std::filesystem::path base(localApp);
            CoTaskMemFree(localApp);
            std::filesystem::path prof = (kind == ExternalBrowserKind::Chrome)
                ? (base / "Google" / "Chrome" / "User Data" / "Default")
                : (base / "Microsoft" / "Edge" / "User Data" / "Default");
            if (std::filesystem::exists(prof, ec) && !ec) return prof;
        }
    } else if (kind == ExternalBrowserKind::Firefox) {
        PWSTR roamingApp = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roamingApp)) && roamingApp) {
            std::filesystem::path ffRoot = std::filesystem::path(roamingApp) / "Mozilla" / "Firefox" / "Profiles";
            CoTaskMemFree(roamingApp);
            if (std::filesystem::exists(ffRoot, ec) && !ec) {
                std::filesystem::path best;
                for (const auto& entry : std::filesystem::directory_iterator(ffRoot, ec)) {
                    if (entry.is_directory(ec) &&
                        std::filesystem::exists(entry.path() / "places.sqlite", ec)) {
                        std::string fname = entry.path().filename().string();
                        if (fname.find("default-release") != std::string::npos) return entry.path();
                        if (best.empty()) best = entry.path();
                    }
                }
                return best;
            }
        }
    }
#else
    (void)kind;
#endif
    return {};
}

} // namespace

std::vector<ExternalBrowserKind> BrowserImporter::DetectInstalledBrowsers() {
    std::vector<ExternalBrowserKind> found;
    for (ExternalBrowserKind k : {ExternalBrowserKind::Chrome, ExternalBrowserKind::Edge, ExternalBrowserKind::Firefox}) {
        if (!GetExternalBrowserProfileDir(k).empty()) {
            found.push_back(k);
        }
    }
    return found;
}

BrowserImportSummary BrowserImporter::ImportFromBrowser(ExternalBrowserKind kind,
                                                        bool importBookmarks,
                                                        bool importHistory) {
    std::filesystem::path profDir = GetExternalBrowserProfileDir(kind);
    if (profDir.empty()) {
        BrowserImportSummary s;
        s.sourceFound = false;
        s.errorMessage = L"Browser profile not found on this system.";
        return s;
    }
    if (kind == ExternalBrowserKind::Firefox) {
        return ImportFromFirefoxProfile(profDir, importBookmarks, importHistory);
    }
    return ImportFromChromiumProfile(profDir, importBookmarks, importHistory);
}

BrowserImportSummary BrowserImporter::ImportFromChromiumProfile(const std::filesystem::path& profileDir,
                                                                bool importBookmarks,
                                                                bool importHistory) {
    BrowserImportSummary summary;
    std::error_code ec;
    if (!std::filesystem::exists(profileDir, ec) || ec) {
        summary.errorMessage = L"Profile directory does not exist.";
        return summary;
    }
    summary.sourceFound = true;

    if (importBookmarks) {
        std::filesystem::path bmPath = profileDir / "Bookmarks";
        if (std::filesystem::exists(bmPath, ec) && !ec) {
            std::ifstream ifs(bmPath, std::ios::binary);
            if (ifs.is_open()) {
                std::string json((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                JsonCursor cursor{json, 0};
                summary.bookmarksImported = cursor.parseBookmarkNode(0, 0, 1000);
            }
        }
    }

    if (importHistory) {
        std::filesystem::path histPath = profileDir / "History";
        std::filesystem::path tmpDb = CreateSafeTempCopy(histPath);
        if (!tmpDb.empty()) {
            sqlite3* db = nullptr;
            std::string u8Path = platform::WideToUtf8(tmpDb.wstring());
            if (sqlite3_open_v2(u8Path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && db) {
                const char* sql = "SELECT url, title FROM urls WHERE hidden = 0 ORDER BY last_visit_time DESC LIMIT 500;";
                sqlite3_stmt* stmt = nullptr;
                if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
                    const char* fallbackSql = "SELECT url, title FROM urls ORDER BY last_visit_time DESC LIMIT 500;";
                    if (sqlite3_prepare_v2(db, fallbackSql, -1, &stmt, nullptr) != SQLITE_OK) {
                        summary.errorMessage = L"Failed to query Chrome/Edge History database.";
                    }
                }
                if (stmt) {
                    while (sqlite3_step(stmt) == SQLITE_ROW) {
                        const unsigned char* u = sqlite3_column_text(stmt, 0);
                        const unsigned char* t = sqlite3_column_text(stmt, 1);
                        std::wstring wUrl = u ? platform::Utf8ToWide(reinterpret_cast<const char*>(u)) : L"";
                        std::wstring wTitle = t ? platform::Utf8ToWide(reinterpret_cast<const char*>(t)) : L"";
                        if (IsSafeHttpUrl(wUrl) &&
                            DatabaseManager::Instance().RecordVisit(wUrl, wTitle.empty() ? wUrl : wTitle)) {
                            ++summary.historyImported;
                        }
                    }
                    sqlite3_finalize(stmt);
                }
                sqlite3_close_v2(db);
            } else {
                if (db) sqlite3_close_v2(db);
                summary.errorMessage = L"Failed to open Chrome/Edge History database.";
            }
            RemoveTempCopyWithSidecars(tmpDb);
        }
    }

    return summary;
}

BrowserImportSummary BrowserImporter::ImportFromFirefoxProfile(const std::filesystem::path& profileDir,
                                                               bool importBookmarks,
                                                               bool importHistory) {
    BrowserImportSummary summary;
    std::error_code ec;
    std::filesystem::path placesPath = profileDir / "places.sqlite";
    if (!std::filesystem::exists(placesPath, ec) || ec) {
        summary.errorMessage = L"Firefox places.sqlite not found.";
        return summary;
    }
    summary.sourceFound = true;

    std::filesystem::path tmpDb = CreateSafeTempCopy(placesPath);
    if (tmpDb.empty()) {
        summary.errorMessage = L"Failed to copy Firefox places.sqlite cleanly.";
        return summary;
    }

    sqlite3* db = nullptr;
    std::string u8Path = platform::WideToUtf8(tmpDb.wstring());
    if (sqlite3_open_v2(u8Path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && db) {
        if (importBookmarks) {
            const char* bmSql =
                "SELECT b.title, p.url FROM moz_bookmarks b "
                "JOIN moz_places p ON b.fk = p.id "
                "WHERE b.type = 1 ORDER BY b.dateAdded DESC LIMIT 1000;";
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db, bmSql, -1, &stmt, nullptr) == SQLITE_OK) {
                while (sqlite3_step(stmt) == SQLITE_ROW) {
                    const unsigned char* t = sqlite3_column_text(stmt, 0);
                    const unsigned char* u = sqlite3_column_text(stmt, 1);
                    std::wstring wUrl = u ? platform::Utf8ToWide(reinterpret_cast<const char*>(u)) : L"";
                    std::wstring wTitle = t ? platform::Utf8ToWide(reinterpret_cast<const char*>(t)) : L"";
                    if (IsSafeHttpUrl(wUrl) && !DatabaseManager::Instance().IsBookmarked(wUrl)) {
                        if (DatabaseManager::Instance().AddBookmark(wTitle.empty() ? wUrl : wTitle, wUrl, 0)) {
                            ++summary.bookmarksImported;
                        }
                    }
                }
                sqlite3_finalize(stmt);
            }
        }
        if (importHistory) {
            const char* hSql = "SELECT url, title FROM moz_places WHERE hidden = 0 ORDER BY last_visit_date DESC LIMIT 500;";
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db, hSql, -1, &stmt, nullptr) != SQLITE_OK) {
                const char* fallbackSql = "SELECT url, title FROM moz_places ORDER BY last_visit_date DESC LIMIT 500;";
                sqlite3_prepare_v2(db, fallbackSql, -1, &stmt, nullptr);
            }
            if (stmt) {
                while (sqlite3_step(stmt) == SQLITE_ROW) {
                    const unsigned char* u = sqlite3_column_text(stmt, 0);
                    const unsigned char* t = sqlite3_column_text(stmt, 1);
                    std::wstring wUrl = u ? platform::Utf8ToWide(reinterpret_cast<const char*>(u)) : L"";
                    std::wstring wTitle = t ? platform::Utf8ToWide(reinterpret_cast<const char*>(t)) : L"";
                    if (IsSafeHttpUrl(wUrl) &&
                        DatabaseManager::Instance().RecordVisit(wUrl, wTitle.empty() ? wUrl : wTitle)) {
                        ++summary.historyImported;
                    }
                }
                sqlite3_finalize(stmt);
            }
        }
        sqlite3_close_v2(db);
    } else {
        if (db) sqlite3_close_v2(db);
        summary.errorMessage = L"Failed to open Firefox places.sqlite.";
    }
    RemoveTempCopyWithSidecars(tmpDb);
    return summary;
}

int BrowserImporter::ImportNetscapeBookmarksHtml(const std::string& htmlUtf8) {
    int imported = 0;
    std::stack<int64_t> folderStack;
    folderStack.push(0);

    // Single-pass token scanner (immune to single-line grouping like <H3>..</H3><DL> and std::regex backtracking)
    std::string lowerHtml = htmlUtf8;
    for (char& ch : lowerHtml) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }

    int64_t pendingFolderId = 0;
    size_t pos = 0;
    while (pos < htmlUtf8.size() && imported < 2000) {
        size_t lt = lowerHtml.find('<', pos);
        if (lt == std::string::npos) break;
        if (lowerHtml.compare(lt, 3, "<h3") == 0) {
            size_t gt = lowerHtml.find('>', lt);
            if (gt == std::string::npos) break;
            size_t endTag = lowerHtml.find("</h3>", gt + 1);
            if (endTag == std::string::npos) break;
            std::wstring folderTitle = UnescapeHtmlEntities(
                platform::Utf8ToWide(htmlUtf8.substr(gt + 1, endTag - (gt + 1))));
            if (!folderTitle.empty()) {
                int64_t fid = 0;
                if (DatabaseManager::Instance().AddBookmark(folderTitle, L"", folderStack.top(), -1, &fid) && fid > 0) {
                    pendingFolderId = fid;
                    ++imported;
                }
            }
            pos = endTag + 5;
        } else if (lowerHtml.compare(lt, 4, "<dl>") == 0 || lowerHtml.compare(lt, 4, "<dl ") == 0) {
            if (pendingFolderId > 0) {
                folderStack.push(pendingFolderId);
                pendingFolderId = 0;
            }
            pos = lt + 3;
        } else if (lowerHtml.compare(lt, 5, "</dl>") == 0) {
            if (folderStack.size() > 1) {
                folderStack.pop();
            }
            pendingFolderId = 0;
            pos = lt + 5;
        } else if (lowerHtml.compare(lt, 2, "<a") == 0 &&
                   (lt + 2 < lowerHtml.size() && (lowerHtml[lt + 2] == ' ' || lowerHtml[lt + 2] == '\t'))) {
            size_t gt = lowerHtml.find('>', lt);
            if (gt == std::string::npos) break;
            size_t endTag = lowerHtml.find("</a>", gt + 1);
            if (endTag == std::string::npos) break;
            size_t hrefPos = lowerHtml.find("href", lt);
            if (hrefPos != std::string::npos && hrefPos < gt) {
                size_t eq = lowerHtml.find('=', hrefPos + 4);
                if (eq != std::string::npos && eq < gt) {
                    size_t q1 = htmlUtf8.find('"', eq + 1);
                    size_t q2 = (q1 != std::string::npos && q1 < gt) ? htmlUtf8.find('"', q1 + 1) : std::string::npos;
                    if (q1 != std::string::npos && q2 != std::string::npos && q2 < gt) {
                        std::wstring url = UnescapeHtmlEntities(platform::Utf8ToWide(htmlUtf8.substr(q1 + 1, q2 - q1 - 1)));
                        std::wstring title = UnescapeHtmlEntities(platform::Utf8ToWide(htmlUtf8.substr(gt + 1, endTag - (gt + 1))));
                        if (IsSafeHttpUrl(url) && !DatabaseManager::Instance().IsBookmarked(url)) {
                            if (DatabaseManager::Instance().AddBookmark(title.empty() ? url : title, url, folderStack.top())) {
                                ++imported;
                            }
                        }
                    }
                }
            }
            pos = endTag + 4;
        } else {
            pos = lt + 1;
        }
    }
    return imported;
}

bool BrowserImporter::ExportNetscapeBookmarksHtml(const std::filesystem::path& outputPath) {
    auto all = DatabaseManager::Instance().GetAllBookmarks();
    std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    out << "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
        << "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
        << "<TITLE>Adenix Bookmarks</TITLE>\n"
        << "<H1>Bookmarks</H1>\n"
        << "<DL><p>\n";

    std::unordered_set<int64_t> visitedIds;
    std::function<void(int64_t, int)> writeLevel = [&](int64_t parentId, int indent) {
        if (indent > 32) return;
        std::string pad(static_cast<size_t>(indent * 4), ' ');
        for (const auto& item : all) {
            if (item.parentId != parentId || item.id <= 0) continue;
            if (!visitedIds.insert(item.id).second) continue;
            if (item.url.empty()) {
                out << pad << "<DT><H3>" << EscapeHtmlUtf8(platform::WideToUtf8(item.title)) << "</H3>\n"
                    << pad << "<DL><p>\n";
                writeLevel(item.id, indent + 1);
                out << pad << "</DL><p>\n";
            } else {
                out << pad << "<DT><A HREF=\"" << EscapeHtmlUtf8(platform::WideToUtf8(item.url)) << "\">"
                    << EscapeHtmlUtf8(platform::WideToUtf8(item.title)) << "</A>\n";
            }
        }
    };
    writeLevel(0, 1);
    out << "</DL><p>\n";
    out.flush();
    return out.good();
}

bool BrowserImporter::ExportProfileDataJson(const std::filesystem::path& outputPath) {
    auto bookmarks = DatabaseManager::Instance().GetAllBookmarks();
    auto history = DatabaseManager::Instance().SearchHistory(L"", 500);
    auto readingList = DatabaseManager::Instance().GetReadingList(true);

    std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    out << "{\n  \"format\": \"adenix-profile-export-v1\",\n";
    out << "  \"bookmarks\": [\n";
    for (size_t i = 0; i < bookmarks.size(); ++i) {
        if (i > 0) out << ",\n";
        out << "    {\"id\":" << bookmarks[i].id
            << ",\"parentId\":" << bookmarks[i].parentId
            << ",\"title\":\"" << EscapeJsonUtf8(platform::WideToUtf8(bookmarks[i].title)) << "\""
            << ",\"url\":\"" << EscapeJsonUtf8(platform::WideToUtf8(bookmarks[i].url)) << "\""
            << ",\"createdAt\":" << bookmarks[i].createdAt << "}";
    }
    out << "\n  ],\n  \"history\": [\n";
    for (size_t i = 0; i < history.size(); ++i) {
        if (i > 0) out << ",\n";
        out << "    {\"title\":\"" << EscapeJsonUtf8(platform::WideToUtf8(history[i].title)) << "\""
            << ",\"url\":\"" << EscapeJsonUtf8(platform::WideToUtf8(history[i].url)) << "\""
            << ",\"visitedAt\":" << history[i].visitedAt
            << ",\"visitCount\":" << history[i].visitCount << "}";
    }
    out << "\n  ],\n  \"readingList\": [\n";
    for (size_t i = 0; i < readingList.size(); ++i) {
        if (i > 0) out << ",\n";
        out << "    {\"title\":\"" << EscapeJsonUtf8(platform::WideToUtf8(readingList[i].title)) << "\""
            << ",\"url\":\"" << EscapeJsonUtf8(platform::WideToUtf8(readingList[i].url)) << "\""
            << ",\"isRead\":" << (readingList[i].isRead ? "true" : "false") << "}";
    }
    out << "\n  ]\n}\n";
    out.flush();
    return out.good();
}

} // namespace adenix
