#include "profile_manager.h"
#include "sqlite3.h"
#include <windows.h>
#include <bcrypt.h>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <cctype>

#pragma comment(lib, "bcrypt.lib")

namespace adenix {

namespace {

std::string WideToUtf8Str(const std::wstring& wide) {
    if (wide.empty()) return "";
    int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return "";
    std::string result(size - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, &result[0], size, nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWideStr(const char* utf8) {
    if (!utf8 || !*utf8) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (size <= 0) return L"";
    std::wstring result(size - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &result[0], size);
    return result;
}

std::string ColumnTextUtf8(sqlite3_stmt* stmt, int col) {
    const unsigned char* val = sqlite3_column_text(stmt, col);
    return val ? reinterpret_cast<const char*>(val) : "";
}

std::wstring ColumnTextWide(sqlite3_stmt* stmt, int col) {
    const unsigned char* val = sqlite3_column_text(stmt, col);
    return val ? Utf8ToWideStr(reinterpret_cast<const char*>(val)) : L"";
}

int64_t NowUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string BytesToHex(const uint8_t* data, size_t len) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (size_t i = 0; i < len; ++i) {
        oss << std::setw(2) << static_cast<unsigned int>(data[i]);
    }
    return oss.str();
}

bool ConstantTimeEquals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

} // namespace

ProfileManager& ProfileManager::Instance() {
    static ProfileManager instance;
    return instance;
}

ProfileManager::~ProfileManager() {
    Close();
}

static bool IsWindowsReservedProfileName(const std::string& lowerId) {
    if (lowerId == "con" || lowerId == "prn" || lowerId == "aux" || lowerId == "nul") return true;
    if (lowerId.size() == 4 &&
        (lowerId.rfind("com", 0) == 0 || lowerId.rfind("lpt", 0) == 0) &&
        lowerId[3] >= '0' && lowerId[3] <= '9') {
        return true;
    }
    return false;
}

static std::string HashPasswordLegacySha256(const std::wstring& password, const std::string& saltHex) {
    std::string passUtf8 = WideToUtf8Str(password);
    std::string input = saltHex + ":" + passUtf8;
    if (!passUtf8.empty()) SecureZeroMemory(passUtf8.data(), passUtf8.size());
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    std::string digestHex;

    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        DWORD hashObjSize = 0;
        DWORD cbData = 0;
        if (BCRYPT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH,
                                             reinterpret_cast<PUCHAR>(&hashObjSize),
                                             sizeof(DWORD), &cbData, 0)) && hashObjSize > 0) {
            std::vector<uint8_t> hashObj(hashObjSize);
            std::vector<uint8_t> digest(32, 0);
            if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjSize, nullptr, 0, 0))) {
                NTSTATUS hst = input.empty()
                    ? 0
                    : BCryptHashData(hHash, reinterpret_cast<PUCHAR>(input.data()),
                                     static_cast<ULONG>(input.size()), 0);
                if (BCRYPT_SUCCESS(hst) &&
                    BCRYPT_SUCCESS(BCryptFinishHash(hHash, digest.data(), static_cast<ULONG>(digest.size()), 0))) {
                    digestHex = BytesToHex(digest.data(), digest.size());
                }
                BCryptDestroyHash(hHash);
            }
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    if (!input.empty()) SecureZeroMemory(input.data(), input.size());
    return digestHex;
}

