#include "download_manager.h"
#include "../utils/platform_utils.h"
#include <string>
#include <algorithm>
#include <cwctype>

namespace adenix {

namespace {
std::wstring GetUserDownloadsFolder() {
    return platform::GetUserDownloadsDir().wstring();
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}
} // namespace

DownloadManager& DownloadManager::Instance() {
    static DownloadManager instance;
    return instance;
}

DownloadManager::DownloadManager() {
    defaultDownloadDir_ = GetUserDownloadsFolder();
    uint64_t sec = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    nextId_ = 1000000000ULL + (sec % 10000000ULL) * 1000ULL;
}

DownloadManager::~DownloadManager() = default;

void DownloadManager::Initialize(const std::filesystem::path& defaultDownloadDir) {
    std::filesystem::path dirToCreate;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!defaultDownloadDir.empty()) {
            defaultDownloadDir_ = defaultDownloadDir;
        }
        dirToCreate = defaultDownloadDir_;
    }
    std::error_code ec;
    std::filesystem::create_directories(dirToCreate, ec);
}

std::filesystem::path DownloadManager::GetDefaultDownloadDir() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return defaultDownloadDir_;
}

void DownloadManager::SetDefaultDownloadDir(const std::filesystem::path& dir) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        defaultDownloadDir_ = dir;
    }
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    }
}

std::string DownloadManager::CategoryKey(DownloadCategory category) {
    switch (category) {
        case DownloadCategory::Video:    return "video";
        case DownloadCategory::Audio:    return "audio";
        case DownloadCategory::Document: return "document";
        case DownloadCategory::Image:    return "image";
        case DownloadCategory::Archive:  return "archive";
        case DownloadCategory::Program:  return "program";
        default:                         return "general";
    }
}

bool DownloadManager::ParseCategoryKey(const std::string& key, DownloadCategory& outCategory) {
    std::string k = key;
    std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    if (k == "video" || k == "videos")       { outCategory = DownloadCategory::Video;    return true; }
    if (k == "audio" || k == "music")        { outCategory = DownloadCategory::Audio;    return true; }
    if (k == "document" || k == "documents") { outCategory = DownloadCategory::Document; return true; }
    if (k == "image" || k == "images")       { outCategory = DownloadCategory::Image;    return true; }
    if (k == "archive" || k == "archives")   { outCategory = DownloadCategory::Archive;  return true; }
    if (k == "program" || k == "programs")   { outCategory = DownloadCategory::Program;  return true; }
    if (k == "general" || k == "other")      { outCategory = DownloadCategory::General;  return true; }
    return false;
}

std::wstring DownloadManager::CategoryDefaultSubfolder(DownloadCategory category) {
    switch (category) {
        case DownloadCategory::Video:    return L"Videos";
        case DownloadCategory::Audio:    return L"Audio";
        case DownloadCategory::Document: return L"Documents";
        case DownloadCategory::Image:    return L"Images";
        case DownloadCategory::Archive:  return L"Archives";
        case DownloadCategory::Program:  return L"Programs";
        default:                         return L"";
    }
}

