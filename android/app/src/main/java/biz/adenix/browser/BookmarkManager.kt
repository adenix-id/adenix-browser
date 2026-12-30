package biz.adenix.browser

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.util.UUID

data class BookmarkItem(
    val id: String,
    val title: String,
    val url: String,
    val timestamp: Long
)

object BookmarkManager {
    private const val KEY_BOOKMARKS = "bookmarks_list"

    private fun prefs(context: Context) = context.getSharedPreferences(
        ProfileManager.getBookmarksPrefsName(context),
        Context.MODE_PRIVATE
    )

    fun getAllBookmarks(context: Context): List<BookmarkItem> {
        val jsonStr = prefs(context).getString(KEY_BOOKMARKS, "[]") ?: "[]"
        val list = mutableListOf<BookmarkItem>()
        try {
            val arr = JSONArray(jsonStr)
            for (i in 0 until arr.length()) {
                val obj = arr.getJSONObject(i)
                list.add(
                    BookmarkItem(
                        id = obj.optString("id", UUID.randomUUID().toString()),
                        title = obj.optString("title", "Halaman"),
                        url = obj.optString("url", ""),
                        timestamp = obj.optLong("timestamp", System.currentTimeMillis())
                    )
                )
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
        return list.sortedByDescending { it.timestamp }
    }

    fun isBookmarked(context: Context, url: String): Boolean {
        if (url.isBlank() || url.startsWith("adenix://") || url.startsWith("about:")) return false
        val cleanUrl = cleanUrl(url)
        return getAllBookmarks(context).any { cleanUrl(it.url) == cleanUrl }
    }

    fun addBookmark(context: Context, title: String, url: String): Boolean {
        if (url.isBlank() || url.startsWith("adenix://") || url.startsWith("about:")) return false
        val current = getAllBookmarks(context).toMutableList()
        val clean = cleanUrl(url)
        if (current.any { cleanUrl(it.url) == clean }) {
            return false // Already exists
        }

        val effectiveTitle = if (title.isBlank()) url else title
        current.add(0, BookmarkItem(UUID.randomUUID().toString(), effectiveTitle, url, System.currentTimeMillis()))
        saveList(context, current)
        return true
    }

    fun removeBookmark(context: Context, url: String): Boolean {
        val current = getAllBookmarks(context).toMutableList()
        val clean = cleanUrl(url)
        val removed = current.removeAll { cleanUrl(it.url) == clean }
        if (removed) {
            saveList(context, current)
        }
        return removed
    }

    fun removeById(context: Context, id: String): Boolean {
        val current = getAllBookmarks(context).toMutableList()
        val removed = current.removeAll { it.id == id }
        if (removed) {
            saveList(context, current)
        }
        return removed
    }

    fun clearAll(context: Context) {
        prefs(context).edit().remove(KEY_BOOKMARKS).apply()
    }

    private fun saveList(context: Context, list: List<BookmarkItem>) {
        val arr = JSONArray()
        list.forEach { item ->
            val obj = JSONObject().apply {
                put("id", item.id)
                put("title", item.title)
                put("url", item.url)
                put("timestamp", item.timestamp)
            }
            arr.put(obj)
        }
        prefs(context).edit().putString(KEY_BOOKMARKS, arr.toString()).apply()
    }

    private fun cleanUrl(url: String): String {
        return url.trim().trimEnd('/')
    }
}

