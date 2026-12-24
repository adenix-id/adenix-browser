#include "database_manager.h"
#include "sqlite3.h"
#include "../utils/platform_utils.h"
#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib, "crypt32.lib")
#else
#include <fstream>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <strings.h>
#include <sys/stat.h>
#ifndef _stricmp
#define _stricmp strcasecmp
#endif
#endif
#include <string>
#include <vector>
#include <filesystem>
#include <chrono>
#include <cstdint>
#include <cstring>

namespace adenix {

namespace {
std::string WideToUtf8(const std::wstring& wide) {
    return platform::WideToUtf8(wide);
}

std::wstring Utf8ToWide(const char* utf8) {
    return platform::Utf8ToWide(utf8);
}

std::wstring ColumnTextToWide(sqlite3_stmt* stmt, int col) {
    const unsigned char* val = sqlite3_column_text(stmt, col);
    if (!val) return L"";
    return Utf8ToWide(reinterpret_cast<const char*>(val));
}

std::string EscapeLikePattern(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input) {
        if (c == '%' || c == '_' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    return out;
}

int64_t GetCurrentUnixTimestamp() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

#ifdef _WIN32
std::vector<uint8_t> DpapiProtectString(const std::wstring& plain) {
    std::string utf8 = WideToUtf8(plain);
    if (utf8.empty()) return {};
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(utf8.data());
    inBlob.cbData = static_cast<DWORD>(utf8.size());
    DATA_BLOB outBlob{};
    BOOL ok = CryptProtectData(&inBlob, L"AdenixVault", nullptr, nullptr, nullptr,
                               CRYPTPROTECT_UI_FORBIDDEN, &outBlob);
    SecureZeroMemory(utf8.data(), utf8.size());
    if (!ok) {
        return {};
    }
    std::vector<uint8_t> encrypted(outBlob.pbData, outBlob.pbData + outBlob.cbData);
    LocalFree(outBlob.pbData);
    return encrypted;
}

std::wstring DpapiUnprotectString(const void* data, int size) {
    if (!data || size <= 0) return L"";
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<void*>(data));
    inBlob.cbData = static_cast<DWORD>(size);
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return L"";
    }
    std::string utf8(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    std::wstring result = Utf8ToWide(utf8.c_str());
    if (!utf8.empty()) SecureZeroMemory(utf8.data(), utf8.size());
    return result;
}
#else
bool LoadOrCreateLinuxVaultKey(unsigned char outKey[32]) {
    std::filesystem::path keyDir = platform::GetUserDataRootDir();
    std::error_code ec;
    std::filesystem::create_directories(keyDir, ec);
    std::filesystem::path keyPath = keyDir / ".vault.key";

    std::ifstream ifs(keyPath, std::ios::binary);
    if (ifs.is_open()) {
        ifs.read(reinterpret_cast<char*>(outKey), 32);
        if (ifs.gcount() == 32) return true;
    }

    if (RAND_bytes(outKey, 32) != 1) return false;
    std::ofstream ofs(keyPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(outKey), 32);
    ofs.close();
    ::chmod(keyPath.c_str(), 0600);
    return true;
}

std::vector<uint8_t> DpapiProtectString(const std::wstring& plain) {
    std::string utf8 = WideToUtf8(plain);
    if (utf8.empty()) return {};
    unsigned char key[32] = {};
    if (!LoadOrCreateLinuxVaultKey(key)) return {};

    // Format: [4-byte magic "AGCM"][12-byte IV][16-byte Tag][Ciphertext]
    unsigned char iv[12] = {};
    if (RAND_bytes(iv, sizeof(iv)) != 1) return {};

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return {};

    std::vector<uint8_t> ct(utf8.size() + 16);
    int len = 0, ctLen = 0;
    unsigned char tag[16] = {};
    bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
              EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, sizeof(iv), nullptr) == 1 &&
              EVP_EncryptInit_ex(ctx, nullptr, nullptr, key, iv) == 1 &&
              EVP_EncryptUpdate(ctx, ct.data(), &len,
                                reinterpret_cast<const unsigned char*>(utf8.data()),
                                static_cast<int>(utf8.size())) == 1;
    ctLen = len;
    if (ok) {
        ok = EVP_EncryptFinal_ex(ctx, ct.data() + ctLen, &len) == 1;
        ctLen += len;
    }
    if (ok) {
        ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, sizeof(tag), tag) == 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key, sizeof(key));
    if (!ok) return {};

    std::vector<uint8_t> blob;
    blob.reserve(4 + sizeof(iv) + sizeof(tag) + static_cast<size_t>(ctLen));
    const char magic[4] = {'A', 'G', 'C', 'M'};
    blob.insert(blob.end(), magic, magic + 4);
    blob.insert(blob.end(), iv, iv + sizeof(iv));
    blob.insert(blob.end(), tag, tag + sizeof(tag));
    blob.insert(blob.end(), ct.begin(), ct.begin() + ctLen);
    return blob;
}

std::wstring DpapiUnprotectString(const void* data, int size) {
    if (!data || size <= 32) return L"";
    const auto* bytes = reinterpret_cast<const uint8_t*>(data);
    if (std::memcmp(bytes, "AGCM", 4) != 0) return L"";

    unsigned char key[32] = {};
    if (!LoadOrCreateLinuxVaultKey(key)) return L"";

    const unsigned char* iv = bytes + 4;
    const unsigned char* tag = bytes + 16;
    const unsigned char* ct = bytes + 32;
    int ctLen = size - 32;

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        OPENSSL_cleanse(key, sizeof(key));
        return L"";
    }

    std::string pt(static_cast<size_t>(ctLen), '\0');
    int len = 0, ptLen = 0;
    bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
              EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
              EVP_DecryptInit_ex(ctx, nullptr, nullptr, key, iv) == 1 &&
              EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char*>(pt.data()), &len, ct, ctLen) == 1;
    ptLen = len;
    if (ok) {
        ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, const_cast<unsigned char*>(tag)) == 1 &&
             EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char*>(pt.data()) + ptLen, &len) == 1;
        ptLen += len;
    }
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key, sizeof(key));
    if (!ok) return L"";

    pt.resize(static_cast<size_t>(ptLen));
    std::wstring result = platform::Utf8ToWide(pt);
    OPENSSL_cleanse(pt.data(), pt.size());
    return result;
}
#endif
} // namespace

DatabaseManager& DatabaseManager::Instance() {
    static DatabaseManager instance;
    return instance;
}

DatabaseManager::DatabaseManager() = default;

DatabaseManager::~DatabaseManager() {
    Close();
}