std::string ProfileManager::SanitizeProfileId(const std::string& rawId) {
    if (rawId.empty() || rawId.size() > 64) return "";
    std::string out;
    out.reserve(rawId.size());
    for (unsigned char c : rawId) {
        if (std::isalnum(c) || c == '_' || c == '-') {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else {
            // Reject any path separators, dots, quotes, whitespace, or control chars
            return "";
        }
    }
    if (out.empty() || IsWindowsReservedProfileName(out)) return "";
    return out;
}

bool ProfileManager::IsValidAvatarImageTag(const std::string& avatarImage) {
    if (avatarImage.empty()) return true;
    if (avatarImage == "custom:avatar_custom.png") return true;
    if (avatarImage.rfind("preset:", 0) == 0) {
        std::string key = avatarImage.substr(7);
        if (key.empty() || key.size() > 40) return false;
        for (unsigned char c : key) {
            if (!std::isalnum(c) && c != '_' && c != '-') return false;
        }
        return true;
    }
    return false;
}

std::string ProfileManager::GenerateRandomSaltHex(size_t numBytes) {
    if (numBytes == 0) numBytes = 16;
    std::vector<uint8_t> buf(numBytes, 0);
    NTSTATUS st = BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()),
                                  BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!BCRYPT_SUCCESS(st)) {
        // Fail closed: never fall back to predictable tick counts for cryptographic salt
        return "";
    }
    return BytesToHex(buf.data(), buf.size());
}

std::string ProfileManager::HashPasswordWithSalt(const std::wstring& password, const std::string& saltHex) {
    if (saltHex.empty()) return "";
    std::string passUtf8 = WideToUtf8Str(password);
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    std::string result;
    constexpr ULONGLONG kIterations = 100000;

    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG))) {
        std::vector<uint8_t> derived(32, 0);
        NTSTATUS st = BCryptDeriveKeyPBKDF2(
            hAlg,
            reinterpret_cast<PUCHAR>(passUtf8.empty() ? nullptr : passUtf8.data()),
            static_cast<ULONG>(passUtf8.size()),
            reinterpret_cast<PUCHAR>(const_cast<char*>(saltHex.data())),
            static_cast<ULONG>(saltHex.size()),
            kIterations,
            derived.data(),
            static_cast<ULONG>(derived.size()),
            0);
        if (BCRYPT_SUCCESS(st)) {
            result = "pbkdf2$100000$" + BytesToHex(derived.data(), derived.size());
        }
        SecureZeroMemory(derived.data(), derived.size());
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }

    if (!passUtf8.empty()) SecureZeroMemory(passUtf8.data(), passUtf8.size());
    return result;
}

bool ProfileManager::Initialize(const std::filesystem::path& baseUserDataDir) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_) Close();

    baseUserDataDir_ = baseUserDataDir;
    std::error_code ec;
    std::filesystem::create_directories(baseUserDataDir_, ec);
    std::filesystem::create_directories(baseUserDataDir_ / "Profiles", ec);

    std::filesystem::path regDbPath = baseUserDataDir_ / "profiles_registry.db";
    auto openReg = [&]() -> bool {
        std::string pathUtf8 = WideToUtf8Str(regDbPath.wstring());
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

        bool integrityOk = false;
        sqlite3_stmt* qc = nullptr;
        int pRc = sqlite3_prepare_v2(db_, "PRAGMA quick_check(1);", -1, &qc, nullptr);
        if (pRc == SQLITE_OK) {
            int sRc = sqlite3_step(qc);
            if (sRc == SQLITE_ROW) {
                const unsigned char* txt = sqlite3_column_text(qc, 0);
                if (txt && _stricmp(reinterpret_cast<const char*>(txt), "ok") == 0) {
                    integrityOk = true;
                }
            } else if (sRc == SQLITE_BUSY || sRc == SQLITE_LOCKED) {
                integrityOk = true; // Do not quarantine busy registry!
            }
            sqlite3_finalize(qc);
        } else if (pRc == SQLITE_BUSY || pRc == SQLITE_LOCKED) {
            integrityOk = true;
        }
        if (!integrityOk) {
            sqlite3_close_v2(db_);
            db_ = nullptr;
            return false;
        }
        return ApplyMigrations();
    };

    if (!openReg()) {
        if (std::filesystem::exists(regDbPath, ec)) {
            bool confirmedCorrupt = true;
            std::string u8 = WideToUtf8Str(regDbPath.wstring());
            sqlite3* probe = nullptr;
            if (sqlite3_open_v2(u8.c_str(), &probe, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && probe) {
                sqlite3_stmt* st = nullptr;
                int pRc = sqlite3_prepare_v2(probe, "PRAGMA quick_check(1);", -1, &st, nullptr);
                if (pRc == SQLITE_OK && st) {
                    int sRc = sqlite3_step(st);
                    const unsigned char* txt = (sRc == SQLITE_ROW) ? sqlite3_column_text(st, 0) : nullptr;
                    if (sRc == SQLITE_BUSY || sRc == SQLITE_LOCKED ||
                        (txt && _stricmp(reinterpret_cast<const char*>(txt), "ok") == 0)) {
                        confirmedCorrupt = false;
                    }
                    sqlite3_finalize(st);
                } else if (pRc == SQLITE_BUSY || pRc == SQLITE_LOCKED) {
                    confirmedCorrupt = false;
                }
                sqlite3_close_v2(probe);
            } else if (probe) {
                sqlite3_close_v2(probe);
            }
            if (confirmedCorrupt) {
                std::filesystem::path backup = regDbPath;
                auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                backup += L".corrupt." + std::to_wstring(nowSec);
                std::filesystem::rename(regDbPath, backup, ec);
                std::filesystem::path wal = regDbPath; wal += L"-wal";
                std::filesystem::path shm = regDbPath; shm += L"-shm";
                if (std::filesystem::exists(wal, ec)) {
                    std::filesystem::path walBak = backup; walBak += L"-wal";
                    std::filesystem::rename(wal, walBak, ec);
                }
                std::filesystem::remove(shm, ec);
            }
        }
        if (!openReg()) {
            Close();
            return false;
        }
    }
    return EnsureDefaultProfileLocked();
}

