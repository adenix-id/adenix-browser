package biz.adenix.browser

import android.content.Context
import android.util.Log
import org.json.JSONArray
import org.json.JSONObject

/**
 * TabManager with session persistence across app launches & crash recovery.
 * Behavior mirrors Brave / Chrome / UC Browser:
 * - Normal tabs are automatically saved and restored when the app restarts.
 * - Incognito / Private tabs are strictly NOT persisted to disk for privacy.
 * - Tab navigation history stack tracks parent and opener relationships.
 */
object TabManager {
    val tabs = mutableListOf<TabModel>()
    var activeTabIndex: Int = 0
    val tabHistoryStack = mutableListOf<String>()

    private const val KEY_SAVED_TABS = "saved_tabs_json"
    private const val KEY_SAVED_ACTIVE_INDEX = "saved_active_index"

    fun createTab(url: String = "adenix://newtab", isPrivate: Boolean = false, parentTabId: String? = null): TabModel {
        val effectivePrivate = isPrivate || AdenixApp.isCleanIncognitoProcess
        val tab = TabModel(url = url, isPrivate = effectivePrivate, parentTabId = parentTabId)
        tabs.add(tab)
        activeTabIndex = tabs.size - 1
        recordTabVisited(tab.id)
        saveSessionAuto()
        return tab
    }

    fun recordTabVisited(tabId: String) {
        tabHistoryStack.remove(tabId)
        tabHistoryStack.add(tabId)
    }

    fun getActiveTab(): TabModel? {
        if (tabs.isEmpty()) return null
        if (activeTabIndex < 0 || activeTabIndex >= tabs.size) {
            activeTabIndex = 0
        }
        return tabs[activeTabIndex]
    }

    fun getPreviousActiveTab(): TabModel? {
        val current = getActiveTab()
        for (i in tabHistoryStack.indices.reversed()) {
            val id = tabHistoryStack[i]
            if (id != current?.id) {
                val t = tabs.firstOrNull { it.id == id }
                if (t != null) return t
            }
        }
        return null
    }

    fun destroyWebViewSafely(wv: android.webkit.WebView?) {
        if (wv == null) return
        try { (wv as? AdenixWebView)?.isActiveForegroundTab = false } catch (_: Exception) {}
        try { wv.onPause() } catch (_: Exception) {}
        try { wv.stopLoading() } catch (_: Exception) {}
        try { (wv.parent as? android.view.ViewGroup)?.removeView(wv) } catch (_: Exception) {}
        try { wv.removeJavascriptInterface("AdenixApp") } catch (_: Exception) {}
        try { wv.webChromeClient = null } catch (_: Exception) {}
        try { wv.webViewClient = android.webkit.WebViewClient() } catch (_: Exception) {}
        try { wv.clearHistory() } catch (_: Exception) {}
        try { wv.removeAllViews() } catch (_: Exception) {}
        try { wv.destroy() } catch (_: Exception) {}
    }

    /**
     * Releases all live WebView instances when an Activity is finishing permanently
     * so the singleton TabManager never holds Views parented to a destroyed Window.
     */
    fun destroyAllWebViewsKeepTabs() {
        tabs.forEach { t ->
            destroyWebViewSafely(t.webView)
            t.webView = null
        }
    }

    fun closeTab(index: Int) {
        if (index in tabs.indices) {
            val currentActiveIndex = activeTabIndex
            val tab = tabs.removeAt(index)
            tabHistoryStack.remove(tab.id)
            if (tab.isPrivate) {
                try {
                    tab.webView?.clearCache(true)
                    tab.webView?.clearHistory()
                    tab.webView?.clearFormData()
                } catch (_: Exception) {}
            }
            destroyWebViewSafely(tab.webView)
            tab.webView = null
            tab.savedState = null
            tab.thumbnail = null
            tab.favicon = null
            activeTabIndex = when {
                index == currentActiveIndex -> activeTabIndex.coerceAtMost((tabs.size - 1).coerceAtLeast(0))
                index < currentActiveIndex -> (currentActiveIndex - 1).coerceAtLeast(0)
                else -> currentActiveIndex.coerceAtMost((tabs.size - 1).coerceAtLeast(0))
            }
            if (activeTabIndex >= tabs.size) {
                activeTabIndex = (tabs.size - 1).coerceAtLeast(0)
            }
            saveSessionAuto()
        }
    }

