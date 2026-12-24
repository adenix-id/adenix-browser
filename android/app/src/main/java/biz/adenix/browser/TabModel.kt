package biz.adenix.browser

import android.graphics.Bitmap
import android.os.Bundle
import android.webkit.WebView
import java.util.UUID

data class TabModel(
    val id: String = UUID.randomUUID().toString(),
    var title: String = "Tab Baru",
    var url: String = "adenix://newtab",
    val isPrivate: Boolean = false,
    var favicon: Bitmap? = null,
    var thumbnail: Bitmap? = null,
    var webView: WebView? = null,
    var savedState: Bundle? = null,
    var lastMediaUrl: String? = null,
    var parentTabId: String? = null,
    var youtubePoToken: String? = null,
    var youtubePoTokenVideoId: String? = null,
    @Transient var isPendingPopupTransport: Boolean = false
)