void ProfileManager::Close() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

bool ProfileManager::IsInitialized() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return db_ != nullptr;
}

bool ProfileManager::ApplyMigrations() {
    if (!db_) return false;
    const char* sql = R"(
        CREATE TABLE IF NOT EXISTS profiles (
            id TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            avatar_emoji TEXT NOT NULL DEFAULT '👤',
            color_hex TEXT NOT NULL DEFAULT '#00D2FF',
            is_locked INTEGER NOT NULL DEFAULT 0,
            password_salt TEXT NOT NULL DEFAULT '',
            password_hash TEXT NOT NULL DEFAULT '',
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS profile_meta (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
    )";
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    if (rc != SQLITE_OK) return false;

    // Non-destructive schema migration for custom/preset profile avatar images
    char* migErr = nullptr;
    sqlite3_exec(db_, "ALTER TABLE profiles ADD COLUMN avatar_image TEXT NOT NULL DEFAULT '';", nullptr, nullptr, &migErr);
    if (migErr) sqlite3_free(migErr);
    return true;
}

bool ProfileManager::EnsureDefaultProfileLocked() {
    if (!db_) return false;
    int count = 0;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM profiles WHERE id='default';", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }

    if (count == 0) {
        const char* ins = "INSERT INTO profiles(id, name, avatar_emoji, color_hex, is_locked, password_salt, password_hash, created_at) "
                          "VALUES('default', 'Default', '👤', '#00D2FF', 0, '', '', ?);";
        if (sqlite3_prepare_v2(db_, ins, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, NowUnixSeconds());
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }

    std::error_code ec;
    std::filesystem::create_directories(GetProfileDirectory("default"), ec);

    // Ensure active_profile_id exists
    std::string active = GetActiveProfileId();
    if (active.empty()) {
        SetActiveProfileId("default");
    }
    return true;
}

std::string ProfileManager::GetFolderNameForId(const std::string& id) const {
    std::string clean = SanitizeProfileId(id);
    if (clean.empty() || clean == "default") return "Default";
    return clean;
}

std::filesystem::path ProfileManager::GetProfileDirectory(const std::string& id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return baseUserDataDir_ / "Profiles" / GetFolderNameForId(id);
}

std::vector<BrowserProfile> ProfileManager::GetProfiles() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<BrowserProfile> result;
    if (!db_) return result;

    const char* sql = "SELECT id, name, avatar_emoji, color_hex, is_locked, created_at, COALESCE(avatar_image, '') FROM profiles ORDER BY (id='default') DESC, created_at ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            BrowserProfile p;
            p.id = ColumnTextUtf8(stmt, 0);
            p.name = ColumnTextWide(stmt, 1);
            p.avatarEmoji = ColumnTextWide(stmt, 2);
            p.colorHex = ColumnTextUtf8(stmt, 3);
            p.isLocked = (sqlite3_column_int(stmt, 4) != 0);
            p.createdAt = sqlite3_column_int64(stmt, 5);
            p.avatarImage = ColumnTextUtf8(stmt, 6);
            result.push_back(std::move(p));
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

bool ProfileManager::GetProfile(const std::string& id, BrowserProfile* outProfile) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || !outProfile) return false;

    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty()) return false;
    const char* sql = "SELECT id, name, avatar_emoji, color_hex, is_locked, created_at, COALESCE(avatar_image, '') FROM profiles WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    bool found = false;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cleanId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            outProfile->id = ColumnTextUtf8(stmt, 0);
            outProfile->name = ColumnTextWide(stmt, 1);
            outProfile->avatarEmoji = ColumnTextWide(stmt, 2);
            outProfile->colorHex = ColumnTextUtf8(stmt, 3);
            outProfile->isLocked = (sqlite3_column_int(stmt, 4) != 0);
            outProfile->createdAt = sqlite3_column_int64(stmt, 5);
            outProfile->avatarImage = ColumnTextUtf8(stmt, 6);
            found = true;
        }
        sqlite3_finalize(stmt);
    }
    return found;
}