bool DatabaseManager::Open(const std::filesystem::path& dbPath) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (db_) Close();

    std::error_code ec;
    if (!dbPath.parent_path().empty()) {
        std::filesystem::create_directories(dbPath.parent_path(), ec);
    }
    dbPath_ = dbPath;

    auto openAndConfigure = [&](const std::filesystem::path& p) -> bool {
        std::string pathUtf8 = WideToUtf8(p.wstring());
        int rc = sqlite3_open_v2(pathUtf8.c_str(), &db_,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        if (rc != SQLITE_OK) {
            if (db_) {
                sqlite3_close(db_);
                db_ = nullptr;
            }
            return false;
        }
        sqlite3_busy_timeout(db_, 3000);
        sqlite3_exec(db_, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA foreign_keys=ON;", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA secure_delete=ON;", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA cache_size=-1536;", nullptr, nullptr, nullptr);

        // Detect corrupt database headers/pages early via PRAGMA quick_check without false-quarantining on SQLITE_BUSY
        bool integrityOk = false;
        bool confirmedCorrupt = false;
        sqlite3_stmt* qc = nullptr;
        int prepRc = sqlite3_prepare_v2(db_, "PRAGMA quick_check(1);", -1, &qc, nullptr);
        if (prepRc == SQLITE_OK) {
            int stepRc = sqlite3_step(qc);
            if (stepRc == SQLITE_ROW) {
                const unsigned char* txt = sqlite3_column_text(qc, 0);
                if (txt && _stricmp(reinterpret_cast<const char*>(txt), "ok") == 0) {
                    integrityOk = true;
                } else {
                    confirmedCorrupt = true;
                }
            } else if (stepRc == SQLITE_CORRUPT || stepRc == SQLITE_NOTADB) {
                confirmedCorrupt = true;
            }
            sqlite3_finalize(qc);
        } else if (prepRc == SQLITE_CORRUPT || prepRc == SQLITE_NOTADB) {
            confirmedCorrupt = true;
        }
        if (!integrityOk) {
            sqlite3_close_v2(db_);
            db_ = nullptr;
            (void)confirmedCorrupt;
            return false;
        }
        return ApplyMigrations();
    };

    if (openAndConfigure(dbPath)) {
        return true;
    }

    // Quarantine confirmed corrupt DB (verify read corruption, preserve WAL/SHM beside backup instead of deleting silently)
    if (std::filesystem::exists(dbPath, ec)) {
        bool shouldQuarantine = true;
        std::string checkU8 = WideToUtf8(dbPath.wstring());
        sqlite3* probe = nullptr;
        int openRc = sqlite3_open_v2(checkU8.c_str(), &probe, SQLITE_OPEN_READONLY, nullptr);
        if (openRc == SQLITE_OK && probe) {
            sqlite3_stmt* st = nullptr;
            int pRc = sqlite3_prepare_v2(probe, "PRAGMA quick_check(1);", -1, &st, nullptr);
            if (pRc == SQLITE_OK && st) {
                int sRc = sqlite3_step(st);
                const unsigned char* txt = (sRc == SQLITE_ROW) ? sqlite3_column_text(st, 0) : nullptr;
                if (sRc == SQLITE_BUSY || sRc == SQLITE_LOCKED ||
                    (txt && _stricmp(reinterpret_cast<const char*>(txt), "ok") == 0)) {
                    shouldQuarantine = false; // Do not quarantine healthy/busy DB!
                }
                sqlite3_finalize(st);
            } else if (pRc == SQLITE_BUSY || pRc == SQLITE_LOCKED) {
                shouldQuarantine = false;
            }
            sqlite3_close_v2(probe);
        } else if (openRc == SQLITE_BUSY || openRc == SQLITE_LOCKED) {
            if (probe) sqlite3_close_v2(probe);
            shouldQuarantine = false;
        }
        if (shouldQuarantine) {
            std::filesystem::path backup = dbPath;
            backup += L".corrupt." + std::to_wstring(GetCurrentUnixTimestamp());
            std::filesystem::rename(dbPath, backup, ec);
            std::filesystem::path wal = dbPath; wal += L"-wal";
            std::filesystem::path shm = dbPath; shm += L"-shm";
            if (std::filesystem::exists(wal, ec)) {
                std::filesystem::path walBak = backup; walBak += L"-wal";
                std::filesystem::rename(wal, walBak, ec);
            }
            std::filesystem::remove(shm, ec);
            if (openAndConfigure(dbPath)) {
                return true;
            }
        }
    }
    Close();
    return false;
}

bool DatabaseManager::OpenReadOnly(const std::filesystem::path& dbPath) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (db_) Close();
    dbPath_ = dbPath;

    std::error_code ec;
    if (std::filesystem::exists(dbPath, ec) && !ec) {
        std::string pathUtf8 = WideToUtf8(dbPath.wstring());
        int rc = sqlite3_open_v2(pathUtf8.c_str(), &db_, SQLITE_OPEN_READONLY, nullptr);
        if (rc == SQLITE_OK && db_) {
            sqlite3_busy_timeout(db_, 1500);
            sqlite3_exec(db_, "PRAGMA query_only=ON;", nullptr, nullptr, nullptr);
            sqlite3_exec(db_, "PRAGMA cache_size=-1024;", nullptr, nullptr, nullptr);
            // Verify schema & page readability before accepting read-only DB handle
            bool readable = false;
            sqlite3_stmt* probe = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT count(*) FROM sqlite_master;", -1, &probe, nullptr) == SQLITE_OK) {
                if (sqlite3_step(probe) == SQLITE_ROW) {
                    readable = true;
                }
                sqlite3_finalize(probe);
            }
            if (readable) return true;
        }
        if (db_) {
            sqlite3_close_v2(db_);
            db_ = nullptr;
        }
    }

    // Fallback to ephemeral in-memory schema so isolated sessions never create DB files on disk
    if (sqlite3_open_v2(":memory:", &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) == SQLITE_OK && db_) {
        ApplyMigrations();
        sqlite3_exec(db_, "PRAGMA query_only=ON;", nullptr, nullptr, nullptr);
        return true;
    }
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    return false;
}

void DatabaseManager::Close() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    memoryPermissions_.clear();
    memorySettings_.clear();
}

bool DatabaseManager::IsOpen() const {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    return db_ != nullptr;
}

void DatabaseManager::SetPrivateIsolation(bool isolated) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    privateIsolation_ = isolated;
    if (!isolated) {
        memoryPermissions_.clear();
        memorySettings_.clear();
    }
}

bool DatabaseManager::IsPrivateIsolation() const {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    return privateIsolation_;
}