DownloadCategory DownloadManager::ResolveCategory(const std::wstring& filename,
                                                    const std::string& mimeType) {
    std::wstring ext = ToLower(std::filesystem::path(filename).extension().wstring());
    if (ext == L".mp4" || ext == L".mkv" || ext == L".webm" || ext == L".avi" ||
        ext == L".mov" || ext == L".flv" || ext == L".wmv" || ext == L".m4v" ||
        ext == L".mpg" || ext == L".mpeg" || ext == L".3gp" || ext == L".ogv" ||
        ext == L".ts" || ext == L".m2ts") {
        return DownloadCategory::Video;
    }
    if (ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".aac" ||
        ext == L".ogg" || ext == L".oga" || ext == L".m4a" || ext == L".opus" ||
        ext == L".wma" || ext == L".mid" || ext == L".midi") {
        return DownloadCategory::Audio;
    }
    if (ext == L".pdf" || ext == L".doc" || ext == L".docx" || ext == L".xls" ||
        ext == L".xlsx" || ext == L".ppt" || ext == L".pptx" || ext == L".txt" ||
        ext == L".csv" || ext == L".rtf" || ext == L".odt" || ext == L".ods" ||
        ext == L".odp" || ext == L".epub" || ext == L".md" || ext == L".json" ||
        ext == L".xml" || ext == L".srt" || ext == L".ass" || ext == L".vtt") {
        return DownloadCategory::Document;
    }
    if (ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".webp" ||
        ext == L".gif" || ext == L".svg" || ext == L".bmp" || ext == L".ico" ||
        ext == L".tiff" || ext == L".tif" || ext == L".avif" || ext == L".heic" ||
        ext == L".heif") {
        return DownloadCategory::Image;
    }
    if (ext == L".zip" || ext == L".rar" || ext == L".7z" || ext == L".tar" ||
        ext == L".gz" || ext == L".tgz" || ext == L".bz2" || ext == L".xz" ||
        ext == L".zst") {
        return DownloadCategory::Archive;
    }
    if (ext == L".exe" || ext == L".msi" || ext == L".msix" || ext == L".apk" ||
        ext == L".appx" || ext == L".dmg" || ext == L".iso" || ext == L".deb" ||
        ext == L".rpm" || ext == L".bat" || ext == L".cmd") {
        return DownloadCategory::Program;
    }

    // Fallback to MIME type when filename has generic/missing extension
    if (!mimeType.empty()) {
        std::string m = mimeType;
        std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(::tolower(c)); });
        if (m.rfind("video/", 0) == 0) return DownloadCategory::Video;
        if (m.rfind("audio/", 0) == 0) return DownloadCategory::Audio;
        if (m.rfind("image/", 0) == 0) return DownloadCategory::Image;
        if (m == "application/pdf" ||
            m.find("officedocument") != std::string::npos ||
            m == "application/msword" ||
            m == "application/vnd.ms-excel" ||
            m == "application/vnd.ms-powerpoint" ||
            m == "application/rtf" ||
            m == "application/epub+zip" ||
            m.rfind("text/", 0) == 0) {
            return DownloadCategory::Document;
        }
        if (m == "application/zip" ||
            m == "application/x-rar-compressed" ||
            m == "application/x-7z-compressed" ||
            m == "application/gzip" ||
            m == "application/x-tar" ||
            m == "application/x-bzip2") {
            return DownloadCategory::Archive;
        }
        if (m == "application/x-msdownload" ||
            m == "application/x-msi" ||
            m == "application/vnd.android.package-archive" ||
            m == "application/x-iso9660-image") {
            return DownloadCategory::Program;
        }
    }

    return DownloadCategory::General;
}

void DownloadManager::SetSortByCategory(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    sortByCategory_ = enabled;
}

bool DownloadManager::IsSortByCategoryEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sortByCategory_;
}

void DownloadManager::SetCategoryDir(DownloadCategory category, const std::filesystem::path& dir) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (dir.empty()) {
            categoryDirs_.erase(category);
        } else {
            categoryDirs_[category] = dir;
        }
    }
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    }
}

std::filesystem::path DownloadManager::GetCategoryDir(DownloadCategory category) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = categoryDirs_.find(category);
    return (it != categoryDirs_.end()) ? it->second : std::filesystem::path{};
}

std::filesystem::path DownloadManager::ResolveTargetDirForDownload(const std::wstring& filename,
                                                                   const std::string& mimeType) const {
    std::filesystem::path resolved;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        resolved = defaultDownloadDir_;
        if (sortByCategory_) {
            DownloadCategory cat = ResolveCategory(filename, mimeType);
            auto it = categoryDirs_.find(cat);
            if (it != categoryDirs_.end() && !it->second.empty()) {
                resolved = it->second;
            } else {
                std::wstring sub = CategoryDefaultSubfolder(cat);
                if (!sub.empty() && !defaultDownloadDir_.empty()) {
                    resolved = defaultDownloadDir_ / sub;
                }
            }
        }
    }
    if (!resolved.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(resolved, ec);
    }
    return resolved;
}