std::string ProfileManager::GetActiveProfileId() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return "default";

    std::string activeId = "default";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM profile_meta WHERE key='active_profile_id';", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            std::string val = ColumnTextUtf8(stmt, 0);
            std::string cleanVal = SanitizeProfileId(val);
            if (!cleanVal.empty()) activeId = cleanVal;
        }
        sqlite3_finalize(stmt);
    }

    BrowserProfile check;
    if (!GetProfile(activeId, &check)) {
        return "default";
    }
    return activeId;
}

bool ProfileManager::SetActiveProfileId(const std::string& id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty()) return false;
    BrowserProfile check;
    if (!GetProfile(cleanId, &check)) return false;

    sqlite3_stmt* stmt = nullptr;
    const char* sql = "INSERT INTO profile_meta(key, value) VALUES('active_profile_id', ?) "
                      "ON CONFLICT(key) DO UPDATE SET value=excluded.value;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, cleanId.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool ProfileManager::CreateProfile(const std::wstring& name,
                                   const std::wstring& avatarEmoji,
                                   const std::string& colorHex,
                                   const std::wstring& password,
                                   BrowserProfile* outCreated,
                                   const std::string& avatarImage) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || name.empty()) return false;

    int64_t ts = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::string id = "prof_" + std::to_string(ts);

    BrowserProfile existing;
    int suffix = 1;
    while (GetProfile(id, &existing)) {
        id = "prof_" + std::to_string(ts) + "_" + std::to_string(suffix++);
    }

    std::string safeAvatarImage = IsValidAvatarImageTag(avatarImage) ? avatarImage : "";
    std::wstring cleanEmoji = avatarEmoji.empty() ? L"👤" : avatarEmoji;
    std::string cleanColor = colorHex.empty() ? "#00D2FF" : colorHex;
    bool locked = !password.empty();
    std::string salt = locked ? GenerateRandomSaltHex(16) : "";
    std::string hash = (locked && !salt.empty()) ? HashPasswordWithSalt(password, salt) : "";
    if (locked && hash.empty()) return false;

    int64_t createdSec = NowUnixSeconds();
    const char* sql = "INSERT INTO profiles(id, name, avatar_emoji, color_hex, is_locked, password_salt, password_hash, created_at, avatar_image) "
                      "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    std::string nameUtf8 = WideToUtf8Str(name);
    std::string emojiUtf8 = WideToUtf8Str(cleanEmoji);
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, nameUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, emojiUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, cleanColor.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 5, locked ? 1 : 0);
    sqlite3_bind_text(stmt, 6, salt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 8, createdSec);
    sqlite3_bind_text(stmt, 9, safeAvatarImage.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return false;

    std::error_code ec;
    std::filesystem::create_directories(GetProfileDirectory(id), ec);

    if (outCreated) {
        outCreated->id = id;
        outCreated->name = name;
        outCreated->avatarEmoji = cleanEmoji;
        outCreated->colorHex = cleanColor;
        outCreated->avatarImage = safeAvatarImage;
        outCreated->isLocked = locked;
        outCreated->createdAt = createdSec;
    }
    return true;
}