bool DatabaseManager::ApplyMigrations() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_) return false;

    const char* schema = R"(
        CREATE TABLE IF NOT EXISTS schema_version (
            version INTEGER PRIMARY KEY
        );

        CREATE TABLE IF NOT EXISTS bookmarks (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            parent_id INTEGER DEFAULT 0,
            title TEXT NOT NULL,
            url TEXT NOT NULL,
            created_at INTEGER NOT NULL,
            updated_at INTEGER NOT NULL,
            sort_order INTEGER DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_bookmarks_url ON bookmarks(url);

        CREATE TABLE IF NOT EXISTS history (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            url TEXT NOT NULL,
            title TEXT NOT NULL,
            visited_at INTEGER NOT NULL,
            visit_count INTEGER DEFAULT 1
        );
        CREATE INDEX IF NOT EXISTS idx_history_url ON history(url);
        CREATE INDEX IF NOT EXISTS idx_history_visited_at ON history(visited_at);

        CREATE TABLE IF NOT EXISTS settings (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL,
            updated_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS sessions (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            created_at INTEGER NOT NULL,
            last_updated_at INTEGER NOT NULL,
            is_clean_shutdown INTEGER DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS session_tabs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            session_id INTEGER NOT NULL,
            url TEXT NOT NULL,
            title TEXT NOT NULL,
            position INTEGER NOT NULL,
            is_pinned INTEGER DEFAULT 0,
            was_active INTEGER DEFAULT 0,
            FOREIGN KEY (session_id) REFERENCES sessions(id) ON DELETE CASCADE
        );

        CREATE TABLE IF NOT EXISTS site_permissions (
            origin TEXT NOT NULL,
            permission_type TEXT NOT NULL,
            decision TEXT NOT NULL,
            updated_at INTEGER NOT NULL,
            PRIMARY KEY (origin, permission_type)
        );

        CREATE TABLE IF NOT EXISTS passwords (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            origin TEXT NOT NULL,
            username TEXT NOT NULL,
            password_blob BLOB NOT NULL,
            updated_at INTEGER NOT NULL,
            UNIQUE (origin, username)
        );

        CREATE TABLE IF NOT EXISTS never_save_sites (
            origin TEXT PRIMARY KEY,
            created_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS favicons (
            host TEXT PRIMARY KEY,
            icon_png BLOB NOT NULL,
            updated_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS realtime_sites (
            host TEXT PRIMARY KEY,
            enabled INTEGER NOT NULL,
            updated_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS reading_list (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            title TEXT NOT NULL,
            url TEXT NOT NULL UNIQUE,
            is_read INTEGER DEFAULT 0,
            created_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS video_watch_history (
            video_key TEXT PRIMARY KEY,
            url TEXT NOT NULL,
            title TEXT NOT NULL,
            position_sec REAL NOT NULL DEFAULT 0,
            duration_sec REAL NOT NULL DEFAULT 0,
            updated_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_watch_updated_at ON video_watch_history(updated_at DESC);
    )";

    char* errMsg = nullptr;
    int rc = sqlite3_exec(db_, schema, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        if (errMsg) {
            sqlite3_free(errMsg);
        }
        return false;
    }
    sqlite3_exec(db_, "INSERT OR IGNORE INTO schema_version (version) VALUES (2);", nullptr, nullptr, nullptr);
    return true;
}

// Bookmarks
bool DatabaseManager::AddBookmark(const std::wstring& title, const std::wstring& url, int64_t parentId, int sortOrder, int64_t* outInsertedId) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || parentId < 0) return false;

    if (parentId > 0) {
        sqlite3_stmt* pStmt = nullptr;
        bool validParent = false;
        if (sqlite3_prepare_v2(db_, "SELECT url FROM bookmarks WHERE id = ?;", -1, &pStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(pStmt, 1, parentId);
            if (sqlite3_step(pStmt) == SQLITE_ROW) {
                const unsigned char* pu = sqlite3_column_text(pStmt, 0);
                validParent = (!pu || *pu == '\0'); // parent must exist and be a folder
            }
            sqlite3_finalize(pStmt);
        }
        if (!validParent) return false;
    }

    if (sortOrder < 0) {
        int maxOrder = 0;
        const char* maxSql = "SELECT COALESCE(MAX(sort_order), -1) FROM bookmarks WHERE parent_id = ?;";
        sqlite3_stmt* maxStmt = nullptr;
        if (sqlite3_prepare_v2(db_, maxSql, -1, &maxStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(maxStmt, 1, parentId);
            if (sqlite3_step(maxStmt) == SQLITE_ROW) {
                maxOrder = sqlite3_column_int(maxStmt, 0) + 1;
            }
            sqlite3_finalize(maxStmt);
        }
        sortOrder = maxOrder;
    }

    const char* sql = "INSERT INTO bookmarks (parent_id, title, url, created_at, updated_at, sort_order) VALUES (?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    int64_t now = GetCurrentUnixTimestamp();
    std::string titleUtf8 = WideToUtf8(title);
    std::string urlUtf8 = WideToUtf8(url);

    sqlite3_bind_int64(stmt, 1, parentId);
    sqlite3_bind_text(stmt, 2, titleUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, urlUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    sqlite3_bind_int64(stmt, 5, now);
    sqlite3_bind_int(stmt, 6, sortOrder);

    bool success = (sqlite3_step(stmt) == SQLITE_DONE);
    if (success && outInsertedId) {
        *outInsertedId = sqlite3_last_insert_rowid(db_);
    }
    sqlite3_finalize(stmt);
    return success;
}

bool DatabaseManager::UpdateBookmark(int64_t id, const std::wstring& title, const std::wstring& url) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || id <= 0) return false;
    if (!url.empty()) {
        sqlite3_stmt* chk = nullptr;
        bool hasChildren = false;
        if (sqlite3_prepare_v2(db_, "SELECT 1 FROM bookmarks WHERE parent_id = ? LIMIT 1;", -1, &chk, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(chk, 1, id);
            hasChildren = (sqlite3_step(chk) == SQLITE_ROW);
            sqlite3_finalize(chk);
        }
        if (hasChildren) return false;
    }
    const char* sql = "UPDATE bookmarks SET title = ?, url = ?, updated_at = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    std::string titleUtf8 = WideToUtf8(title);
    std::string urlUtf8 = WideToUtf8(url);
    sqlite3_bind_text(stmt, 1, titleUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, urlUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, GetCurrentUnixTimestamp());
    sqlite3_bind_int64(stmt, 4, id);

    bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::MoveBookmarkToFolder(int64_t id, int64_t newParentId) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || id == newParentId) return false;

    // Prevent folder cycles: reject if `id` is an ancestor of `newParentId` (fail-closed on prepare error)
    if (newParentId != 0) {
        const char* ancSql =
            "WITH RECURSIVE anc(pid) AS ("
            "  SELECT parent_id FROM bookmarks WHERE id = ? "
            "  UNION "
            "  SELECT b.parent_id FROM bookmarks b JOIN anc a ON b.id = a.pid WHERE a.pid != 0"
            ") "
            "SELECT 1 FROM anc WHERE pid = ? LIMIT 1;";
        sqlite3_stmt* ancStmt = nullptr;
        if (sqlite3_prepare_v2(db_, ancSql, -1, &ancStmt, nullptr) != SQLITE_OK) {
            return false;
        }
        bool createsCycle = false;
        sqlite3_bind_int64(ancStmt, 1, newParentId);
        sqlite3_bind_int64(ancStmt, 2, id);
        if (sqlite3_step(ancStmt) == SQLITE_ROW) {
            createsCycle = true;
        }
        sqlite3_finalize(ancStmt);
        if (createsCycle) return false;
    }

    int maxOrder = 0;
    const char* maxSql = "SELECT COALESCE(MAX(sort_order), -1) FROM bookmarks WHERE parent_id = ?;";
    sqlite3_stmt* maxStmt = nullptr;
    if (sqlite3_prepare_v2(db_, maxSql, -1, &maxStmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(maxStmt, 1, newParentId);
        if (sqlite3_step(maxStmt) == SQLITE_ROW) {
            maxOrder = sqlite3_column_int(maxStmt, 0) + 1;
        }
        sqlite3_finalize(maxStmt);
    }

    const char* sql = "UPDATE bookmarks SET parent_id = ?, sort_order = ?, updated_at = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, newParentId);
    sqlite3_bind_int(stmt, 2, maxOrder);
    sqlite3_bind_int64(stmt, 3, GetCurrentUnixTimestamp());
    sqlite3_bind_int64(stmt, 4, id);
    bool success = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return success;
}

bool DatabaseManager::ReorderBookmarks(int64_t parentId, const std::vector<int64_t>& orderedIds) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    if (sqlite3_exec(db_, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, nullptr) != SQLITE_OK) return false;
    const char* sql = "UPDATE bookmarks SET sort_order = ?, updated_at = ? WHERE id = ? AND parent_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }
    int64_t now = GetCurrentUnixTimestamp();
    bool ok = true;
    for (int i = 0; i < static_cast<int>(orderedIds.size()); ++i) {
        sqlite3_reset(stmt);
        sqlite3_bind_int(stmt, 1, i);
        sqlite3_bind_int64(stmt, 2, now);
        sqlite3_bind_int64(stmt, 3, orderedIds[i]);
        sqlite3_bind_int64(stmt, 4, parentId);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            ok = false;
            break;
        }
    }
    sqlite3_finalize(stmt);
    if (!ok || sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr) != SQLITE_OK) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }
    return true;
}

bool DatabaseManager::DeleteBookmark(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || id <= 0) return false;
    // Recursively delete folders & all nested child bookmarks (UNION deduplicates to guarantee termination on cycles)
    const char* sql =
        "WITH RECURSIVE to_del(bid) AS ("
        "  SELECT ? "
        "  UNION "
        "  SELECT b.id FROM bookmarks b JOIN to_del d ON b.parent_id = d.bid"
        ") "
        "DELETE FROM bookmarks WHERE id IN (SELECT bid FROM to_del);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int64(stmt, 1, id);
    bool success = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return success;
}