std::vector<std::filesystem::path> DownloadManager::GetAllAllowedDownloadDirs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::filesystem::path> dirs;
    if (!defaultDownloadDir_.empty()) {
        dirs.push_back(defaultDownloadDir_);
    }
    for (const auto& kv : categoryDirs_) {
        if (!kv.second.empty()) {
            dirs.push_back(kv.second);
        }
    }
    return dirs;
}

bool DownloadManager::IsSafePath(const std::filesystem::path& path, const std::filesystem::path& allowedBaseDir) {
    if (path.empty() || allowedBaseDir.empty()) return false;
    // Reject NTFS Alternate Data Streams (':' anywhere after Windows drive prefix "X:")
    std::wstring rawStr = path.wstring();
    size_t colonSearchStart = (rawStr.size() >= 2 && iswalpha(rawStr[0]) && rawStr[1] == L':') ? 2 : 0;
    if (rawStr.find(L':', colonSearchStart) != std::wstring::npos) return false;

    std::error_code ec;
    auto canonicalTarget = std::filesystem::weakly_canonical(path, ec);
    if (ec) return false;

    auto canonicalBase = std::filesystem::weakly_canonical(allowedBaseDir, ec);
    if (ec) return false;

    std::wstring targetStr = ToLower(canonicalTarget.wstring());
    std::wstring baseStr = ToLower(canonicalBase.wstring());
    while (!baseStr.empty() && (baseStr.back() == L'\\' || baseStr.back() == L'/')) {
        baseStr.pop_back();
    }
    // Must be strictly inside allowedBaseDir (never the directory itself)
    if (targetStr == baseStr) return false;
    if (targetStr.size() > baseStr.size() &&
        targetStr.rfind(baseStr, 0) == 0 &&
        (targetStr[baseStr.size()] == L'\\' || targetStr[baseStr.size()] == L'/')) {
        return true;
    }
    return false;
}

namespace {
std::wstring SanitizeFilenameComponent(const std::wstring& rawFilename) {
    std::wstring clean = rawFilename;
    // Strip control chars (0x00..0x1F, 0x7F), Unicode BiDi override/spoofing chars, and forbidden path chars
    clean.erase(std::remove_if(clean.begin(), clean.end(), [](wchar_t c) {
        if (c < 0x20 || c == 0x7F) return true;
        if ((c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0x200E || c == 0x200F) return true;
        return c == L'\\' || c == L'/' || c == L':' || c == L'*' ||
               c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|';
    }), clean.end());

    // Trim leading spaces/dots and trailing spaces/dots (prevents leading-dot .bat/.exe bypass & NTFS trailing-dot quirks)
    while (!clean.empty() && (clean.front() == L' ' || clean.front() == L'\t' || clean.front() == L'.')) {
        clean.erase(clean.begin());
    }
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'\t' || clean.back() == L'.')) {
        clean.pop_back();
    }

    if (clean.empty() || clean == L"." || clean == L"..") {
        clean = L"download.bin";
    }

    // Cap filename length to stay safely under MAX_PATH while preserving extension
    constexpr size_t kMaxFilenameChars = 180;
    if (clean.size() > kMaxFilenameChars) {
        std::filesystem::path tmpP(clean);
        std::wstring ext = tmpP.extension().wstring();
        if (ext.size() > 24) ext.clear();
        size_t keepStem = (kMaxFilenameChars > ext.size()) ? (kMaxFilenameChars - ext.size()) : 16;
        clean = clean.substr(0, keepStem) + ext;
        while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) clean.pop_back();
        if (clean.empty()) clean = L"download.bin";
    }

    // Guard against Windows reserved DOS device names across multi-dot names (e.g. CON.foo.txt, CON .txt, COM0.txt)
    size_t firstDot = clean.find(L'.');
    std::wstring baseBeforeFirstDot = (firstDot != std::wstring::npos) ? clean.substr(0, firstDot) : clean;
    while (!baseBeforeFirstDot.empty() && (baseBeforeFirstDot.back() == L' ' || baseBeforeFirstDot.back() == L'\t')) {
        baseBeforeFirstDot.pop_back();
    }
    std::wstring upperBase = baseBeforeFirstDot;
    for (auto& c : upperBase) c = static_cast<wchar_t>(::towupper(c));
    bool isDosDevice = (upperBase == L"CON" || upperBase == L"PRN" || upperBase == L"AUX" || upperBase == L"NUL" ||
                        upperBase == L"CONIN$" || upperBase == L"CONOUT$");
    if (!isDosDevice && upperBase.size() == 4 &&
        (upperBase.rfind(L"COM", 0) == 0 || upperBase.rfind(L"LPT", 0) == 0)) {
        wchar_t d = upperBase[3];
        if ((d >= L'0' && d <= L'9') || d == 0x00B9 || d == 0x00B2 || d == 0x00B3) {
            isDosDevice = true;
        }
    }
    if (isDosDevice) {
        clean = L"_" + clean;
    }
    return clean;
}
} // namespace

