package biz.adenix.browser

import android.app.Activity
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.SharedPreferences
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.UUID

data class BrowserProfile(
    val id: String,
    val name: String,
    val avatarEmoji: String = "🌐",
    val passwordHash: String? = null,
    val passwordSalt: String? = null,
    val createdAt: Long = System.currentTimeMillis()
) {
    val isLocked: Boolean
        get() = !passwordHash.isNullOrBlank()
}

/**
 * Multi-Profile manager with per-profile isolated WebView storage (`setDataDirectorySuffix`),
 * scoped Bookmarks, Tabs, Browsing History, Video History, and optional salted SHA-256 password lock.
 */
object ProfileManager {
    const val DEFAULT_PROFILE_ID = "default"
    private const val PREFS_NAME = "adenix_profiles_prefs"
    private const val KEY_PROFILES_JSON = "profiles_json"
    private const val KEY_ACTIVE_PROFILE_ID = "active_profile_id"
    private const val KEY_PENDING_UNLOCK_ID = "pending_unlock_id"
    private const val KEY_PENDING_UNLOCK_TS = "pending_unlock_ts"

    private fun ensureDefault(list: MutableList<BrowserProfile>) {
        if (list.none { it.id == DEFAULT_PROFILE_ID }) {
            list.add(
                0,
                BrowserProfile(
                    id = DEFAULT_PROFILE_ID,
                    name = "Utama",
                    avatarEmoji = "🌐",
                    createdAt = 0L
                )
            )
        }
    }

    fun getAllProfiles(context: Context): List<BrowserProfile> {
        cachedProfiles?.let { return it }
        val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val raw = prefs.getString(KEY_PROFILES_JSON, null)
        val list = mutableListOf<BrowserProfile>()
        if (!raw.isNullOrBlank()) {
            try {
                val arr = JSONArray(raw)
                for (i in 0 until arr.length()) {
                    val obj = arr.getJSONObject(i)
                    val id = obj.optString("id", "").trim()
                    if (id.isEmpty()) continue
                    list.add(
                        BrowserProfile(
                            id = id,
                            name = obj.optString("name", "Profil"),
                            avatarEmoji = obj.optString("avatarEmoji", "👤"),
                            passwordHash = obj.optString("passwordHash", "").ifBlank { null },
                            passwordSalt = obj.optString("passwordSalt", "").ifBlank { null },
                            createdAt = obj.optLong("createdAt", System.currentTimeMillis())
                        )
                    )
                }
            } catch (_: Exception) {}
        }
        ensureDefault(list)
        cachedProfiles = list.toList()
        return list
    }

    @Volatile
    private var cachedProfiles: List<BrowserProfile>? = null
    @Volatile
    private var cachedActiveProfileId: String? = null