std::vector<BookmarkItem> DatabaseManager::GetBookmarks(int64_t parentId) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<BookmarkItem> results;
    if (!db_) return results;

    const char* sql = "SELECT id, parent_id, title, url, created_at, sort_order FROM bookmarks WHERE parent_id = ? ORDER BY sort_order ASC, id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;

    sqlite3_bind_int64(stmt, 1, parentId);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        BookmarkItem item;
        item.id = sqlite3_column_int64(stmt, 0);
        item.parentId = sqlite3_column_int64(stmt, 1);
        item.title = ColumnTextToWide(stmt, 2);
        item.url = ColumnTextToWide(stmt, 3);
        item.createdAt = sqlite3_column_int64(stmt, 4);
        item.sortOrder = sqlite3_column_int(stmt, 5);
        results.push_back(item);
    }
    sqlite3_finalize(stmt);
    return results;
}

std::vector<BookmarkItem> DatabaseManager::GetAllBookmarks() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<BookmarkItem> results;
    if (!db_) return results;

    const char* sql = "SELECT id, parent_id, title, url, created_at, sort_order FROM bookmarks ORDER BY parent_id ASC, sort_order ASC, id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        BookmarkItem item;
        item.id = sqlite3_column_int64(stmt, 0);
        item.parentId = sqlite3_column_int64(stmt, 1);
        item.title = ColumnTextToWide(stmt, 2);
        item.url = ColumnTextToWide(stmt, 3);
        item.createdAt = sqlite3_column_int64(stmt, 4);
        item.sortOrder = sqlite3_column_int(stmt, 5);
        results.push_back(item);
    }
    sqlite3_finalize(stmt);
    return results;
}

bool DatabaseManager::IsBookmarked(const std::wstring& url) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_) return false;
    const char* sql = "SELECT 1 FROM bookmarks WHERE url = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    std::string urlUtf8 = WideToUtf8(url);
    sqlite3_bind_text(stmt, 1, urlUtf8.c_str(), -1, SQLITE_TRANSIENT);
    bool found = (sqlite3_step(stmt) == SQLITE_ROW);
    sqlite3_finalize(stmt);
    return found;
}

// History
bool DatabaseManager::RecordVisit(const std::wstring& url, const std::wstring& title) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_ || !historyRecordingEnabled_ || !db_ || url.empty()) return false;

    if (sqlite3_exec(db_, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, nullptr) != SQLITE_OK) {
        return false;
    }

    const char* checkSql = "SELECT id, visit_count FROM history WHERE url = ?;";
    sqlite3_stmt* checkStmt = nullptr;
    if (sqlite3_prepare_v2(db_, checkSql, -1, &checkStmt, nullptr) != SQLITE_OK) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }

    std::string urlUtf8 = WideToUtf8(url);
    std::string titleUtf8 = WideToUtf8(title);
    int64_t now = GetCurrentUnixTimestamp();

    sqlite3_bind_text(checkStmt, 1, urlUtf8.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(checkStmt) == SQLITE_ROW) {
        int64_t existingId = sqlite3_column_int64(checkStmt, 0);
        int count = sqlite3_column_int(checkStmt, 1);
        sqlite3_finalize(checkStmt);

        const char* updateSql = "UPDATE history SET title = ?, visited_at = ?, visit_count = ? WHERE id = ?;";
        sqlite3_stmt* updateStmt = nullptr;
        if (sqlite3_prepare_v2(db_, updateSql, -1, &updateStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(updateStmt, 1, titleUtf8.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(updateStmt, 2, now);
            sqlite3_bind_int(updateStmt, 3, count + 1);
            sqlite3_bind_int64(updateStmt, 4, existingId);
            bool ok = (sqlite3_step(updateStmt) == SQLITE_DONE);
            sqlite3_finalize(updateStmt);
            if (ok && sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr) == SQLITE_OK) {
                return true;
            }
        }
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }
    sqlite3_finalize(checkStmt);

    const char* insertSql = "INSERT INTO history (url, title, visited_at, visit_count) VALUES (?, ?, ?, 1);";
    sqlite3_stmt* insertStmt = nullptr;
    if (sqlite3_prepare_v2(db_, insertSql, -1, &insertStmt, nullptr) != SQLITE_OK) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }

    sqlite3_bind_text(insertStmt, 1, urlUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(insertStmt, 2, titleUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(insertStmt, 3, now);

    bool ok = (sqlite3_step(insertStmt) == SQLITE_DONE);
    sqlite3_finalize(insertStmt);
    if (!ok || sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr) != SQLITE_OK) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }
    return true;
}

std::vector<HistoryItem> DatabaseManager::SearchHistory(const std::wstring& query, int limit) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<HistoryItem> results;
    if (!db_ || privateIsolation_) return results;

    std::string sql;
    if (query.empty()) {
        sql = "SELECT id, url, title, visited_at, visit_count FROM history ORDER BY visited_at DESC LIMIT ?;";
    } else {
        sql = "SELECT id, url, title, visited_at, visit_count FROM history WHERE url LIKE ? ESCAPE '\\' OR title LIKE ? ESCAPE '\\' ORDER BY visit_count DESC, visited_at DESC LIMIT ?;";
    }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return results;

    if (query.empty()) {
        sqlite3_bind_int(stmt, 1, limit);
    } else {
        std::string pattern = "%" + EscapeLikePattern(WideToUtf8(query)) + "%";
        sqlite3_bind_text(stmt, 1, pattern.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, pattern.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 3, limit);
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        HistoryItem item;
        item.id = sqlite3_column_int64(stmt, 0);
        item.url = ColumnTextToWide(stmt, 1);
        item.title = ColumnTextToWide(stmt, 2);
        item.visitedAt = sqlite3_column_int64(stmt, 3);
        item.visitCount = sqlite3_column_int(stmt, 4);
        results.push_back(item);
    }
    sqlite3_finalize(stmt);
    return results;
}

bool DatabaseManager::DeleteHistoryItem(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    const char* sql = "DELETE FROM history WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::ClearHistory() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    return sqlite3_exec(db_, "DELETE FROM history;", nullptr, nullptr, nullptr) == SQLITE_OK;
}

bool DatabaseManager::ClearHistoryOlderThan(int64_t timestampSeconds) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    const char* sql = "DELETE FROM history WHERE visited_at < ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int64(stmt, 1, timestampSeconds);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::ClearHistoryAfter(int64_t minTimestampSeconds) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    const char* sql = "DELETE FROM history WHERE visited_at >= ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int64(stmt, 1, minTimestampSeconds);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

void DatabaseManager::SetHistoryRecordingEnabled(bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    historyRecordingEnabled_ = enabled;
}

bool DatabaseManager::IsHistoryRecordingEnabled() const {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    return historyRecordingEnabled_;
}

// Settings
bool DatabaseManager::SetSetting(const std::string& key, const std::string& value) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_) {
        memorySettings_[key] = value;
        return true;
    }
    if (!db_) return false;
    const char* sql = "INSERT INTO settings (key, value, updated_at) VALUES (?, ?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value, updated_at = excluded.updated_at;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, GetCurrentUnixTimestamp());

    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::string DatabaseManager::GetSetting(const std::string& key, const std::string& defaultValue) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_) {
        auto it = memorySettings_.find(key);
        if (it != memorySettings_.end()) {
            return it->second;
        }
    }
    if (!db_) return defaultValue;
    const char* sql = "SELECT value FROM settings WHERE key = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return defaultValue;

    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    std::string result = defaultValue;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* val = sqlite3_column_text(stmt, 0);
        if (val) {
            result = reinterpret_cast<const char*>(val);
        }
    }
    sqlite3_finalize(stmt);
    return result;
}

// Sessions
int64_t DatabaseManager::CreateSession() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return 0;
    const char* sql = "INSERT INTO sessions (created_at, last_updated_at, is_clean_shutdown) VALUES (?, ?, 0);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    int64_t now = GetCurrentUnixTimestamp();
    sqlite3_bind_int64(stmt, 1, now);
    sqlite3_bind_int64(stmt, 2, now);

    int64_t id = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) {
        id = sqlite3_last_insert_rowid(db_);
    }
    sqlite3_finalize(stmt);
    return id;
}