bool ProfileManager::UpdateProfile(const std::string& id,
                                   const std::wstring& name,
                                   const std::wstring& avatarEmoji,
                                   const std::string& colorHex,
                                   const std::string* optAvatarImage) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || name.empty()) return false;
    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty()) return false;
    if (optAvatarImage && !IsValidAvatarImageTag(*optAvatarImage)) return false;

    const char* sql = optAvatarImage
        ? "UPDATE profiles SET name=?, avatar_emoji=?, color_hex=?, avatar_image=? WHERE id=?;"
        : "UPDATE profiles SET name=?, avatar_emoji=?, color_hex=? WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    std::string nameUtf8 = WideToUtf8Str(name);
    std::string emojiUtf8 = WideToUtf8Str(avatarEmoji.empty() ? L"👤" : avatarEmoji);
    std::string cleanColor = colorHex.empty() ? "#00D2FF" : colorHex;

    sqlite3_bind_text(stmt, 1, nameUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, emojiUtf8.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, cleanColor.c_str(), -1, SQLITE_TRANSIENT);
    if (optAvatarImage) {
        sqlite3_bind_text(stmt, 4, optAvatarImage->c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 5, cleanId.c_str(), -1, SQLITE_TRANSIENT);
    } else {
        sqlite3_bind_text(stmt, 4, cleanId.c_str(), -1, SQLITE_TRANSIENT);
    }

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE && sqlite3_changes(db_) > 0;
}

bool ProfileManager::SetProfileAvatarImage(const std::string& id, const std::string& avatarImage) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty() || !IsValidAvatarImageTag(avatarImage)) return false;
    const char* sql = "UPDATE profiles SET avatar_image=? WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, avatarImage.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, cleanId.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE && sqlite3_changes(db_) > 0;
}