    private fun saveProfiles(context: Context, list: List<BrowserProfile>) {
        cachedProfiles = list.toList()
        cachedActiveProfileId = null
        val arr = JSONArray()
        list.forEach { p ->
            arr.put(
                JSONObject().apply {
                    put("id", p.id)
                    put("name", p.name)
                    put("avatarEmoji", p.avatarEmoji)
                    put("passwordHash", p.passwordHash ?: "")
                    put("passwordSalt", p.passwordSalt ?: "")
                    put("createdAt", p.createdAt)
                }
            )
        }
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_PROFILES_JSON, arr.toString())
            .commit()
    }

    fun getActiveProfileId(context: Context): String {
        cachedActiveProfileId?.let { return it }
        val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val stored = prefs.getString(KEY_ACTIVE_PROFILE_ID, DEFAULT_PROFILE_ID) ?: DEFAULT_PROFILE_ID
        val profiles = getAllProfiles(context)
        val resolved = if (profiles.any { it.id == stored }) stored else DEFAULT_PROFILE_ID
        cachedActiveProfileId = resolved
        return resolved
    }

    fun getActiveProfile(context: Context): BrowserProfile {
        val id = getActiveProfileId(context)
        return getAllProfiles(context).firstOrNull { it.id == id }
            ?: BrowserProfile(DEFAULT_PROFILE_ID, context.getString(R.string.default_profile_name), "🌐")
    }

    fun getDisplayName(context: Context, profile: BrowserProfile): String {
        return if (profile.id == DEFAULT_PROFILE_ID && profile.name == "Utama") {
            context.getString(R.string.default_profile_name)
        } else {
            profile.name
        }
    }

    fun getWebViewDataSuffix(context: Context): String? {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) null else "profile_$id"
    }

    fun getBookmarksPrefsName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_bookmarks_store" else "adenix_bookmarks_store_$id"
    }

    fun getTabsSessionPrefsName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_tabs_session" else "adenix_tabs_session_$id"
    }

    fun getHistoryDbName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_history.db" else "adenix_history_$id.db"
    }

    fun getVideoHistoryDbName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_video_history.db" else "adenix_video_history_$id.db"
    }

    fun getDownloadsDbName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_downloads.db" else "adenix_downloads_$id.db"
    }

    fun getProfilePrefsName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_prefs" else "adenix_prefs_$id"
    }

    fun getProfilePrefs(context: Context): SharedPreferences {
        return context.getSharedPreferences(getProfilePrefsName(context), Context.MODE_PRIVATE)
    }

    fun getAntiBlockPrefsName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_antiblock" else "adenix_antiblock_$id"
    }

    fun getShieldsPrefsName(context: Context): String {
        val id = getActiveProfileId(context)
        return if (id == DEFAULT_PROFILE_ID) "adenix_shields_stats" else "adenix_shields_stats_$id"
    }

    fun createProfile(
        context: Context,
        name: String,
        avatarEmoji: String = "👤",
        password: String? = null
    ): BrowserProfile {
        val list = getAllProfiles(context).toMutableList()
        val cleanName = name.trim().ifBlank { "Profil ${list.size}" }
        val cleanEmoji = avatarEmoji.trim().ifBlank { "👤" }
        val newId = "p_" + UUID.randomUUID().toString().replace("-", "").take(10)
        val (salt, hash) = if (!password.isNullOrBlank()) {
            val s = generateSalt()
            s to hashPassword(password, s)
        } else {
            null to null
        }
        val profile = BrowserProfile(
            id = newId,
            name = cleanName,
            avatarEmoji = cleanEmoji,
            passwordHash = hash,
            passwordSalt = salt,
            createdAt = System.currentTimeMillis()
        )
        list.add(profile)
        saveProfiles(context, list)
        return profile
    }

    fun renameProfile(context: Context, profileId: String, newName: String): Boolean {
        val clean = newName.trim()
        if (clean.isBlank()) return false
        val list = getAllProfiles(context).toMutableList()
        val idx = list.indexOfFirst { it.id == profileId }
        if (idx < 0) return false
        list[idx] = list[idx].copy(name = clean)
        saveProfiles(context, list)
        return true
    }

    fun setPassword(context: Context, profileId: String, password: String?): Boolean {
        val list = getAllProfiles(context).toMutableList()
        val idx = list.indexOfFirst { it.id == profileId }
        if (idx < 0) return false
        val (salt, hash) = if (!password.isNullOrBlank()) {
            val s = generateSalt()
            s to hashPassword(password, s)
        } else {
            null to null
        }
        list[idx] = list[idx].copy(passwordHash = hash, passwordSalt = salt)
        saveProfiles(context, list)
        return true
    }

    fun verifyPassword(context: Context, profileId: String, inputPassword: String): Boolean {
        val profile = getAllProfiles(context).firstOrNull { it.id == profileId } ?: return false
        val expectedHash = profile.passwordHash ?: return true
        val salt = profile.passwordSalt ?: return false
        return hashPassword(inputPassword, salt) == expectedHash
    }

    fun deleteProfile(context: Context, profileId: String): Boolean {
        if (profileId == DEFAULT_PROFILE_ID) return false
        val list = getAllProfiles(context).toMutableList()
        val removed = list.removeAll { it.id == profileId }
        if (!removed) return false
        saveProfiles(context, list)

        // Purge scoped bookmarks, tabs session, settings, antiblock, shields, SQLite databases, and WebView directory
        try {
            context.getSharedPreferences("adenix_bookmarks_store_$profileId", Context.MODE_PRIVATE).edit().clear().commit()
            context.getSharedPreferences("adenix_tabs_session_$profileId", Context.MODE_PRIVATE).edit().clear().commit()
            context.getSharedPreferences("adenix_prefs_$profileId", Context.MODE_PRIVATE).edit().clear().commit()
            context.getSharedPreferences("adenix_antiblock_$profileId", Context.MODE_PRIVATE).edit().clear().commit()
            context.getSharedPreferences("adenix_shields_stats_$profileId", Context.MODE_PRIVATE).edit().clear().commit()
            context.deleteDatabase("adenix_history_$profileId.db")
            context.deleteDatabase("adenix_video_history_$profileId.db")
            context.deleteDatabase("adenix_downloads_$profileId.db")
            File(context.applicationInfo.dataDir, "app_webview_profile_$profileId").deleteRecursively()
        } catch (_: Exception) {}

        return true
    }

    fun markPendingUnlock(context: Context, profileId: String) {
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_PENDING_UNLOCK_ID, profileId)
            .putLong(KEY_PENDING_UNLOCK_TS, System.currentTimeMillis())
            .commit()
    }

    fun consumePendingUnlock(context: Context, profileId: String): Boolean {
        val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val pendingId = prefs.getString(KEY_PENDING_UNLOCK_ID, null)
        val ts = prefs.getLong(KEY_PENDING_UNLOCK_TS, 0L)
        val valid = pendingId == profileId && (System.currentTimeMillis() - ts) in 0..20000L
        if (pendingId != null) {
            prefs.edit().remove(KEY_PENDING_UNLOCK_ID).remove(KEY_PENDING_UNLOCK_TS).commit()
        }
        return valid
    }

    fun switchProfileAndRestart(activity: Activity, targetProfileId: String) {
        if (!AdenixApp.isCleanIncognitoProcess) {
            TabManager.saveSession(activity)
        }
        activity.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_ACTIVE_PROFILE_ID, targetProfileId)
            .commit()

        val launchIntent = Intent.makeRestartActivityTask(
            ComponentName(activity, MainActivity::class.java)
        )
        activity.startActivity(launchIntent)
        activity.finishAffinity()
        Runtime.getRuntime().exit(0)
    }

    private fun generateSalt(): String {
        val bytes = ByteArray(16)
        SecureRandom().nextBytes(bytes)
        return bytes.joinToString("") { "%02x".format(it) }
    }

    private fun hashPassword(password: String, salt: String): String {
        val digest = MessageDigest.getInstance("SHA-256")
            .digest("$salt:$password".toByteArray(Charsets.UTF_8))
        return digest.joinToString("") { "%02x".format(it) }
    }
}