bool DatabaseManager::SaveSessionTabs(int64_t sessionId, const std::vector<SavedSessionTab>& tabs) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || sessionId == 0) return false;

    if (sqlite3_exec(db_, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, nullptr) != SQLITE_OK) return false;

    bool ok = true;
    const char* delSql = "DELETE FROM session_tabs WHERE session_id = ?;";
    sqlite3_stmt* delStmt = nullptr;
    if (sqlite3_prepare_v2(db_, delSql, -1, &delStmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(delStmt, 1, sessionId);
        if (sqlite3_step(delStmt) != SQLITE_DONE) ok = false;
        sqlite3_finalize(delStmt);
    } else {
        ok = false;
    }

    if (ok) {
        const char* insertSql = "INSERT INTO session_tabs (session_id, url, title, position, is_pinned, was_active) VALUES (?, ?, ?, ?, ?, ?);";
        sqlite3_stmt* insertStmt = nullptr;
        if (sqlite3_prepare_v2(db_, insertSql, -1, &insertStmt, nullptr) == SQLITE_OK) {
            for (const auto& tab : tabs) {
                std::string urlUtf8 = WideToUtf8(tab.url);
                std::string titleUtf8 = WideToUtf8(tab.title);

                sqlite3_bind_int64(insertStmt, 1, sessionId);
                sqlite3_bind_text(insertStmt, 2, urlUtf8.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insertStmt, 3, titleUtf8.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(insertStmt, 4, tab.position);
                sqlite3_bind_int(insertStmt, 5, tab.isPinned ? 1 : 0);
                sqlite3_bind_int(insertStmt, 6, tab.wasActive ? 1 : 0);

                if (sqlite3_step(insertStmt) != SQLITE_DONE) {
                    ok = false;
                    break;
                }
                sqlite3_reset(insertStmt);
            }
            sqlite3_finalize(insertStmt);
        } else {
            ok = false;
        }
    }

    if (ok) {
        const char* updateSql = "UPDATE sessions SET last_updated_at = ? WHERE id = ?;";
        sqlite3_stmt* updateStmt = nullptr;
        if (sqlite3_prepare_v2(db_, updateSql, -1, &updateStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(updateStmt, 1, GetCurrentUnixTimestamp());
            sqlite3_bind_int64(updateStmt, 2, sessionId);
            if (sqlite3_step(updateStmt) != SQLITE_DONE) ok = false;
            sqlite3_finalize(updateStmt);
        } else {
            ok = false;
        }
    }

    if (!ok || sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr) != SQLITE_OK) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return false;
    }
    return true;
}

std::vector<SavedSessionTab> DatabaseManager::GetLastSessionTabs(bool* wasCleanShutdown) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (wasCleanShutdown) *wasCleanShutdown = true;
    std::vector<SavedSessionTab> tabs;
    if (!db_ || privateIsolation_) return tabs;

    // Prefer the newest session that actually recorded tabs so an early startup crash does not erase prior tabs
    const char* sessSql =
        "SELECT s.id, s.is_clean_shutdown FROM sessions s "
        "WHERE EXISTS (SELECT 1 FROM session_tabs st WHERE st.session_id = s.id) "
        "ORDER BY s.id DESC LIMIT 1;";
    sqlite3_stmt* sessStmt = nullptr;
    if (sqlite3_prepare_v2(db_, sessSql, -1, &sessStmt, nullptr) != SQLITE_OK) return tabs;

    int64_t sessionId = 0;
    if (sqlite3_step(sessStmt) == SQLITE_ROW) {
        sessionId = sqlite3_column_int64(sessStmt, 0);
        if (wasCleanShutdown) {
            *wasCleanShutdown = (sqlite3_column_int(sessStmt, 1) != 0);
        }
    }
    sqlite3_finalize(sessStmt);

    if (sessionId == 0) return tabs;

    const char* tabSql = "SELECT id, session_id, url, title, position, is_pinned, was_active FROM session_tabs WHERE session_id = ? ORDER BY position ASC;";
    sqlite3_stmt* tabStmt = nullptr;
    if (sqlite3_prepare_v2(db_, tabSql, -1, &tabStmt, nullptr) != SQLITE_OK) return tabs;

    sqlite3_bind_int64(tabStmt, 1, sessionId);
    while (sqlite3_step(tabStmt) == SQLITE_ROW) {
        SavedSessionTab tab;
        tab.id = sqlite3_column_int64(tabStmt, 0);
        tab.sessionId = sqlite3_column_int64(tabStmt, 1);
        tab.url = ColumnTextToWide(tabStmt, 2);
        tab.title = ColumnTextToWide(tabStmt, 3);
        tab.position = sqlite3_column_int(tabStmt, 4);
        tab.isPinned = (sqlite3_column_int(tabStmt, 5) != 0);
        tab.wasActive = (sqlite3_column_int(tabStmt, 6) != 0);
        tabs.push_back(tab);
    }
    sqlite3_finalize(tabStmt);
    return tabs;
}

bool DatabaseManager::MarkCleanShutdown(int64_t sessionId) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || sessionId == 0) return false;
    const char* sql = "UPDATE sessions SET is_clean_shutdown = 1, last_updated_at = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int64(stmt, 1, GetCurrentUnixTimestamp());
    sqlite3_bind_int64(stmt, 2, sessionId);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);

    // Clear older dirty session flags once user performs an explicit clean shutdown
    sqlite3_stmt* clr = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE sessions SET is_clean_shutdown = 1 WHERE id < ? AND is_clean_shutdown = 0;", -1, &clr, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(clr, 1, sessionId);
        sqlite3_step(clr);
        sqlite3_finalize(clr);
    }
    return ok;
}

void DatabaseManager::PruneOldSessions(int keepCount) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || keepCount < 1) return;
    // Keep the most recent sessions that actually have saved tabs, plus the newest session row,
    // so rapid restarts or crashes with empty sessions never wipe the last valid session.
    const char* sql =
        "DELETE FROM sessions WHERE id NOT IN ("
        "  SELECT id FROM ("
        "    SELECT s.id FROM sessions s "
        "    WHERE EXISTS (SELECT 1 FROM session_tabs st WHERE st.session_id = s.id) "
        "    ORDER BY s.id DESC LIMIT ?"
        "  ) "
        "  UNION SELECT MAX(id) FROM sessions"
        ");";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, keepCount);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