std::filesystem::path DownloadManager::SanitizeAndDeduplicate(const std::filesystem::path& targetDir, const std::wstring& rawFilename) {
    std::wstring clean = SanitizeFilenameComponent(rawFilename);

    std::filesystem::path pClean(clean);
    std::wstring stemStr = pClean.stem().wstring();
    std::wstring extStr = pClean.extension().wstring();

    std::filesystem::path candidate = targetDir / clean;
    int counter = 1;
    std::error_code ec;
    while (counter < 10000 && std::filesystem::exists(candidate, ec) && !ec) {
        std::wstring newName = stemStr + L" (" + std::to_wstring(counter++) + L")" + extStr;
        candidate = targetDir / newName;
    }
    if (std::filesystem::exists(candidate, ec) && !ec) {
        auto ts = std::chrono::steady_clock::now().time_since_epoch().count();
        candidate = targetDir / (stemStr + L"_" + std::to_wstring(ts) + extStr);
    }
    return candidate;
}

bool DownloadManager::IsPotentiallyDangerousExtension(const std::filesystem::path& path) {
    std::wstring name = path.filename().wstring();
    // Strip NTFS ADS suffix (e.g. "file.txt:evil.exe" -> check both or flag ADS directly!)
    if (name.find(L':') != std::wstring::npos) return true;
    while (!name.empty() && (name.back() == L' ' || name.back() == L'\t' || name.back() == L'.')) {
        name.pop_back();
    }
    // Extract from last '.' even when at index 0 (so ".bat", ".exe", ".lnk" are ALWAYS caught!)
    size_t lastDot = name.rfind(L'.');
    if (lastDot == std::wstring::npos) return false;
    std::wstring ext = ToLower(name.substr(lastDot));
    static const std::wstring dangerous[] = {
        L".exe", L".msi", L".bat", L".cmd", L".ps1", L".ps1xml", L".ps2", L".ps2xml",
        L".psc1", L".psc2", L".psm1", L".vbs", L".vbe", L".js", L".jse", L".ws", L".wsc",
        L".wsf", L".wsh", L".sct", L".shs", L".shb", L".py", L".sh", L".scr", L".pif",
        L".hta", L".cpl", L".lnk", L".url", L".scf", L".reg", L".dll", L".jar", L".iso",
        L".img", L".vhd", L".vhdx", L".msix", L".appinstaller", L".application", L".chm",
        L".msc", L".com", L".inf", L".xll", L".msh", L".msh1", L".msh2", L".mshxml",
        L".msh1xml", L".msh2xml", L".docm", L".xlsm", L".pptm",
        L".search-ms", L".library-ms", L".settingcontent-ms"
    };
    for (const auto& d : dangerous) {
        if (ext == d) return true;
    }
    return false;
}

std::shared_ptr<DownloadItem> DownloadManager::FindUnlocked(uint64_t id) const {
    for (const auto& item : downloads_) {
        if (item && item->id == id) return item;
    }
    return nullptr;
}