bool ProfileManager::SetProfilePassword(const std::string& id,
                                        const std::wstring& currentPassword,
                                        const std::wstring& newPassword) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty()) return false;

    BrowserProfile p;
    if (!GetProfile(cleanId, &p)) return false;
    if (p.isLocked && !VerifyProfilePassword(cleanId, currentPassword)) {
        return false;
    }

    bool lockEnabled = !newPassword.empty();
    std::string newSalt = lockEnabled ? GenerateRandomSaltHex(16) : "";
    std::string newHash = (lockEnabled && !newSalt.empty()) ? HashPasswordWithSalt(newPassword, newSalt) : "";
    if (lockEnabled && newHash.empty()) return false;

    const char* sql = "UPDATE profiles SET is_locked=?, password_salt=?, password_hash=? WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int(stmt, 1, lockEnabled ? 1 : 0);
    sqlite3_bind_text(stmt, 2, newSalt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, newHash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, cleanId.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool ProfileManager::VerifyProfilePassword(const std::string& id, const std::wstring& password) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty()) return false;

    const char* sql = "SELECT is_locked, password_salt, password_hash FROM profiles WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cleanId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            bool locked = (sqlite3_column_int(stmt, 0) != 0);
            if (!locked) {
                ok = true;
            } else {
                std::string salt = ColumnTextUtf8(stmt, 1);
                std::string storedHash = ColumnTextUtf8(stmt, 2);
                if (!salt.empty() && !storedHash.empty()) {
                    bool isPbkdf2 = (storedHash.rfind("pbkdf2$", 0) == 0);
                    std::string computed = isPbkdf2
                        ? HashPasswordWithSalt(password, salt)
                        : HashPasswordLegacySha256(password, salt);
                    ok = !computed.empty() && ConstantTimeEquals(computed, storedHash);
                    if (ok && !isPbkdf2) {
                        // Seamlessly upgrade legacy SHA-256 profile hashes to 100k-iteration PBKDF2
                        std::string newSalt = GenerateRandomSaltHex(16);
                        std::string newHash = !newSalt.empty() ? HashPasswordWithSalt(password, newSalt) : "";
                        if (!newHash.empty()) {
                            sqlite3_stmt* upStmt = nullptr;
                            if (sqlite3_prepare_v2(db_, "UPDATE profiles SET password_salt=?, password_hash=? WHERE id=?;", -1, &upStmt, nullptr) == SQLITE_OK) {
                                sqlite3_bind_text(upStmt, 1, newSalt.c_str(), -1, SQLITE_TRANSIENT);
                                sqlite3_bind_text(upStmt, 2, newHash.c_str(), -1, SQLITE_TRANSIENT);
                                sqlite3_bind_text(upStmt, 3, cleanId.c_str(), -1, SQLITE_TRANSIENT);
                                sqlite3_step(upStmt);
                                sqlite3_finalize(upStmt);
                            }
                        }
                    }
                }
            }
        }
        sqlite3_finalize(stmt);
    }
    return ok;
}

bool ProfileManager::DeleteProfile(const std::string& id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    std::string cleanId = SanitizeProfileId(id);
    if (cleanId.empty() || cleanId == "default") return false;

    auto all = GetProfiles();
    if (all.size() <= 1) return false;

    bool wasActive = (GetActiveProfileId() == cleanId);
    std::filesystem::path dir = GetProfileDirectory(cleanId);
    // Guard: if another Adenix window currently locks adenix.db in this profile, refuse destructive deletion
    std::filesystem::path profDbPath = dir / "adenix.db";
    std::error_code lockEc;
    if (std::filesystem::exists(profDbPath, lockEc)) {
        HANDLE hLock = CreateFileW(profDbPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hLock == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION) {
            return false; // Profile actively in use!
        }
        if (hLock != INVALID_HANDLE_VALUE) CloseHandle(hLock);
    }
    std::filesystem::path profilesRoot = baseUserDataDir_ / "Profiles";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM profiles WHERE id=?;", -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(stmt, 1, cleanId.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE || sqlite3_changes(db_) == 0) return false;

    if (wasActive) {
        SetActiveProfileId("default");
    } else {
        // Also clear any stale meta pointer referencing deleted profile
        sqlite3_stmt* mStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE profile_meta SET value='default' WHERE key='active_profile_id' AND value=?;", -1, &mStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(mStmt, 1, cleanId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_step(mStmt);
            sqlite3_finalize(mStmt);
        }
    }

    std::error_code ec;
    if (!dir.empty() && std::filesystem::exists(dir, ec) && !std::filesystem::is_symlink(dir, ec)) {
        auto canonDir = std::filesystem::weakly_canonical(dir, ec);
        auto canonRoot = std::filesystem::weakly_canonical(profilesRoot, ec);
        if (!ec && canonDir != canonRoot &&
            canonDir.wstring().rfind(canonRoot.wstring(), 0) == 0) {
            std::filesystem::remove_all(canonDir, ec);
        }
    }
    return true;
}

} // namespace adenix
