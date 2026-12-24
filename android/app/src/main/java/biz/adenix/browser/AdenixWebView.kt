package biz.adenix.browser

import android.content.Context
import android.util.AttributeSet
import android.view.View
import android.webkit.WebView

/**
 * AdenixWebView - Enhanced WebView subclass enabling uninterrupted background audio & video playback.
 * 
 * By intercepting window visibility changes and spoofing View.VISIBLE when background playback is active,
 * Chromium's underlying AwContents / RenderViewHost continues running HTML5 audio/video streams
 * without pausing when the user presses Home, locks the screen, or navigates to other apps.
 */
class AdenixWebView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0
) : WebView(context, attrs, defStyleAttr) {

    @Volatile
    var isActiveForegroundTab: Boolean = true

    @Volatile
    private var cachedBgPlayback: Boolean? = null

    fun refreshBackgroundPlaybackPref() {
        cachedBgPlayback = ProfileManager.getProfilePrefs(context)
            .getBoolean("pref_background_playback", true)
    }

    private fun shouldKeepBackgroundAwake(): Boolean {
        if (!isActiveForegroundTab) return false
        val cached = cachedBgPlayback
        if (cached != null) return cached
        return try {
            val v = ProfileManager.getProfilePrefs(context)
                .getBoolean("pref_background_playback", true)
            cachedBgPlayback = v
            v
        } catch (_: Exception) {
            true
        }
    }

    override fun onWindowVisibilityChanged(visibility: Int) {
        if (visibility != View.VISIBLE && shouldKeepBackgroundAwake()) {
            super.onWindowVisibilityChanged(View.VISIBLE)
            return
        }
        super.onWindowVisibilityChanged(visibility)
    }

    override fun dispatchWindowVisibilityChanged(visibility: Int) {
        if (visibility != View.VISIBLE && shouldKeepBackgroundAwake()) {
            super.dispatchWindowVisibilityChanged(View.VISIBLE)
            return
        }
        super.dispatchWindowVisibilityChanged(visibility)
    }

    override fun onVisibilityChanged(changedView: View, visibility: Int) {
        if (visibility != View.VISIBLE && shouldKeepBackgroundAwake()) {
            super.onVisibilityChanged(changedView, View.VISIBLE)
            return
        }
        super.onVisibilityChanged(changedView, visibility)
    }
}