uint64_t DownloadManager::CreateDownload(const std::wstring& url, const std::wstring& suggestedFilename, int64_t totalBytes, const std::string& mimeType) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = std::make_shared<DownloadItem>();
    item->id = nextId_++;
    item->url = url;
    item->originalFilename = suggestedFilename;
    item->totalBytes = totalBytes;
    item->receivedBytes = 0;
    item->mimeType = mimeType;
    item->state = DownloadState::InProgress;
    item->targetPath = SanitizeAndDeduplicate(defaultDownloadDir_, suggestedFilename);
    if (!defaultDownloadDir_.empty() && !IsSafePath(item->targetPath, defaultDownloadDir_)) {
        item->targetPath = SanitizeAndDeduplicate(defaultDownloadDir_, L"download.bin");
    }
    // Avoid collisions against active downloads that have not materialized on disk yet
    auto pathTaken = [&](const std::filesystem::path& p) {
        for (const auto& existing : downloads_) {
            if (existing && existing->targetPath == p) return true;
        }
        return false;
    };
    if (!defaultDownloadDir_.empty() && pathTaken(item->targetPath)) {
        std::filesystem::path stem = item->targetPath.stem();
        std::filesystem::path ext = item->targetPath.extension();
        for (int n = 1; n <= 999; ++n) {
            std::filesystem::path cand = defaultDownloadDir_ /
                (stem.wstring() + L" (" + std::to_wstring(n) + L")" + ext.wstring());
            std::error_code ec;
            if (!std::filesystem::exists(cand, ec) && !pathTaken(cand)) {
                item->targetPath = cand;
                break;
            }
        }
    }
    item->isDangerousExecutable = IsPotentiallyDangerousExtension(item->targetPath);
    item->startTimeEpoch = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    item->lastSpeedSampleTime = std::chrono::steady_clock::now();
    item->lastSpeedSampleBytes = 0;

    downloads_.push_back(item);
    return item->id;
}

void DownloadManager::SetTargetPath(uint64_t id, const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item || path.empty()) return;
    // Reject NTFS Alternate Data Streams & traversal components
    std::wstring raw = path.wstring();
    size_t colonStart = (raw.size() >= 2 && iswalpha(raw[0]) && raw[1] == L':') ? 2 : 0;
    if (raw.find(L':', colonStart) != std::wstring::npos) return;
    for (const auto& part : path) {
        if (part == L"..") return;
    }
    std::filesystem::path parent = path.parent_path();
    std::wstring cleanFname = SanitizeFilenameComponent(path.filename().wstring());
    std::filesystem::path safePath = !parent.empty()
        ? (parent / cleanFname)
        : std::filesystem::path(cleanFname);
    // If defaultDownloadDir_ is configured and parent equals defaultDownloadDir_, enforce IsSafePath boundary
    if (!defaultDownloadDir_.empty() && !parent.empty()) {
        std::error_code ec;
        if (std::filesystem::weakly_canonical(parent, ec) == std::filesystem::weakly_canonical(defaultDownloadDir_, ec)) {
            if (!IsSafePath(safePath, defaultDownloadDir_)) return;
        }
    }
    item->targetPath = safePath;
    item->isDangerousExecutable = IsPotentiallyDangerousExtension(safePath);
    item->originalFilename = safePath.filename().wstring();
}

void DownloadManager::SetActiveSegments(uint64_t id, int segments, bool canResume) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return;
    item->activeSegments = (segments > 0) ? segments : 1;
    item->canResume = canResume;
}

void DownloadManager::SetOperationControls(uint64_t id,
                                           std::function<void()> pauseAction,
                                           std::function<void()> resumeAction,
                                           std::function<void()> cancelAction,
                                           std::function<void()> pollAction) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return;
    item->pauseAction = std::move(pauseAction);
    item->resumeAction = std::move(resumeAction);
    item->cancelAction = std::move(cancelAction);
    item->pollAction = std::move(pollAction);
}

void DownloadManager::PollActiveOperations() {
    std::vector<std::function<void()>> actions;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& item : downloads_) {
            if (item &&
                (item->state == DownloadState::InProgress || item->state == DownloadState::Paused) &&
                item->pollAction) {
                actions.push_back(item->pollAction);
            }
        }
    }
    for (auto& fn : actions) {
        if (fn) fn();
    }
}

