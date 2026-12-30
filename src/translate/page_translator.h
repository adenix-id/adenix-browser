#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace adenix::translate {

struct TranslateSegment {
  int id = 0;
  std::wstring text;
};

struct TranslateBatchResult {
  bool success = false;
  std::wstring detectedSourceLang;
  std::vector<std::pair<int, std::wstring>> items;
  std::wstring errorMessage;
};

// Returns human-readable display name for a language code (e.g. "id" -> "Bahasa Indonesia").
std::wstring GetLanguageDisplayName(const std::wstring &code, bool isIndonesian = true);

// Compares a page's detected language tag (e.g. "en-US", "zh-Hans") with target language (e.g. "en", "zh-CN").
bool IsLanguageMatch(const std::wstring &pageLang, const std::wstring &targetLang);

// Escapes a wide string so it is safe inside a JSON string literal (without outer quotes).
std::wstring EscapeJsonWide(const std::wstring &str);

// Parses a JSON array of strings (e.g. ["a","b\n"]) with full \uXXXX + UTF-16 surrogate pair support.
std::vector<std::wstring> ParseJsonStringArray(const std::wstring &jsonArray);

// Parses the JSON object returned by BuildExtractScript.
bool ParseExtractResponse(const std::wstring &resultJson,
                          uint64_t &outGen,
                          std::wstring &outPageLang,
                          std::vector<std::wstring> &outTexts);

// Parses Google Translate's dj=1 JSON response (UTF-8) into detected source language and translated text.
bool ParseGoogleTranslateDj1Response(const std::string &jsonUtf8,
                                     std::wstring &outDetectedLang,
                                     std::wstring &outTranslatedText);

// Splits a combined batch translation back into `expectedCount` segments using numbered markers.
// Returns empty vector if markers were lost/corrupted and caller should fall back to smaller chunks.
std::vector<std::wstring> SplitBatchTranslation(const std::wstring &fullTranslated,
                                                size_t expectedCount);

// Groups segments into batches bounded by both item count and character budget.
std::vector<std::vector<std::pair<int, std::wstring>>> CreateBatches(
    const std::vector<TranslateSegment> &segments,
    size_t maxItems = 20,
    size_t maxChars = 1500);

// Translates a batch of segments via Google Translate (WinHTTP POST).
// Automatically retries transient errors and falls back to individual requests if marker alignment fails.
TranslateBatchResult TranslateBatchViaWinHttp(
    const std::vector<std::pair<int, std::wstring>> &batch,
    const std::wstring &targetLang,
    bool blockDirectInTorMode = false);

// JavaScript builders (all Trusted-Types safe: no innerHTML usage).
std::wstring BuildExtractAndBannerScript(uint64_t gen,
                                         const std::wstring &targetLang,
                                         const std::wstring &nonce,
                                         bool isIndonesian);

std::wstring BuildApplyBatchScript(
    uint64_t gen,
    const std::vector<std::pair<int, std::wstring>> &items);

std::wstring BuildFinishBannerScript(uint64_t gen,
                                     const std::wstring &targetLang,
                                     const std::wstring &nonce,
                                     bool success,
                                     bool isIndonesian);

std::wstring BuildRestoreScript(const std::wstring &nonce);

std::wstring BuildAutoDetectLangScript();

} // namespace adenix::translate