    fun closeAllTabs() {
        tabs.forEach {
            if (it.isPrivate) {
                try {
                    it.webView?.clearCache(true)
                    it.webView?.clearHistory()
                    it.webView?.clearFormData()
                } catch (_: Exception) {}
            }
            destroyWebViewSafely(it.webView)
            it.webView = null
            it.savedState = null
            it.thumbnail = null
            it.favicon = null
        }
        tabs.clear()
        tabHistoryStack.clear()
        activeTabIndex = 0
        saveSessionAuto()
    }

    fun saveSessionAuto() {
        try {
            saveSession(AdenixApp.instance)
        } catch (_: Exception) {}
    }

    fun saveSession(context: Context) {
        if (AdenixApp.isCleanIncognitoProcess) return
        try {
            val prefs = context.getSharedPreferences(ProfileManager.getTabsSessionPrefsName(context), Context.MODE_PRIVATE)
            val nonPrivateTabs = tabs.filter { !it.isPrivate }
            if (nonPrivateTabs.isEmpty()) {
                prefs.edit().remove(KEY_SAVED_TABS).remove(KEY_SAVED_ACTIVE_INDEX).apply()
                return
            }
            val array = JSONArray()
            for (tab in nonPrivateTabs) {
                val obj = JSONObject()
                obj.put("url", tab.url)
                obj.put("title", tab.title)
                obj.put("parentTabId", tab.parentTabId ?: "")
                array.put(obj)
            }
            val currentTab = getActiveTab()
            val savedActiveIndex = if (currentTab != null && !currentTab.isPrivate) {
                val idx = nonPrivateTabs.indexOf(currentTab)
                if (idx >= 0) idx else 0
            } else {
                0
            }
            prefs.edit()
                .putString(KEY_SAVED_TABS, array.toString())
                .putInt(KEY_SAVED_ACTIVE_INDEX, savedActiveIndex)
                .apply()
        } catch (e: Exception) {
            Log.w("TabManager", "saveSession failed: ${e.message}")
        }
    }

    fun restoreSession(context: Context): Boolean {
        try {
            val prefs = context.getSharedPreferences(ProfileManager.getTabsSessionPrefsName(context), Context.MODE_PRIVATE)
            val jsonStr = prefs.getString(KEY_SAVED_TABS, null) ?: return false
            val array = JSONArray(jsonStr)
            if (array.length() == 0) return false

            tabs.forEach {
                destroyWebViewSafely(it.webView)
                it.webView = null
            }
            tabs.clear()
            tabHistoryStack.clear()
            for (i in 0 until array.length()) {
                val obj = array.getJSONObject(i)
                val rawUrl = obj.optString("url", "adenix://newtab")
                val url = if (rawUrl.isBlank() || rawUrl == "about:blank") "adenix://newtab" else rawUrl
                val title = obj.optString("title", "Tab Baru")
                val parentTabId = obj.optString("parentTabId", "").ifEmpty { null }
                val tab = TabModel(title = title, url = url, isPrivate = false, parentTabId = parentTabId)
                tabs.add(tab)
                tabHistoryStack.add(tab.id)
            }
            val savedActive = prefs.getInt(KEY_SAVED_ACTIVE_INDEX, 0)
            activeTabIndex = if (savedActive in tabs.indices) savedActive else 0
            return tabs.isNotEmpty()
        } catch (e: Exception) {
            Log.w("TabManager", "restoreSession failed: ${e.message}")
            return false
        }
    }
}