bool DownloadManager::UpdateProgress(uint64_t id, int64_t receivedBytes, int64_t totalBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item || item->state != DownloadState::InProgress) return false;

    receivedBytes = (std::max<int64_t>)(0, receivedBytes);
    auto now = std::chrono::steady_clock::now();
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - item->lastSpeedSampleTime).count();
    if (elapsedMs >= 100 && receivedBytes >= item->lastSpeedSampleBytes) {
        int64_t deltaBytes = receivedBytes - item->lastSpeedSampleBytes;
        double instBps = (static_cast<double>(deltaBytes) * 1000.0) / static_cast<double>(elapsedMs);
        int64_t newSpeed = (item->speedBytesPerSec > 0)
            ? static_cast<int64_t>(item->speedBytesPerSec * 0.4 + instBps * 0.6)
            : static_cast<int64_t>(instBps);
        item->speedBytesPerSec = (std::max<int64_t>)(0, newSpeed);
        item->lastSpeedSampleTime = now;
        item->lastSpeedSampleBytes = receivedBytes;
    }

    item->receivedBytes = receivedBytes;
    if (totalBytes > 0) {
        item->totalBytes = totalBytes;
        double pct = (static_cast<double>(receivedBytes) / static_cast<double>(totalBytes)) * 100.0;
        item->progressPercent = (std::max)(0.0, (std::min)(100.0, pct));
        if (item->speedBytesPerSec > 0 && totalBytes >= receivedBytes) {
            item->estimatedSecondsRemaining = (totalBytes - receivedBytes) / item->speedBytesPerSec;
        } else {
            item->estimatedSecondsRemaining = -1;
        }
    }
    return true;
}

bool DownloadManager::MarkPaused(uint64_t id, bool canResume) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return false;
    if (item->state == DownloadState::Completed ||
        item->state == DownloadState::Cancelled ||
        item->state == DownloadState::Failed) {
        return false;
    }
    item->state = DownloadState::Paused;
    item->isPaused = true;
    item->canResume = canResume;
    item->speedBytesPerSec = 0;
    item->estimatedSecondsRemaining = -1;
    return true;
}

bool DownloadManager::MarkResumed(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return false;
    if (item->state == DownloadState::Completed ||
        item->state == DownloadState::Cancelled) {
        return false;
    }
    item->state = DownloadState::InProgress;
    item->isPaused = false;
    item->lastSpeedSampleTime = std::chrono::steady_clock::now();
    item->lastSpeedSampleBytes = item->receivedBytes;
    return true;
}

bool DownloadManager::MarkCompleted(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return false;
    if (item->state == DownloadState::Cancelled || item->state == DownloadState::Failed) {
        return false;
    }
    std::error_code ec;
    if (!item->targetPath.empty() && std::filesystem::exists(item->targetPath, ec) && !ec) {
        auto diskSize = std::filesystem::file_size(item->targetPath, ec);
        if (!ec) {
            int64_t sz = static_cast<int64_t>(diskSize);
            if (sz > item->receivedBytes) {
                item->receivedBytes = sz;
            }
            if (item->totalBytes <= 0 || sz > item->totalBytes) {
                item->totalBytes = sz;
            }
        }
    }
    item->state = DownloadState::Completed;
    item->isPaused = false;
    item->canResume = false;
    if (item->totalBytes <= 0) {
        item->totalBytes = item->receivedBytes;
    }
    item->progressPercent = 100.0;
    item->speedBytesPerSec = 0;
    item->estimatedSecondsRemaining = 0;
    item->pauseAction = nullptr;
    item->resumeAction = nullptr;
    item->cancelAction = nullptr;
    item->pollAction = nullptr;
    return true;
}

bool DownloadManager::MarkFailed(uint64_t id, bool canResume) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return false;
    if (item->state == DownloadState::Completed ||
        item->state == DownloadState::Cancelled) return false;
    item->state = DownloadState::Failed;
    item->isPaused = false;
    item->canResume = canResume && (item->resumeAction != nullptr);
    item->speedBytesPerSec = 0;
    item->estimatedSecondsRemaining = -1;
    if (!item->canResume) {
        item->pauseAction = nullptr;
        item->resumeAction = nullptr;
        item->cancelAction = nullptr;
        item->pollAction = nullptr;
    }
    return true;
}