// Site Permissions
bool DatabaseManager::SetSitePermission(const std::wstring& origin, const std::wstring& permissionType, const std::wstring& decision) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (decision.empty()) {
        if (privateIsolation_) {
            auto it = memoryPermissions_.find(origin);
            if (it != memoryPermissions_.end()) {
                it->second.erase(permissionType);
                if (it->second.empty()) {
                    memoryPermissions_.erase(it);
                }
            }
            return true;
        }
        if (!db_) return false;
        const char* delSql = "DELETE FROM site_permissions WHERE origin = ? AND permission_type = ?;";
        sqlite3_stmt* delStmt = nullptr;
        if (sqlite3_prepare_v2(db_, delSql, -1, &delStmt, nullptr) != SQLITE_OK) return false;
        std::string u8Origin = WideToUtf8(origin);
        std::string u8Perm = WideToUtf8(permissionType);
        sqlite3_bind_text(delStmt, 1, u8Origin.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(delStmt, 2, u8Perm.c_str(), -1, SQLITE_TRANSIENT);
        bool ok = (sqlite3_step(delStmt) == SQLITE_DONE);
        sqlite3_finalize(delStmt);
        return ok;
    }
    if (privateIsolation_) {
        memoryPermissions_[origin][permissionType] = decision;
        return true;
    }
    if (!db_) return false;
    const char* sql = "INSERT OR REPLACE INTO site_permissions (origin, permission_type, decision, updated_at) VALUES (?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    std::string u8Origin = WideToUtf8(origin);
    std::string u8Perm = WideToUtf8(permissionType);
    std::string u8Dec = WideToUtf8(decision);
    int64_t now = GetCurrentUnixTimestamp();

    sqlite3_bind_text(stmt, 1, u8Origin.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, u8Perm.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, u8Dec.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);

    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::wstring DatabaseManager::GetSitePermission(const std::wstring& origin, const std::wstring& permissionType) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_) {
        auto it = memoryPermissions_.find(origin);
        if (it != memoryPermissions_.end()) {
            auto pt = it->second.find(permissionType);
            if (pt != it->second.end()) {
                return pt->second;
            }
        }
        return L"";
    }
    if (!db_) return L"";
    const char* sql = "SELECT decision FROM site_permissions WHERE origin = ? AND permission_type = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return L"";

    std::string u8Origin = WideToUtf8(origin);
    std::string u8Perm = WideToUtf8(permissionType);

    sqlite3_bind_text(stmt, 1, u8Origin.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, u8Perm.c_str(), -1, SQLITE_TRANSIENT);

    std::wstring result = L"";
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        result = ColumnTextToWide(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return result;
}

std::vector<SitePermissionEntry> DatabaseManager::GetAllSitePermissions() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<SitePermissionEntry> results;
    if (privateIsolation_) {
        for (const auto& [orig, permMap] : memoryPermissions_) {
            for (const auto& [perm, dec] : permMap) {
                results.push_back({orig, perm, dec, 0});
            }
        }
        return results;
    }
    if (!db_) return results;
    const char* sql = "SELECT origin, permission_type, decision, updated_at FROM site_permissions ORDER BY updated_at DESC, origin ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SitePermissionEntry e;
        e.origin = ColumnTextToWide(stmt, 0);
        e.permissionType = ColumnTextToWide(stmt, 1);
        e.decision = ColumnTextToWide(stmt, 2);
        e.updatedAt = sqlite3_column_int64(stmt, 3);
        results.push_back(e);
    }
    sqlite3_finalize(stmt);
    return results;
}

bool DatabaseManager::ClearSitePermissions(const std::wstring& origin) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_) {
        if (origin.empty()) memoryPermissions_.clear();
        else memoryPermissions_.erase(origin);
        return true;
    }
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    if (origin.empty()) {
        const char* sql = "DELETE FROM site_permissions;";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    } else {
        const char* sql = "DELETE FROM site_permissions WHERE origin = ?;";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
        std::string u8Origin = WideToUtf8(origin);
        sqlite3_bind_text(stmt, 1, u8Origin.c_str(), -1, SQLITE_TRANSIENT);
    }
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

// Passwords & Never-Save Sites (DPAPI encrypted)
bool DatabaseManager::SavePassword(const std::wstring& origin, const std::wstring& username, const std::wstring& password) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || origin.empty() || password.empty()) return false;
    std::vector<uint8_t> encrypted = DpapiProtectString(password);
    if (encrypted.empty()) return false;

    const char* sql =
        "INSERT INTO passwords (origin, username, password_blob, updated_at) VALUES (?, ?, ?, ?) "
        "ON CONFLICT(origin, username) DO UPDATE SET password_blob = excluded.password_blob, updated_at = excluded.updated_at;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    std::string u8Orig = WideToUtf8(origin);
    std::string u8User = WideToUtf8(username);
    sqlite3_bind_text(stmt, 1, u8Orig.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, u8User.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 3, encrypted.data(), static_cast<int>(encrypted.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, GetCurrentUnixTimestamp());

    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::DeletePassword(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    const char* sql = "DELETE FROM passwords WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::ClearAllPasswords() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    return sqlite3_exec(db_, "DELETE FROM passwords;", nullptr, nullptr, nullptr) == SQLITE_OK;
}

std::vector<SavedPasswordItem> DatabaseManager::GetSavedPasswords(const std::wstring& query, bool decryptPasswords) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<SavedPasswordItem> results;
    if (!db_ || privateIsolation_) return results;

    std::string sql = query.empty()
        ? "SELECT id, origin, username, password_blob, updated_at FROM passwords ORDER BY updated_at DESC, origin ASC;"
        : "SELECT id, origin, username, password_blob, updated_at FROM passwords WHERE origin LIKE ? ESCAPE '\\' OR username LIKE ? ESCAPE '\\' ORDER BY updated_at DESC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return results;

    if (!query.empty()) {
        std::string pattern = "%" + EscapeLikePattern(WideToUtf8(query)) + "%";
        sqlite3_bind_text(stmt, 1, pattern.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, pattern.c_str(), -1, SQLITE_TRANSIENT);
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SavedPasswordItem item;
        item.id = sqlite3_column_int64(stmt, 0);
        item.origin = ColumnTextToWide(stmt, 1);
        item.username = ColumnTextToWide(stmt, 2);
        if (decryptPasswords) {
            const void* blob = sqlite3_column_blob(stmt, 3);
            int bytes = sqlite3_column_bytes(stmt, 3);
            item.password = DpapiUnprotectString(blob, bytes);
        }
        item.updatedAt = sqlite3_column_int64(stmt, 4);
        results.push_back(std::move(item));
    }
    sqlite3_finalize(stmt);
    return results;
}

std::wstring DatabaseManager::RevealPassword(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return L"";
    const char* sql = "SELECT password_blob FROM passwords WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return L"";
    sqlite3_bind_int64(stmt, 1, id);
    std::wstring plain;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const void* blob = sqlite3_column_blob(stmt, 0);
        int bytes = sqlite3_column_bytes(stmt, 0);
        plain = DpapiUnprotectString(blob, bytes);
    }
    sqlite3_finalize(stmt);
    return plain;
}

bool DatabaseManager::AddNeverSaveSite(const std::wstring& origin) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || origin.empty()) return false;
    const char* sql = "INSERT OR IGNORE INTO never_save_sites (origin, created_at) VALUES (?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string u8 = WideToUtf8(origin);
    sqlite3_bind_text(stmt, 1, u8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, GetCurrentUnixTimestamp());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::RemoveNeverSaveSite(const std::wstring& origin) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    const char* sql = "DELETE FROM never_save_sites WHERE origin = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string u8 = WideToUtf8(origin);
    sqlite3_bind_text(stmt, 1, u8.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<std::wstring> DatabaseManager::GetNeverSaveSites() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<std::wstring> results;
    if (!db_ || privateIsolation_) return results;
    const char* sql = "SELECT origin FROM never_save_sites ORDER BY origin ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        results.push_back(ColumnTextToWide(stmt, 0));
    }
    sqlite3_finalize(stmt);
    return results;
}

