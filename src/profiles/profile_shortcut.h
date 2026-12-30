#pragma once

#include "profile_manager.h"
#include <filesystem>
#include <string>
#include <vector>

namespace adenix {

/**
 * @brief Extracts 1-2 uppercase initials from a profile display name
 * (e.g. "Kerja" -> "K", "Habil Studio" -> "HS").
 */
std::wstring ExtractProfileInitials(const std::wstring& profileName);

/**
 * @brief Parses "#RRGGBB" into RGB bytes; falls back to cyan (#00D2FF) if invalid.
 */
void ParseProfileHexColor(const std::string& hex,
                          unsigned char& outR,
                          unsigned char& outG,
                          unsigned char& outB);

/**
 * @brief Returns the canonical shortcut path on the user's Desktop for a profile.
 */
std::filesystem::path GetDefaultProfileShortcutPath(const BrowserProfile& profile);

/**
 * @brief Locates an existing Desktop shortcut targeting `--profile="<profileId>"` if present.
 */
bool FindExistingProfileDesktopShortcut(const std::string& profileId,
                                        std::filesystem::path* outPath = nullptr);

/**
 * @brief Saves an uploaded data:image/png;base64,... avatar into `profileDir/avatar_custom.png`.
 */
bool SaveProfileCustomAvatarDataUrl(const std::filesystem::path& profileDir,
                                    const std::string& dataUrlOrBase64,
                                    std::string* outAvatarImageTag = nullptr);

/**
 * @brief Reads a saved custom avatar PNG as a data:image/png;base64,... URI for HTML UI.
 */
std::string LoadProfileCustomAvatarDataUrl(const BrowserProfile& profile,
                                           const std::filesystem::path& profileDir);

/**
 * @brief Renders a square PNG (transparent outside circle) of the profile's circular avatar
 * (person icon for default, initials, preset illustration, or uploaded custom photo).
 */
bool RenderProfileAvatarPngBytes(const BrowserProfile& profile,
                                 const std::filesystem::path& profileDir,
                                 int sizePx,
                                 std::vector<uint8_t>& outPngBytes);

/**
 * @brief Generates a multi-resolution Windows .ico for the profile using the Adenix logo
 * tinted to the profile's accent color plus a Chrome-style circular badge (photo/preset/initials/person).
 */
bool GenerateProfileShortcutIcon(const BrowserProfile& profile,
                                 const std::filesystem::path& baseLogoPngPath,
                                 const std::filesystem::path& outIcoPath,
                                 const std::filesystem::path& profileDir = {});

/**
 * @brief Creates or updates a Windows Desktop .lnk shortcut bound to `--profile="<id>"`
 * with its custom colored+initialed icon and per-profile AppUserModelID.
 */
bool CreateOrUpdateProfileDesktopShortcut(const BrowserProfile& profile,
                                          const std::filesystem::path& exePath,
                                          const std::filesystem::path& profileDir,
                                          const std::filesystem::path& baseLogoPngPath,
                                          std::filesystem::path* outShortcutPath = nullptr);

/**
 * @brief Refreshes an existing Desktop shortcut (icon, label) after profile edits, if one exists.
 */
bool SyncProfileDesktopShortcutIfPresent(const BrowserProfile& profile,
                                         const std::filesystem::path& exePath,
                                         const std::filesystem::path& profileDir,
                                         const std::filesystem::path& baseLogoPngPath);

/**
 * @brief Deletes any Desktop shortcut associated with `profileId`.
 */
bool DeleteProfileDesktopShortcut(const std::string& profileId);

/**
 * @brief Returns a per-profile AppUserModelID for Taskbar icon & grouping isolation.
 */
std::wstring BuildProfileAppUserModelId(const std::string& profileId);

/**
 * @brief Computes a deterministic non-zero window-property hash for a profile ID
 * so concurrent profile windows never collide on FindExistingWindowForProfile.
 */
uintptr_t ComputeProfileWindowHash(const std::string& profileId);

} // namespace adenix