bool DownloadManager::CancelDownload(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return false;
    if (item->state == DownloadState::Completed) return false;
    item->state = DownloadState::Cancelled;
    item->isPaused = false;
    item->canResume = false;
    item->speedBytesPerSec = 0;
    item->estimatedSecondsRemaining = -1;
    item->pauseAction = nullptr;
    item->resumeAction = nullptr;
    item->cancelAction = nullptr;
    item->pollAction = nullptr;
    return true;
}

bool DownloadManager::RequestPause(uint64_t id) {
    std::function<void()> fn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto item = FindUnlocked(id);
        if (!item || !item->pauseAction) return false;
        fn = item->pauseAction;
    }
    fn();
    return true;
}

bool DownloadManager::RequestResume(uint64_t id) {
    std::function<void()> fn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto item = FindUnlocked(id);
        if (!item || !item->resumeAction) return false;
        fn = item->resumeAction;
    }
    fn();
    return true;
}

bool DownloadManager::RequestCancel(uint64_t id) {
    std::function<void()> fn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto item = FindUnlocked(id);
        if (!item) return false;
        fn = item->cancelAction;
    }
    if (fn) {
        fn();
        return true;
    }
    return CancelDownload(id);
}

bool DownloadManager::RemoveDownload(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::remove_if(downloads_.begin(), downloads_.end(), [id](const std::shared_ptr<DownloadItem>& item) {
        return item && item->id == id;
    });
    if (it == downloads_.end()) return false;
    downloads_.erase(it, downloads_.end());
    return true;
}

void DownloadManager::ClearSessionHistory() {
    std::lock_guard<std::mutex> lock(mutex_);
    downloads_.erase(
        std::remove_if(downloads_.begin(), downloads_.end(), [](const std::shared_ptr<DownloadItem>& item) {
            return item && item->state != DownloadState::InProgress && item->state != DownloadState::Paused;
        }),
        downloads_.end());
}

int DownloadManager::GetActiveCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    int cnt = 0;
    for (const auto& item : downloads_) {
        if (item && item->state == DownloadState::InProgress) ++cnt;
    }
    return cnt;
}

void DownloadManager::GetAggregateProgress(int* outActiveCount, int* outPausedCount, double* outPercent, bool* outIndeterminate) const {
    std::lock_guard<std::mutex> lock(mutex_);
    int active = 0;
    int paused = 0;
    double sumReceived = 0.0;
    double sumTotal = 0.0;
    bool hasUnknownTotal = false;

    for (const auto& item : downloads_) {
        if (!item) continue;
        if (item->state == DownloadState::InProgress) {
            ++active;
            if (item->totalBytes > 0) {
                sumReceived += static_cast<double>((std::max<int64_t>)(0, item->receivedBytes));
                sumTotal += static_cast<double>(item->totalBytes);
            } else {
                hasUnknownTotal = true;
            }
        } else if (item->state == DownloadState::Paused) {
            ++paused;
        }
    }

    if (outActiveCount) *outActiveCount = active;
    if (outPausedCount) *outPausedCount = paused;
    if (outPercent) {
        if (sumTotal > 0.0) {
            *outPercent = (std::max)(0.0, (std::min)(100.0, (sumReceived / sumTotal) * 100.0));
        } else {
            *outPercent = 0.0;
        }
    }
    if (outIndeterminate) {
        *outIndeterminate = (active > 0 && sumTotal == 0.0 && hasUnknownTotal);
    }
}

std::shared_ptr<DownloadItem> DownloadManager::GetDownload(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto item = FindUnlocked(id);
    if (!item) return nullptr;
    auto snap = std::make_shared<DownloadItem>(*item);
    snap->pauseAction = nullptr;
    snap->resumeAction = nullptr;
    snap->cancelAction = nullptr;
    snap->pollAction = nullptr;
    return snap;
}

std::vector<std::shared_ptr<DownloadItem>> DownloadManager::GetAllDownloads() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::shared_ptr<DownloadItem>> out;
    out.reserve(downloads_.size());
    for (const auto& item : downloads_) {
        if (!item) continue;
        auto snap = std::make_shared<DownloadItem>(*item);
        snap->pauseAction = nullptr;
        snap->resumeAction = nullptr;
        snap->cancelAction = nullptr;
        snap->pollAction = nullptr;
        out.push_back(std::move(snap));
    }
    return out;
}

} // namespace adenix