bool DatabaseManager::SaveFavicon(const std::wstring& hostKey, const std::vector<uint8_t>& pngBytes) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || hostKey.empty() || pngBytes.empty()) return false;
    constexpr size_t kMaxFaviconBytes = 256 * 1024;
    if (!db_ || privateIsolation_ || hostKey.empty() || pngBytes.empty() || pngBytes.size() > kMaxFaviconBytes) return false;
    const char* sql = "INSERT INTO favicons (host, icon_png, updated_at) VALUES (?, ?, ?) "
                      "ON CONFLICT(host) DO UPDATE SET icon_png=excluded.icon_png, updated_at=excluded.updated_at;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string keyUtf8 = WideToUtf8(hostKey);
    sqlite3_bind_text(stmt, 1, keyUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 2, pngBytes.data(), static_cast<int>(pngBytes.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, GetCurrentUnixTimestamp());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<uint8_t> DatabaseManager::GetFavicon(const std::wstring& hostKey) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<uint8_t> out;
    if (!db_ || hostKey.empty()) return out;
    const char* sql = "SELECT icon_png FROM favicons WHERE host = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    std::string keyUtf8 = WideToUtf8(hostKey);
    sqlite3_bind_text(stmt, 1, keyUtf8.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const uint8_t* blob = static_cast<const uint8_t*>(sqlite3_column_blob(stmt, 0));
        int bytes = sqlite3_column_bytes(stmt, 0);
        if (blob && bytes > 0) {
            out.assign(blob, blob + bytes);
        }
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<std::pair<std::wstring, std::vector<uint8_t>>> DatabaseManager::GetAllFavicons(int limit) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> results;
    if (!db_) return results;
    if (limit < 1) limit = 1;
    if (limit > 500) limit = 500;
    const char* sql = "SELECT host, icon_png FROM favicons ORDER BY updated_at DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    sqlite3_bind_int(stmt, 1, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        std::wstring host = ColumnTextToWide(stmt, 0);
        const uint8_t* blob = static_cast<const uint8_t*>(sqlite3_column_blob(stmt, 1));
        int bytes = sqlite3_column_bytes(stmt, 1);
        if (!host.empty() && blob && bytes > 0) {
            results.emplace_back(std::move(host), std::vector<uint8_t>(blob, blob + bytes));
        }
    }
    sqlite3_finalize(stmt);
    return results;
}

namespace {
std::wstring NormalizeRealtimeHostKey(const std::wstring& raw) {
    if (raw.empty() || raw.rfind(L"adenix://", 0) == 0 || raw.rfind(L"data:", 0) == 0 || raw == L"about:blank") {
        return L"";
    }
    std::wstring host = raw;
    size_t start = host.find_first_not_of(L" \t\r\n");
    if (start == std::wstring::npos) return L"";
    size_t end = host.find_last_not_of(L" \t\r\n");
    host = host.substr(start, end - start + 1);

    size_t p = host.find(L"://");
    if (p != std::wstring::npos) {
        host = host.substr(p + 3);
    }
    size_t slash = host.find(L'/');
    if (slash != std::wstring::npos) {
        host = host.substr(0, slash);
    }
    size_t atPos = host.rfind(L'@');
    if (atPos != std::wstring::npos) {
        host = host.substr(atPos + 1);
    }
    for (auto& ch : host) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    if (host.rfind(L"www.", 0) == 0) {
        host = host.substr(4);
    }
    if (host.ends_with(L":80")) host.resize(host.size() - 3);
    else if (host.ends_with(L":443")) host.resize(host.size() - 4);
    return host;
}
} // namespace

bool DatabaseManager::SetRealtimeSite(const std::wstring& hostKey, bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_) return false;
    std::wstring normalized = NormalizeRealtimeHostKey(hostKey);
    if (!db_ || normalized.empty()) return false;
    const char* sql = "INSERT INTO realtime_sites (host, enabled, updated_at) VALUES (?, ?, ?) "
                      "ON CONFLICT(host) DO UPDATE SET enabled = excluded.enabled, updated_at = excluded.updated_at;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string hUtf8 = WideToUtf8(normalized);
    sqlite3_bind_text(stmt, 1, hUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, enabled ? 1 : 0);
    sqlite3_bind_int64(stmt, 3, GetCurrentUnixTimestamp());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::DeleteRealtimeSite(const std::wstring& hostKey) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (privateIsolation_) return false;
    std::wstring normalized = NormalizeRealtimeHostKey(hostKey);
    if (!db_ || normalized.empty()) return false;
    const char* sql = "DELETE FROM realtime_sites WHERE host = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string hUtf8 = WideToUtf8(normalized);
    sqlite3_bind_text(stmt, 1, hUtf8.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::IsRealtimeSite(const std::wstring& hostKey, bool* outHasExplicit) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (outHasExplicit) *outHasExplicit = false;
    std::wstring normalized = NormalizeRealtimeHostKey(hostKey);
    if (!db_ || normalized.empty()) return false;
    const char* sql = "SELECT enabled FROM realtime_sites WHERE host = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string hUtf8 = WideToUtf8(normalized);
    sqlite3_bind_text(stmt, 1, hUtf8.c_str(), -1, SQLITE_TRANSIENT);
    bool enabled = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        if (outHasExplicit) *outHasExplicit = true;
        enabled = (sqlite3_column_int(stmt, 0) != 0);
    }
    sqlite3_finalize(stmt);
    return enabled;
}

std::vector<DatabaseManager::RealtimeSiteEntry> DatabaseManager::GetAllRealtimeSites() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<RealtimeSiteEntry> results;
    if (!db_) return results;
    const char* sql = "SELECT host, enabled, updated_at FROM realtime_sites ORDER BY updated_at DESC, host ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        RealtimeSiteEntry e;
        e.host = ColumnTextToWide(stmt, 0);
        e.enabled = (sqlite3_column_int(stmt, 1) != 0);
        e.updatedAt = sqlite3_column_int64(stmt, 2);
        if (!e.host.empty()) {
            results.push_back(std::move(e));
        }
    }
    sqlite3_finalize(stmt);
    return results;
}

bool DatabaseManager::AddReadingListItem(const std::wstring& title, const std::wstring& url) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || url.empty() || privateIsolation_) return false;
    const char* sql = "INSERT INTO reading_list (title, url, is_read, created_at) "
                      "VALUES (?, ?, 0, ?) "
                      "ON CONFLICT(url) DO UPDATE SET title = excluded.title, is_read = 0, created_at = excluded.created_at;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string tUtf8 = WideToUtf8(title.empty() ? url : title);
    std::string uUtf8 = WideToUtf8(url);
    sqlite3_bind_text(stmt, 1, tUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, uUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, GetCurrentUnixTimestamp());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::SetReadingListRead(int64_t id, bool isRead) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || id <= 0) return false;
    const char* sql = "UPDATE reading_list SET is_read = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(stmt, 1, isRead ? 1 : 0);
    sqlite3_bind_int64(stmt, 2, id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::DeleteReadingListItem(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || id <= 0) return false;
    const char* sql = "DELETE FROM reading_list WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE) && (sqlite3_changes(db_) > 0);
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<DatabaseManager::ReadingListItem> DatabaseManager::GetReadingList(bool includeRead) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<ReadingListItem> results;
    if (!db_) return results;
    const char* sql = includeRead
        ? "SELECT id, title, url, is_read, created_at FROM reading_list ORDER BY is_read ASC, created_at DESC LIMIT 200;"
        : "SELECT id, title, url, is_read, created_at FROM reading_list WHERE is_read = 0 ORDER BY created_at DESC LIMIT 200;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ReadingListItem item;
        item.id = sqlite3_column_int64(stmt, 0);
        item.title = ColumnTextToWide(stmt, 1);
        item.url = ColumnTextToWide(stmt, 2);
        item.isRead = (sqlite3_column_int(stmt, 3) != 0);
        item.createdAt = sqlite3_column_int64(stmt, 4);
        results.push_back(std::move(item));
    }
    sqlite3_finalize(stmt);
    return results;
}

