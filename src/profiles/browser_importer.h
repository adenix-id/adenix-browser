#pragma once

#include <string>
#include <vector>
#include <filesystem>

namespace adenix {

enum class ExternalBrowserKind {
    Chrome,
    Edge,
    Firefox
};

struct BrowserImportSummary {
    bool sourceFound = false;
    int bookmarksImported = 0;
    int historyImported = 0;
    std::wstring errorMessage;
};

class BrowserImporter {
public:
    static std::vector<ExternalBrowserKind> DetectInstalledBrowsers();

    static BrowserImportSummary ImportFromBrowser(ExternalBrowserKind kind,
                                                  bool importBookmarks = true,
                                                  bool importHistory = true);

    static BrowserImportSummary ImportFromChromiumProfile(const std::filesystem::path& profileDir,
                                                          bool importBookmarks = true,
                                                          bool importHistory = true);

    static BrowserImportSummary ImportFromFirefoxProfile(const std::filesystem::path& profileDir,
                                                         bool importBookmarks = true,
                                                         bool importHistory = true);

    static int ImportNetscapeBookmarksHtml(const std::string& htmlUtf8);
    static bool ExportNetscapeBookmarksHtml(const std::filesystem::path& outputPath);
    static bool ExportProfileDataJson(const std::filesystem::path& outputPath);
};

} // namespace adenix