std::wstring DatabaseManager::BuildVideoWatchKey(const std::wstring& rawUrl) {
    if (rawUrl.empty()) return L"";
    std::wstring low = rawUrl;
    for (auto& ch : low) ch = static_cast<wchar_t>(::towlower(ch));
    if (low.rfind(L"https://", 0) != 0 && low.rfind(L"http://", 0) != 0) {
        return L"";
    }
    size_t schemeEnd = low.find(L"://");
    if (schemeEnd == std::wstring::npos) return L"";
    std::wstring rest = rawUrl.substr(schemeEnd + 3);
    size_t slashPos = rest.find(L'/');
    std::wstring host = (slashPos == std::wstring::npos) ? rest : rest.substr(0, slashPos);
    std::wstring pathAndQuery = (slashPos == std::wstring::npos) ? L"/" : rest.substr(slashPos);
    for (auto& ch : host) ch = static_cast<wchar_t>(::towlower(ch));
    if (host.rfind(L"www.", 0) == 0) host = host.substr(4);
    if (host.rfind(L"m.", 0) == 0) host = host.substr(2);
    size_t hashPos = pathAndQuery.find(L'#');
    if (hashPos != std::wstring::npos) pathAndQuery = pathAndQuery.substr(0, hashPos);
    size_t qPos = pathAndQuery.find(L'?');
    std::wstring path = (qPos == std::wstring::npos) ? pathAndQuery : pathAndQuery.substr(0, qPos);
    std::wstring query = (qPos == std::wstring::npos) ? L"" : pathAndQuery.substr(qPos + 1);

    // Canonicalize YouTube video IDs so ?v=ID&t=12s&list=... always resolves to the same watch entry
    if (host == L"youtube.com" || host == L"youtu.be") {
        if (host == L"youtu.be" && path.size() > 1) {
            std::wstring vid = path.substr(1);
            size_t s = vid.find(L'/');
            if (s != std::wstring::npos) vid = vid.substr(0, s);
            if (!vid.empty()) return L"youtube:" + vid;
        }
        std::wstring pathLow = path;
        for (auto& ch : pathLow) ch = static_cast<wchar_t>(::towlower(ch));
        if (pathLow == L"/watch" && !query.empty()) {
            size_t start = 0;
            while (start < query.size()) {
                size_t amp = query.find(L'&', start);
                std::wstring part = (amp == std::wstring::npos) ? query.substr(start) : query.substr(start, amp - start);
                if (part.rfind(L"v=", 0) == 0 && part.size() > 2) {
                    return L"youtube:" + part.substr(2);
                }
                if (amp == std::wstring::npos) break;
                start = amp + 1;
            }
        }
        if (pathLow.rfind(L"/shorts/", 0) == 0 && path.size() > 8) {
            std::wstring vid = path.substr(8);
            size_t s = vid.find(L'/');
            if (s != std::wstring::npos) vid = vid.substr(0, s);
            if (!vid.empty()) return L"youtube:" + vid;
        }
    }
    if (path.size() > 1 && path.back() == L'/') path.pop_back();
    std::wstring key = host + path;
    if (key.size() > 380) key.resize(380);
    return key;
}

bool DatabaseManager::SaveVideoWatchProgress(const std::wstring& videoKey,
                                             const std::wstring& url,
                                             const std::wstring& title,
                                             double positionSec,
                                             double durationSec) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || videoKey.empty() || url.empty()) return false;
    std::wstring lowUrl = url;
    for (auto& ch : lowUrl) ch = static_cast<wchar_t>(::towlower(ch));
    if (lowUrl.rfind(L"https://", 0) != 0 && lowUrl.rfind(L"http://", 0) != 0) return false;
    if (!(positionSec >= 0.0) || positionSec > 86400.0 * 7.0) return false;
    if (!(durationSec >= 0.0) || durationSec > 86400.0 * 7.0) durationSec = 0.0;

    // Remove finished videos (>=97% or <=10s left) so completed videos start fresh next time
    if (durationSec >= 20.0 && (positionSec >= durationSec * 0.97 || (durationSec - positionSec) <= 10.0)) {
        return DeleteVideoWatchItem(videoKey);
    }
    // Skip trivial starts (<5s)
    if (positionSec < 5.0) return false;

    const char* sql =
        "INSERT INTO video_watch_history (video_key, url, title, position_sec, duration_sec, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(video_key) DO UPDATE SET "
        "url = excluded.url, title = excluded.title, position_sec = excluded.position_sec, "
        "duration_sec = excluded.duration_sec, updated_at = excluded.updated_at;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string kUtf8 = WideToUtf8(videoKey);
    std::string uUtf8 = WideToUtf8(url);
    std::string tUtf8 = WideToUtf8(title.empty() ? url : title);
    if (tUtf8.size() > 300) tUtf8.resize(300);
    sqlite3_bind_text(stmt, 1, kUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, uUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, tUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 4, positionSec);
    sqlite3_bind_double(stmt, 5, durationSec);
    sqlite3_bind_int64(stmt, 6, GetCurrentUnixTimestamp());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);

    if (ok) {
        sqlite3_exec(db_,
            "DELETE FROM video_watch_history WHERE video_key NOT IN ("
            "SELECT video_key FROM video_watch_history ORDER BY updated_at DESC LIMIT 300);",
            nullptr, nullptr, nullptr);
    }
    return ok;
}

bool DatabaseManager::GetVideoWatchProgress(const std::wstring& videoKey, VideoWatchItem* outItem) const {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || videoKey.empty() || !outItem) return false;
    const char* sql =
        "SELECT video_key, url, title, position_sec, duration_sec, updated_at "
        "FROM video_watch_history WHERE video_key = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string kUtf8 = WideToUtf8(videoKey);
    sqlite3_bind_text(stmt, 1, kUtf8.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        outItem->videoKey = ColumnTextToWide(stmt, 0);
        outItem->url = ColumnTextToWide(stmt, 1);
        outItem->title = ColumnTextToWide(stmt, 2);
        outItem->positionSec = sqlite3_column_double(stmt, 3);
        outItem->durationSec = sqlite3_column_double(stmt, 4);
        outItem->updatedAt = sqlite3_column_int64(stmt, 5);
        found = (outItem->positionSec >= 5.0);
    }
    sqlite3_finalize(stmt);
    return found;
}

std::vector<DatabaseManager::VideoWatchItem> DatabaseManager::GetVideoWatchHistory(const std::wstring& query, int limit) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    std::vector<VideoWatchItem> results;
    if (!db_ || privateIsolation_) return results;
    if (limit <= 0) limit = 100;
    if (limit > 300) limit = 300;
    const bool hasQuery = !query.empty();
    const char* sql = hasQuery
        ? "SELECT video_key, url, title, position_sec, duration_sec, updated_at "
          "FROM video_watch_history WHERE title LIKE ? OR url LIKE ? "
          "ORDER BY updated_at DESC LIMIT ?;"
        : "SELECT video_key, url, title, position_sec, duration_sec, updated_at "
          "FROM video_watch_history ORDER BY updated_at DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    if (hasQuery) {
        std::string pat = "%" + WideToUtf8(query) + "%";
        sqlite3_bind_text(stmt, 1, pat.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, pat.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 3, limit);
    } else {
        sqlite3_bind_int(stmt, 1, limit);
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        VideoWatchItem item;
        item.videoKey = ColumnTextToWide(stmt, 0);
        item.url = ColumnTextToWide(stmt, 1);
        item.title = ColumnTextToWide(stmt, 2);
        item.positionSec = sqlite3_column_double(stmt, 3);
        item.durationSec = sqlite3_column_double(stmt, 4);
        item.updatedAt = sqlite3_column_int64(stmt, 5);
        results.push_back(std::move(item));
    }
    sqlite3_finalize(stmt);
    return results;
}

bool DatabaseManager::DeleteVideoWatchItem(const std::wstring& videoKey) {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_ || videoKey.empty()) return false;
    const char* sql = "DELETE FROM video_watch_history WHERE video_key = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string kUtf8 = WideToUtf8(videoKey);
    sqlite3_bind_text(stmt, 1, kUtf8.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool DatabaseManager::ClearVideoWatchHistory() {
    std::lock_guard<std::recursive_mutex> lock(dbMutex_);
    if (!db_ || privateIsolation_) return false;
    return sqlite3_exec(db_, "DELETE FROM video_watch_history;", nullptr, nullptr, nullptr) == SQLITE_OK;
}

} // namespace adenix
