package biz.adenix.browser

import android.annotation.SuppressLint
import android.content.Context
import android.net.Uri
import android.webkit.CookieManager
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.net.URI
import java.net.URLDecoder
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

data class VideoQualityOption(
    val label: String,
    val resolution: String,
    val videoUrl: String,
    val audioUrl: String? = null,
    val extension: String = "mp4",
    val sizeFormatted: String? = null,
    val isAudioOnly: Boolean = false,
    val totalSizeBytes: Long = 0L,
    val fallbackDirectUrl: String? = null,
    val userAgent: String? = null,
    val referer: String? = null
)

data class YouTubeSessionCapture(
    val streamingDataJson: String,
    val jsUrl: String,
    val poToken: String,
    val userAgent: String,
    val referer: String
)

object VideoDownloadHelper {

    const val DESKTOP_CHROME_UA =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

    private val baseJsCache = ConcurrentHashMap<String, String>()
    private val cipherMutex = Mutex()
    private var cipherWebView: WebView? = null
    private var cipherLoadedJsUrl: String? = null
    @Volatile
    private var activePatchedCipherJs: String? = null
    private val cipherPageDoneCallback = AtomicReference<(() -> Unit)?>(null)

    private val INVIDIOUS_INSTANCES = listOf(
        "https://inv.nadeko.net",
        "https://invidious.nerdvpn.de",
        "https://invidious.jing.rocks",
        "https://vid.priv.au",
        "https://yt.chocolatemoo53.com",
        "https://y.com.sb",
        "https://api.piped.private.coffee"
    )

    private data class InnertubeClientConfig(
        val clientName: String,
        val clientVersion: String,
        val deviceMake: String,
        val deviceModel: String,
        val osName: String,
        val osVersion: String,
        val androidSdkVersion: Int? = null,
        val userAgent: String
    )

    private val ANDROID_VR_CLIENT = InnertubeClientConfig(
        clientName = "ANDROID_VR",
        clientVersion = "1.60.19",
        deviceMake = "Oculus",
        deviceModel = "Quest 3",
        osName = "Android",
        osVersion = "12",
        androidSdkVersion = 32,
        userAgent = "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 12; Quest 3 Build/SQ3A.220605.009.A1) gzip"
    )

    private val IOS_CLIENT = InnertubeClientConfig(
        clientName = "IOS",
        clientVersion = "20.10.4",
        deviceMake = "Apple",
        deviceModel = "iPhone16,2",
        osName = "iPhone",
        osVersion = "18.3.2.22D82",
        userAgent = "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X)"
    )

    private val INNERTUBE_CLIENTS = listOf(ANDROID_VR_CLIENT, IOS_CLIENT)

    fun extractYouTubeId(url: String): String {
        if (url.isBlank()) return ""
        try {
            val uri = Uri.parse(url)
            val host = (uri.host ?: "").lowercase()

            if (host.contains("youtu.be")) {
                return uri.lastPathSegment ?: ""
            }

            if (host.contains("youtube.com")) {
                val v = uri.getQueryParameter("v")
                if (!v.isNullOrEmpty()) return v

                val path = uri.path ?: ""
                if (path.contains("/shorts/")) {
                    return path.substringAfter("/shorts/").substringBefore("/").substringBefore("?")
                }
                if (path.contains("/embed/")) {
                    return path.substringAfter("/embed/").substringBefore("/").substringBefore("?")
                }
            }
        } catch (_: Exception) {}

        // Fallback regex
        val regex = Regex("(?:v=|/videos/|/embed/|/shorts/|youtu\\.be/|/v/)([a-zA-Z0-9_-]{11})")
        return regex.find(url)?.groupValues?.get(1) ?: ""
    }

    /**
     * Clean up a captured videoplayback URL by removing chunk range constraints so it downloads the whole stream.
     */
    fun cleanVideoPlaybackUrl(url: String): String {
        if (!url.contains("videoplayback")) return url
        return url.replace(Regex("&range=[^&]*"), "")
            .replace(Regex("\\?range=[^&]*&"), "?")
    }

    private fun normalizeResolution(rawRes: String): String {
        if (rawRes.isBlank()) return ""
        val match = Regex("(\\d{3,4})p?", RegexOption.IGNORE_CASE).find(rawRes.trim())
        return if (match != null) "${match.groupValues[1]}p" else rawRes.trim()
    }

    private fun qualityBadge(res: String): String {
        return when (res) {
            "2160p" -> "4K Ultra HD"
            "1440p" -> "2K Quad HD"
            "1080p" -> "Full HD"
            "720p" -> "HD"
            "480p" -> "SD"
            "360p" -> "Standar"
            "240p" -> "Hemat Kuota"
            "144p" -> "Minimal"
            else -> res
        }
    }

    private suspend fun callInnertubePlayer(
        client: okhttp3.OkHttpClient,
        cfg: InnertubeClientConfig,
        videoId: String
    ): List<VideoQualityOption> {
        try {
            val clientJson = JSONObject().apply {
                put("clientName", cfg.clientName)
                put("clientVersion", cfg.clientVersion)
                put("deviceMake", cfg.deviceMake)
                put("deviceModel", cfg.deviceModel)
                put("osName", cfg.osName)
                put("osVersion", cfg.osVersion)
                if (cfg.androidSdkVersion != null) {
                    put("androidSdkVersion", cfg.androidSdkVersion)
                }
                put("hl", "id")
                put("gl", "ID")
            }
            val payload = JSONObject().apply {
                put("videoId", videoId)
                put("context", JSONObject().put("client", clientJson))
            }.toString()

            val req = Request.Builder()
                .url("https://www.youtube.com/youtubei/v1/player?prettyPrint=false")
                .post(payload.toRequestBody("application/json; charset=utf-8".toMediaType()))
                .header("User-Agent", cfg.userAgent)
                .header("Accept", "application/json")
                .build()

            client.newCall(req).execute().use { resp ->
                if (!resp.isSuccessful) return emptyList()
                val bodyStr = resp.body?.string() ?: return emptyList()
                val json = JSONObject(bodyStr)
                val status = json.optJSONObject("playabilityStatus")?.optString("status", "") ?: ""
                if (status.isNotEmpty() && status != "OK") return emptyList()
                val streamingData = json.optJSONObject("streamingData") ?: return emptyList()
                return parseInvidiousResponse(streamingData)
            }
        } catch (_: Exception) {
            return emptyList()
        }
    }

    /**
     * Try ANDROID_VR Innertube first (returns direct full-stream CDN URLs that need no PO Token).
     */
    suspend fun fetchYouTubeViaAndroidVr(videoId: String): List<VideoQualityOption> = withContext(Dispatchers.IO) {
        if (videoId.isBlank()) return@withContext emptyList()
        val client = AntiBlockEngine.getClient().newBuilder()
            .connectTimeout(3000, TimeUnit.MILLISECONDS)
            .readTimeout(4500, TimeUnit.MILLISECONDS)
            .build()
        callInnertubePlayer(client, ANDROID_VR_CLIENT, videoId)
    }

    /**
     * Fetch m.youtube.com/watch?v=... on IO thread to extract MWEB streamingData and base.js URL
     * when the active WebView DOM hasn't populated ytInitialPlayerResponse for the current SPA video.
     */
    suspend fun fetchMwebWatchData(videoId: String): Pair<String, String>? = withContext(Dispatchers.IO) {
        if (videoId.isBlank()) return@withContext null
        try {
            val client = AntiBlockEngine.getClient().newBuilder()
                .connectTimeout(4000, TimeUnit.MILLISECONDS)
                .readTimeout(6000, TimeUnit.MILLISECONDS)
                .build()

            val watchUrl = "https://m.youtube.com/watch?v=$videoId"
            val ua = AntiBlockEngine.defaultUserAgent
                ?: "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
            val reqBuilder = Request.Builder()
                .url(watchUrl)
                .header("User-Agent", ua)
                .header("Accept-Language", "id-ID,id;q=0.9,en;q=0.8")
            try {
                val cookies = CookieManager.getInstance().getCookie(watchUrl)
                if (!cookies.isNullOrBlank()) reqBuilder.header("Cookie", cookies)
            } catch (_: Exception) {}

            client.newCall(reqBuilder.build()).execute().use { resp ->
                if (!resp.isSuccessful) return@withContext null
                val html = resp.body?.string() ?: return@withContext null
                val playerJsonStr = extractJsonObjectAfterMarker(html, "ytInitialPlayerResponse")
                    ?: return@withContext null
                val playerObj = JSONObject(playerJsonStr)
                val streamingData = playerObj.optJSONObject("streamingData") ?: return@withContext null
                val jsMatch = Regex(""""jsUrl"\s*:\s*"([^"]+)"""").find(html)
                    ?: Regex("""src="(/s/player/[^"]+base\.js)"""").find(html)
                val jsPath = jsMatch?.groupValues?.get(1) ?: ""
                val fullJsUrl = if (jsPath.startsWith("/")) "https://m.youtube.com$jsPath" else jsPath
                Pair(streamingData.toString(), fullJsUrl)
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun extractJsonObjectAfterMarker(html: String, marker: String): String? {
        val start = Regex("""${Regex.escape(marker)}\s*=\s*\{""").find(html)?.range?.last ?: return null
        var depth = 0
        var inString = false
        var escape = false
        for (i in start until html.length) {
            val ch = html[i]
            if (escape) {
                escape = false
                continue
            }
            if (ch == '\\' && inString) {
                escape = true
                continue
            }
            if (ch == '"') {
                inString = !inString
                continue
            }
            if (!inString) {
                if (ch == '{') depth++
                else if (ch == '}') {
                    depth--
                    if (depth == 0) {
                        return html.substring(start, i + 1)
                    }
                }
            }
        }
        return null
    }

    private fun parseCipherParams(cipher: String): Triple<String, String, String>? {
        if (cipher.isBlank()) return null
        var url = ""
        var s = ""
        var sp = "sig"
        try {
            for (part in cipher.split("&")) {
                val eq = part.indexOf('=')
                if (eq <= 0) continue
                val k = part.substring(0, eq)
                val v = URLDecoder.decode(part.substring(eq + 1), "UTF-8")
                when (k) {
                    "url" -> url = v
                    "s" -> s = v
                    "sp" -> if (v.isNotBlank()) sp = v
                }
            }
        } catch (_: Exception) {}
        return if (url.isNotBlank()) Triple(url, sp, s) else null
    }

    private fun findSignatureDecipherFnName(baseJs: String): String? {
        val modern = Regex("""([a-zA-Z0-9_$]+)=function\([^)]*\)\{[a-zA-Z0-9_$]+=new g\.[a-zA-Z0-9_$]+\([^)]+\);[a-zA-Z0-9_$]+\.set\(["']alr["'],["']yes["']\)""")
            .find(baseJs)?.groupValues?.get(1)
        if (!modern.isNullOrBlank()) return modern

        val classic = Regex("""([a-zA-Z0-9_$]+)=function\(([a-zA-Z0-9_$]+)\)\{\2=\2\.split\(["']{2}\);.{5,250}return \2\.join\(["']{2}\)\}""")
            .find(baseJs)?.groupValues?.get(1)
        return classic
    }

    @SuppressLint("SetJavaScriptEnabled")
    private suspend fun ensureCipherWebViewReady(
        appContext: Context,
        fullJsUrl: String,
        patchedJs: String
    ): WebView? = withContext(Dispatchers.Main) {
        if (cipherWebView == null) {
            cipherWebView = WebView(appContext).apply {
                settings.javaScriptEnabled = true
                settings.domStorageEnabled = false
                settings.loadsImagesAutomatically = false
                settings.blockNetworkImage = true
                webViewClient = object : WebViewClient() {
                    override fun shouldInterceptRequest(view: WebView?, request: WebResourceRequest?): WebResourceResponse? {
                        val reqUrl = request?.url?.toString() ?: return null
                        if (reqUrl.contains("__adenix_cipher__.js")) {
                            val bytes = (activePatchedCipherJs ?: "").toByteArray(Charsets.UTF_8)
                            return WebResourceResponse("application/javascript", "UTF-8", ByteArrayInputStream(bytes))
                        }
                        return WebResourceResponse("text/plain", "UTF-8", ByteArrayInputStream(ByteArray(0)))
                    }

                    override fun onPageFinished(view: WebView?, url: String?) {
                        cipherPageDoneCallback.getAndSet(null)?.invoke()
                    }

                    override fun onRenderProcessGone(view: WebView?, detail: android.webkit.RenderProcessGoneDetail?): Boolean {
                        cipherPageDoneCallback.getAndSet(null)?.invoke()
                        try { (view?.parent as? android.view.ViewGroup)?.removeView(view) } catch (_: Exception) {}
                        try { view?.destroy() } catch (_: Exception) {}
                        cipherWebView = null
                        cipherLoadedJsUrl = null
                        return true
                    }
                }
            }
            cipherLoadedJsUrl = null
        }

        val wv = cipherWebView ?: return@withContext null
        if (cipherLoadedJsUrl != fullJsUrl) {
            activePatchedCipherJs = patchedJs
            val ok = suspendCancellableCoroutine<Boolean> { cont ->
                cipherPageDoneCallback.set {
                    if (cont.isActive) cont.resumeWith(Result.success(true))
                }
                wv.loadDataWithBaseURL(
                    "https://m.youtube.com/",
                    "<!DOCTYPE html><html><head><script src=\"https://m.youtube.com/__adenix_cipher__.js?v=${fullJsUrl.hashCode()}\"></script></head><body></body></html>",
                    "text/html",
                    "UTF-8",
                    null
                )
            }
            if (!ok) return@withContext null
            cipherLoadedJsUrl = fullJsUrl
        }
        wv
    }

    /**
     * Decipher MWEB/WEB signatureCipher + n-parameter using YouTube's base.js inside an isolated
     * offscreen WebView (zero Trusted Types CSP) and attach live PO Token (pot) when available.
     */
    suspend fun decipherStreamingDataWithBaseJs(
        context: Context,
        streamingDataJson: String,
        jsUrl: String,
        poToken: String?,
        streamUserAgent: String? = null,
        streamReferer: String? = null
    ): List<VideoQualityOption> {
        val streamingObj = try {
            val raw = JSONObject(streamingDataJson)
            if (raw.has("streamingData")) raw.getJSONObject("streamingData") else raw
        } catch (_: Exception) {
            return emptyList()
        }

        data class PendingItem(val obj: JSONObject, val isAdaptive: Boolean, val url: String, val sp: String, val s: String)
        val pending = mutableListOf<PendingItem>()

        fun collectItems(arr: JSONArray?, isAdaptive: Boolean) {
            if (arr == null) return
            for (i in 0 until arr.length()) {
                val item = arr.optJSONObject(i) ?: continue
                val existingUrl = item.optString("url", "").trim()
                if (existingUrl.isNotEmpty()) {
                    if (isAdaptive && !poToken.isNullOrBlank() && !existingUrl.contains("pot=")) {
                        item.put("url", "$existingUrl&pot=${Uri.encode(poToken)}")
                    }
                    continue
                }
                val cipher = item.optString("signatureCipher", item.optString("cipher", ""))
                val parsed = parseCipherParams(cipher) ?: continue
                pending.add(PendingItem(item, isAdaptive, parsed.first, parsed.second, parsed.third))
            }
        }

        collectItems(streamingObj.optJSONArray("formats"), false)
        collectItems(streamingObj.optJSONArray("adaptiveFormats"), true)

        if (pending.isNotEmpty() && jsUrl.isNotBlank()) {
            val fullJsUrl = if (jsUrl.startsWith("/")) "https://m.youtube.com$jsUrl" else jsUrl
            val baseJs = withContext(Dispatchers.IO) {
                baseJsCache[fullJsUrl] ?: run {
                    try {
                        val client = AntiBlockEngine.getClient().newBuilder()
                            .connectTimeout(4000, TimeUnit.MILLISECONDS)
                            .readTimeout(6000, TimeUnit.MILLISECONDS)
                            .build()
                        val ua = AntiBlockEngine.defaultUserAgent
                            ?: "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
                        val req = Request.Builder()
                            .url(fullJsUrl)
                            .header("User-Agent", ua)
                            .build()
                        client.newCall(req).execute().use { resp ->
                            if (resp.isSuccessful) {
                                resp.body?.string()?.also { if (it.length > 50_000) baseJsCache[fullJsUrl] = it }
                            } else null
                        }
                    } catch (_: Exception) {
                        null
                    }
                }
            }

            if (!baseJs.isNullOrBlank()) {
                val sigFn = findSignatureDecipherFnName(baseJs)
                val endMarker = "})(_yt_player);"
                val endIdx = baseJs.lastIndexOf(endMarker)
                if (!sigFn.isNullOrBlank() && endIdx != -1) {
                    val patchedJs = baseJs.substring(0, endIdx) +
                        ";window.__adenixSig=$sigFn;g.__adenixSig=$sigFn;" +
                        baseJs.substring(endIdx)

                    val batchArr = JSONArray()
                    pending.forEachIndexed { index, p ->
                        batchArr.put(JSONObject().apply {
                            put("idx", index)
                            put("url", p.url)
                            put("sp", p.sp)
                            put("s", p.s)
                        })
                    }

                    val decipheredJson = cipherMutex.withLock {
                        withTimeoutOrNull(9000L) {
                            val wv = ensureCipherWebViewReady(context.applicationContext, fullJsUrl, patchedJs)
                                ?: return@withTimeoutOrNull null
                            val evalScript = """
                                (function() {
                                    try {
                                        var items = ${batchArr.toString()};
                                        var out = {};
                                        var fn = window.__adenixSig || (window._yt_player && window._yt_player.__adenixSig);
                                        if (typeof fn !== 'function') return '';
                                        var urlKey = null;
                                        for (var i = 0; i < items.length; i++) {
                                            var it = items[i];
                                            try {
                                                var r = fn(it.url, it.sp || 'sig', it.s || '');
                                                var resolved = '';
                                                if (typeof r === 'string') {
                                                    resolved = r;
                                                } else if (r) {
                                                    if (urlKey && typeof r[urlKey] === 'function') {
                                                        resolved = r[urlKey]();
                                                    } else {
                                                        try {
                                                            var proto = Object.getPrototypeOf(r);
                                                            var keys = proto ? Object.getOwnPropertyNames(proto) : [];
                                                            for (var k = 0; k < keys.length; k++) {
                                                                var mName = keys[k];
                                                                if (mName === 'constructor') continue;
                                                                if (typeof r[mName] === 'function' && r[mName].length === 0) {
                                                                    try {
                                                                        var cand = r[mName]();
                                                                        if (typeof cand === 'string' && cand.indexOf('http') === 0) {
                                                                            urlKey = mName;
                                                                            resolved = cand;
                                                                            break;
                                                                        }
                                                                    } catch(_) {}
                                                                }
                                                            }
                                                        } catch(_) {}
                                                        if (!resolved) {
                                                            if (typeof r.Re === 'function') resolved = r.Re();
                                                            else if (typeof r.Se === 'function') resolved = r.Se();
                                                            else resolved = String(r);
                                                        }
                                                    }
                                                }
                                                if (resolved && resolved.indexOf('http') === 0) out[it.idx] = resolved;
                                            } catch(_) {}
                                        }
                                        return JSON.stringify(out);
                                    } catch(_) { return ''; }
                                })()
                            """.trimIndent()
                            withContext(Dispatchers.Main) {
                                suspendCancellableCoroutine<String?> { cont ->
                                    wv.evaluateJavascript(evalScript) { res ->
                                        if (cont.isActive) cont.resumeWith(Result.success(res))
                                    }
                                }
                            }
                        }
                    }

                    if (!decipheredJson.isNullOrBlank() && decipheredJson != "\"\"" && decipheredJson != "null") {
                        try {
                            val unescaped = org.json.JSONTokener(decipheredJson).nextValue() as? String ?: decipheredJson
                            val outObj = JSONObject(unescaped)
                            pending.forEachIndexed { index, p ->
                                val resolvedUrl = outObj.optString(index.toString(), "").trim()
                                if (resolvedUrl.isNotEmpty()) {
                                    val finalUrl = if (p.isAdaptive && !poToken.isNullOrBlank() && !resolvedUrl.contains("pot=")) {
                                        "$resolvedUrl&pot=${Uri.encode(poToken)}"
                                    } else {
                                        resolvedUrl
                                    }
                                    p.obj.put("url", finalUrl)
                                }
                            }
                        } catch (_: Exception) {}
                    }
                }
            }
        }

        return parseInvidiousResponse(streamingObj, streamUserAgent, streamReferer)
    }

    /**
     * Load desktop YouTube in a brief muted offscreen WebView to harvest a genuine BotGuard PO Token (pot)
     * paired with its exact streamingData, jsUrl, User-Agent, and Referer for full HD downloads.
     */
    @SuppressLint("SetJavaScriptEnabled")
    suspend fun acquireDesktopYouTubeSession(context: Context, videoId: String): YouTubeSessionCapture? {
        if (videoId.isBlank()) return null
        val appCtx = context.applicationContext
        val capturedPotRef = AtomicReference<String?>(null)
        val resultDeferred = CompletableDeferred<YouTubeSessionCapture?>()
        val offscreenWvRef = AtomicReference<WebView?>(null)

        withContext(Dispatchers.Main) {
            try {
                val wv = WebView(appCtx).apply {
                    settings.javaScriptEnabled = true
                    settings.domStorageEnabled = true
                    settings.mediaPlaybackRequiresUserGesture = false
                    settings.loadsImagesAutomatically = false
                    settings.blockNetworkImage = true
                    settings.userAgentString = DESKTOP_CHROME_UA
                }
                CookieManager.getInstance().setAcceptThirdPartyCookies(wv, true)
                offscreenWvRef.set(wv)

                var extractScheduled = false
                fun tryHarvestFromDom() {
                    if (resultDeferred.isCompleted || capturedPotRef.get().isNullOrBlank()) return
                    wv.evaluateJavascript(
                        """
                        (function() {
                            try {
                                var mp = document.getElementById('movie_player');
                                if (mp && mp.mute) mp.mute();
                                var resp = (mp && mp.getPlayerResponse) ? mp.getPlayerResponse() : window.ytInitialPlayerResponse;
                                if (!resp || !resp.streamingData) return '';
                                var jsUrl = (window.ytplayer && window.ytplayer.config && window.ytplayer.config.assets && window.ytplayer.config.assets.js) || '';
                                if (!jsUrl) {
                                    var sc = document.querySelector('script[src*="base.js"]');
                                    if (sc) jsUrl = sc.getAttribute('src') || '';
                                }
                                return JSON.stringify({ streamingData: resp.streamingData, jsUrl: jsUrl });
                            } catch(_) { return ''; }
                        })()
                        """.trimIndent()
                    ) { raw ->
                        val pot = capturedPotRef.get()
                        if (!pot.isNullOrBlank() && !raw.isNullOrBlank() && raw != "null" && raw != "\"\"") {
                            try {
                                val unescaped = org.json.JSONTokener(raw).nextValue() as? String ?: raw
                                val obj = JSONObject(unescaped)
                                val sd = obj.optJSONObject("streamingData")
                                val jsPath = obj.optString("jsUrl", "")
                                if (sd != null && !resultDeferred.isCompleted) {
                                    val fullJs = if (jsPath.startsWith("/")) "https://www.youtube.com$jsPath" else jsPath
                                    resultDeferred.complete(
                                        YouTubeSessionCapture(
                                            streamingDataJson = sd.toString(),
                                            jsUrl = fullJs,
                                            poToken = pot,
                                            userAgent = DESKTOP_CHROME_UA,
                                            referer = "https://www.youtube.com/"
                                        )
                                    )
                                }
                            } catch (_: Exception) {}
                        }
                    }
                }

                wv.webViewClient = object : WebViewClient() {
                    override fun shouldInterceptRequest(view: WebView?, request: WebResourceRequest?): WebResourceResponse? {
                        val u = request?.url?.toString() ?: return null
                        val lu = u.lowercase()
                        if (lu.contains("doubleclick.net") || lu.contains("googleadservices.com") ||
                            lu.contains("googlesyndication.com") || lu.contains("/pagead/") ||
                            lu.contains("/api/stats/ads") || lu.contains("/ptracking")
                        ) {
                            return WebResourceResponse("text/plain", "UTF-8", ByteArrayInputStream(ByteArray(0)))
                        }
                        if (lu.contains("googlevideo.com/videoplayback") && lu.contains("pot=")) {
                            val pot = try { Uri.parse(u).getQueryParameter("pot") } catch (_: Exception) { null }
                            if (!pot.isNullOrBlank()) {
                                capturedPotRef.compareAndSet(null, pot)
                                wv.post { tryHarvestFromDom() }
                            }
                        }
                        return null
                    }

                    override fun onPageFinished(view: WebView?, url: String?) {
                        view?.evaluateJavascript(
                            """
                            (function() {
                                try {
                                    var vs = document.querySelectorAll('video');
                                    for (var i = 0; i < vs.length; i++) { vs[i].muted = true; }
                                    var mp = document.getElementById('movie_player');
                                    if (mp) {
                                        if (mp.mute) mp.mute();
                                        if (mp.setPlaybackQualityRange) mp.setPlaybackQualityRange('hd1080', 'hd1080');
                                        if (mp.setPlaybackQuality) mp.setPlaybackQuality('hd1080');
                                        if (mp.playVideo) mp.playVideo();
                                    }
                                } catch(_) {}
                            })();
                            """.trimIndent(),
                            null
                        )
                        if (!extractScheduled) {
                            extractScheduled = true
                            view?.postDelayed({ tryHarvestFromDom() }, 900L)
                            view?.postDelayed({ tryHarvestFromDom() }, 2000L)
                        }
                    }

                    override fun onRenderProcessGone(view: WebView?, detail: android.webkit.RenderProcessGoneDetail?): Boolean {
                        try { (view?.parent as? android.view.ViewGroup)?.removeView(view) } catch (_: Exception) {}
                        try { view?.destroy() } catch (_: Exception) {}
                        if (!resultDeferred.isCompleted) resultDeferred.complete(null)
                        return true
                    }
                }

                wv.loadUrl("https://www.youtube.com/watch?v=$videoId")
            } catch (_: Exception) {
                if (!resultDeferred.isCompleted) resultDeferred.complete(null)
            }
        }

        val captured = withTimeoutOrNull(5000L) {
            while (!resultDeferred.isCompleted) {
                delay(150L)
            }
            resultDeferred.await()
        }

        withContext(Dispatchers.Main) {
            try {
                offscreenWvRef.getAndSet(null)?.apply {
                    stopLoading()
                    destroy()
                }
            } catch (_: Exception) {}
        }

        return captured
    }

    /**
     * Fetch downloadable HLS quality options from a Master .m3u8 playlist, or return empty if already a media playlist.
     */
    suspend fun fetchHlsQualities(
        m3u8Url: String,
        referer: String? = null,
        userAgent: String? = null
    ): List<VideoQualityOption> = withContext(Dispatchers.IO) {
        val list = mutableListOf<VideoQualityOption>()
        try {
            val client = AntiBlockEngine.getClient().newBuilder()
                .connectTimeout(6000, TimeUnit.MILLISECONDS)
                .readTimeout(8000, TimeUnit.MILLISECONDS)
                .build()
            val ua = userAgent ?: AntiBlockEngine.defaultUserAgent
                ?: "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
            val reqBuilder = Request.Builder().url(m3u8Url).header("User-Agent", ua)
            if (!referer.isNullOrBlank()) reqBuilder.header("Referer", referer)

            val body = client.newCall(reqBuilder.build()).execute().use { resp ->
                if (!resp.isSuccessful) return@withContext emptyList()
                resp.body?.string() ?: return@withContext emptyList()
            }

            if (!body.contains("#EXT-X-STREAM-INF")) return@withContext emptyList()

            val lines = body.lines()
            val baseUri = URI(m3u8Url)
            val seenRes = mutableSetOf<String>()
            var i = 0
            while (i < lines.size) {
                val line = lines[i].trim()
                if (line.startsWith("#EXT-X-STREAM-INF:")) {
                    var j = i + 1
                    var streamLine = ""
                    while (j < lines.size) {
                        val candidate = lines[j].trim()
                        if (candidate.isNotEmpty() && !candidate.startsWith("#")) {
                            streamLine = candidate
                            break
                        }
                        j++
                    }
                    if (streamLine.isNotEmpty()) {
                        val resMatch = Regex("""RESOLUTION=\s*\d+x(\d+)""", RegexOption.IGNORE_CASE).find(line)
                        val height = resMatch?.groupValues?.get(1)?.toIntOrNull()
                        val bwMatch = Regex("""BANDWIDTH=\s*(\d+)""", RegexOption.IGNORE_CASE).find(line)
                        val bw = bwMatch?.groupValues?.get(1)?.toLongOrNull() ?: 0L
                        val res = when {
                            height != null && height > 0 -> "${height}p"
                            bw >= 3_500_000 -> "1080p"
                            bw >= 1_500_000 -> "720p"
                            bw >= 700_000 -> "480p"
                            else -> "360p"
                        }
                        val absUrl = try { baseUri.resolve(streamLine).toString() } catch (_: Exception) { streamLine }
                        if (seenRes.add(res) && absUrl.startsWith("http")) {
                            val badge = qualityBadge(res)
                            list.add(
                                VideoQualityOption(
                                    label = "🎬 MP4 $res ($badge • HLS)",
                                    resolution = res,
                                    videoUrl = absUrl,
                                    audioUrl = null,
                                    extension = "mp4",
                                    userAgent = ua,
                                    referer = referer
                                )
                            )
                        }
                    }
                    i = j
                }
                i++
            }
        } catch (_: Exception) {}
        sortQualities(list)
    }

    /**
     * Fetch downloadable video qualities for YouTube via YouTube Innertube API first,
     * falling back to public Invidious/Piped instances if needed.
     */
    suspend fun fetchYouTubeFormats(videoId: String): List<VideoQualityOption> = withContext(Dispatchers.IO) {
        if (videoId.isBlank()) return@withContext emptyList()

        val client = AntiBlockEngine.getClient().newBuilder()
            .connectTimeout(3500, TimeUnit.MILLISECONDS)
            .readTimeout(5000, TimeUnit.MILLISECONDS)
            .build()

        // 1. Primary: Direct YouTube Innertube player API (ANDROID_VR then IOS)
        for (cfg in INNERTUBE_CLIENTS) {
            val results = callInnertubePlayer(client, cfg, videoId)
            if (results.isNotEmpty()) {
                return@withContext results
            }
        }

        // 2. Fallback: Public Invidious / Piped instances
        for (host in INVIDIOUS_INSTANCES) {
            try {
                val isPiped = host.contains("piped")
                val apiUrl = if (isPiped) "$host/streams/$videoId" else "$host/api/v1/videos/$videoId"

                val req = Request.Builder()
                    .url(apiUrl)
                    .header("User-Agent", "Mozilla/5.0 (Linux; Android 14; Pixel 8 Pro)")
                    .header("Accept", "application/json")
                    .build()

                client.newCall(req).execute().use { resp ->
                    if (!resp.isSuccessful) return@use

                    val bodyStr = resp.body?.string() ?: return@use
                    val json = JSONObject(bodyStr)

                    val results = if (isPiped) {
                        parsePipedResponse(json)
                    } else {
                        parseInvidiousResponse(json)
                    }

                    if (results.isNotEmpty()) {
                        return@withContext results
                    }
                }
            } catch (_: Exception) {
                // Try next instance on failure
            }
        }

        emptyList()
    }

    fun mergeQualityOptions(
        primary: List<VideoQualityOption>,
        secondary: List<VideoQualityOption>
    ): List<VideoQualityOption> {
        val merged = mutableListOf<VideoQualityOption>()
        val seenKeys = mutableSetOf<String>()
        val preMuxedFallback = (primary + secondary).firstOrNull { !it.isAudioOnly && it.audioUrl == null && it.extension == "mp4" }?.videoUrl
        fun addUnique(opt: VideoQualityOption) {
            val key = if (opt.isAudioOnly) "audio" else opt.resolution
            if (seenKeys.add(key)) {
                merged.add(if (opt.fallbackDirectUrl == null && !opt.isAudioOnly && opt.audioUrl != null && preMuxedFallback != null) {
                    opt.copy(fallbackDirectUrl = preMuxedFallback)
                } else opt)
            }
        }
        primary.forEach(::addUnique)
        secondary.forEach(::addUnique)
        return sortQualities(merged)
    }

    fun parseStreamingDataJson(jsonStr: String): List<VideoQualityOption> {
        return try {
            val json = JSONObject(jsonStr)
            val directObj = if (json.has("streamingData")) json.getJSONObject("streamingData") else json
            parseInvidiousResponse(directObj)
        } catch (_: Exception) {
            emptyList()
        }
    }

    private data class AdaptiveCandidate(
        val rank: Int,
        val option: VideoQualityOption
    )

    private fun parseInvidiousResponse(
        json: JSONObject,
        streamUserAgent: String? = null,
        streamReferer: String? = null
    ): List<VideoQualityOption> {
        val list = mutableListOf<VideoQualityOption>()
        val seenRes = mutableSetOf<String>()

        val adaptive = json.optJSONArray("adaptiveFormats") ?: JSONArray()
        var bestAacAudioUrl: String? = null
        var bestAacAudioSize: Long = 0L
        var bestOpusAudioUrl: String? = null
        var bestOpusAudioSize: Long = 0L

        for (i in 0 until adaptive.length()) {
            val item = adaptive.optJSONObject(i) ?: continue
            val type = item.optString("mimeType", item.optString("type", "")).lowercase()
            val container = when {
                item.has("container") -> item.optString("container", "").lowercase()
                type.contains("mp4") || type.contains("m4a") -> "mp4"
                type.contains("webm") || type.contains("opus") -> "webm"
                else -> "mp4"
            }
            val itag = item.optString("itag", "")
            val url = item.optString("url", "").trim()
            val size = item.optLong("contentLength", item.optLong("clen", item.optLong("size", 0L)))

            if (url.isEmpty()) continue

            if (type.startsWith("audio/")) {
                if (container == "m4a" || container == "mp4" || itag == "140") {
                    if (bestAacAudioUrl == null || size > bestAacAudioSize) {
                        bestAacAudioUrl = url
                        bestAacAudioSize = size
                    }
                } else if (container == "webm" || type.contains("opus") || itag in listOf("251", "250", "249")) {
                    if (bestOpusAudioUrl == null || size > bestOpusAudioSize) {
                        bestOpusAudioUrl = url
                        bestOpusAudioSize = size
                    }
                }
            }
        }

        // 1. Format streams FIRST (Direct pre-muxed video+audio like itag=18 360p MP4)
        // Always works without muxing and without PO Token; also serves as fallback for adaptive HD streams.
        var preMuxedFallbackUrl: String? = null
        val formatStreams = json.optJSONArray("formats") ?: (json.optJSONArray("formatStreams") ?: JSONArray())
        for (i in 0 until formatStreams.length()) {
            val item = formatStreams.optJSONObject(i) ?: continue
            val rawRes = item.optString("qualityLabel", item.optString("resolution", item.optString("quality", ""))).trim()
            val res = normalizeResolution(rawRes)
            val url = item.optString("url", "").trim()
            val type = item.optString("mimeType", item.optString("type", "")).lowercase()
            val container = when {
                item.has("container") -> item.optString("container", "").lowercase()
                type.contains("mp4") || type.contains("m4a") -> "mp4"
                type.contains("webm") || type.contains("opus") -> "webm"
                else -> "mp4"
            }
            val size = item.optLong("contentLength", item.optLong("clen", item.optLong("size", 0L)))
            val hasAudio = item.has("audioQuality") || !item.optString("audioQuality", "").isEmpty() ||
                !item.optString("audioChannels", "").isEmpty() || type.contains("mp4a") || type.contains("opus")

            if (url.isNotEmpty() && res.isNotEmpty() && !seenRes.contains(res)) {
                if (hasAudio && container == "mp4" && preMuxedFallbackUrl == null) {
                    preMuxedFallbackUrl = url
                }
                seenRes.add(res)
                val audioUrl = if (hasAudio) null else if (container == "webm") (bestOpusAudioUrl ?: bestAacAudioUrl) else (bestAacAudioUrl ?: bestOpusAudioUrl)
                val audioSize = if (hasAudio) 0L else if (container == "webm") bestOpusAudioSize else bestAacAudioSize
                val totalSize = if (size > 0 && audioSize > 0) size + audioSize else size
                val sizeStr = if (totalSize > 0) DownloadManagerHelper.formatBytes(totalSize) else null
                val badge = qualityBadge(res)
                list.add(
                    VideoQualityOption(
                        label = "🎬 MP4 $res ($badge${if (hasAudio) " • Langsung" else " + Audio"})",
                        resolution = res,
                        videoUrl = url,
                        audioUrl = audioUrl,
                        extension = container,
                        sizeFormatted = sizeStr,
                        isAudioOnly = false,
                        totalSizeBytes = totalSize,
                        fallbackDirectUrl = null,
                        userAgent = streamUserAgent,
                        referer = streamReferer
                    )
                )
            }
        }

        // 2. Adaptive formats, ranking codecs per resolution so H.264/MP4 is preferred
        // for 1080p and below (universal Android MediaMuxer support) and VP9/WebM for 1440p/4K.
        val bestAdaptivePerRes = linkedMapOf<String, AdaptiveCandidate>()
        for (i in 0 until adaptive.length()) {
            val item = adaptive.optJSONObject(i) ?: continue
            val rawRes = item.optString("qualityLabel", item.optString("resolution", item.optString("quality", ""))).trim()
            val res = normalizeResolution(rawRes)
            val url = item.optString("url", "").trim()
            val type = item.optString("mimeType", item.optString("type", "")).lowercase()
            val container = when {
                item.has("container") -> item.optString("container", "").lowercase()
                type.contains("mp4") || type.contains("m4a") -> "mp4"
                type.contains("webm") || type.contains("opus") -> "webm"
                else -> "mp4"
            }
            val encoding = item.optString("encoding", "").lowercase()
            val size = item.optLong("contentLength", item.optLong("clen", item.optLong("size", 0L)))

            if (url.isEmpty() || res.isEmpty() || type.startsWith("audio/") || seenRes.contains(res)) continue

            val isAv1 = type.contains("av01") || encoding.contains("av01") || encoding.contains("av1")
            val isAvc = type.contains("avc1") || encoding.contains("h264") || encoding.contains("avc")
            val isVp9OrWebM = container == "webm" || type.contains("vp9") || type.contains("vp09") || encoding.contains("vp9") || encoding.contains("vp09") || type.contains("webm")
            val isMp4 = container == "mp4" || type.contains("mp4")

            val rank = when {
                isAvc && isMp4 -> 1
                isVp9OrWebM -> 2
                isMp4 && !isAv1 -> 3
                else -> 4
            }

            val existing = bestAdaptivePerRes[res]
            if (existing != null && existing.rank <= rank) continue

            val (pairedAudioUrl, pairedAudioSize, fileExt, labelPrefix) = if (isVp9OrWebM) {
                val aUrl = bestOpusAudioUrl ?: bestAacAudioUrl
                val aSz = if (bestOpusAudioUrl != null) bestOpusAudioSize else bestAacAudioSize
                Tuple4(aUrl, aSz, "webm", "🎬 WebM")
            } else if (isMp4 || isAvc) {
                val aUrl = bestAacAudioUrl ?: bestOpusAudioUrl
                val aSz = if (bestAacAudioUrl != null) bestAacAudioSize else bestOpusAudioSize
                Tuple4(aUrl, aSz, "mp4", "🎬 MP4")
            } else {
                continue
            }

            val totalSize = if (size > 0 && pairedAudioSize > 0) size + pairedAudioSize else size
            val sizeStr = if (totalSize > 0) DownloadManagerHelper.formatBytes(totalSize) else null
            val badge = qualityBadge(res)
            val option = VideoQualityOption(
                label = "$labelPrefix $res ($badge + Audio)",
                resolution = res,
                videoUrl = url,
                audioUrl = pairedAudioUrl,
                extension = fileExt,
                sizeFormatted = sizeStr,
                isAudioOnly = false,
                totalSizeBytes = totalSize,
                fallbackDirectUrl = null,
                userAgent = streamUserAgent,
                referer = streamReferer
            )
            bestAdaptivePerRes[res] = AdaptiveCandidate(rank, option)
        }

        for ((res, cand) in bestAdaptivePerRes) {
            seenRes.add(res)
            list.add(cand.option)
        }

        // 3. Audio-only option
        val finalAudioUrl = bestAacAudioUrl ?: bestOpusAudioUrl
        val finalAudioSize = if (bestAacAudioUrl != null) bestAacAudioSize else bestOpusAudioSize
        val audioExt = if (bestAacAudioUrl != null) "m4a" else "opus"
        if (!finalAudioUrl.isNullOrEmpty() && !seenRes.contains("audio")) {
            seenRes.add("audio")
            val sizeStr = if (finalAudioSize > 0) DownloadManagerHelper.formatBytes(finalAudioSize) else null
            list.add(
                VideoQualityOption(
                    label = "🎵 Audio ${audioExt.uppercase()} (Suara Jernih)",
                    resolution = "Audio",
                    videoUrl = finalAudioUrl,
                    audioUrl = null,
                    extension = audioExt,
                    sizeFormatted = sizeStr,
                    isAudioOnly = true,
                    totalSizeBytes = finalAudioSize,
                    userAgent = streamUserAgent,
                    referer = streamReferer
                )
            )
        }

        return sortQualities(list)
    }

    private data class Tuple4<A, B, C, D>(val a: A, val b: B, val c: C, val d: D)

    private fun parsePipedResponse(json: JSONObject): List<VideoQualityOption> {
        val list = mutableListOf<VideoQualityOption>()
        val seenRes = mutableSetOf<String>()

        var bestAacAudioUrl: String? = null
        var bestAacAudioSize: Long = 0L
        var bestOpusAudioUrl: String? = null
        var bestOpusAudioSize: Long = 0L

        val audioStreams = json.optJSONArray("audioStreams") ?: JSONArray()
        for (i in 0 until audioStreams.length()) {
            val item = audioStreams.optJSONObject(i) ?: continue
            val url = item.optString("url", "").trim()
            val format = item.optString("format", "m4a").lowercase()
            val contentLength = item.optLong("contentLength", 0L)

            if (url.isNotEmpty()) {
                if (format == "m4a") {
                    if (bestAacAudioUrl == null || contentLength > bestAacAudioSize) {
                        bestAacAudioUrl = url
                        bestAacAudioSize = contentLength
                    }
                } else if (format == "opus" || format == "webm") {
                    if (bestOpusAudioUrl == null || contentLength > bestOpusAudioSize) {
                        bestOpusAudioUrl = url
                        bestOpusAudioSize = contentLength
                    }
                }
            }
        }

        val videoStreams = json.optJSONArray("videoStreams") ?: JSONArray()
        for (i in 0 until videoStreams.length()) {
            val item = videoStreams.optJSONObject(i) ?: continue
            val quality = item.optString("quality", "").trim()
            val url = item.optString("url", "").trim()
            val format = item.optString("format", "mp4").lowercase()
            val videoOnly = item.optBoolean("videoOnly", true)
            val contentLength = item.optLong("contentLength", 0L)

            if (url.isNotEmpty() && quality.isNotEmpty() && !seenRes.contains(quality) && !quality.contains("LBRY")) {
                seenRes.add(quality)

                val isWebM = format == "webm" || quality.contains("1440") || quality.contains("2160")
                val (pairedAudioUrl, pairedAudioSize, fileExt, labelPrefix) = if (!videoOnly) {
                    Tuple4(null, 0L, format, "🎬 ${format.uppercase()}")
                } else if (isWebM) {
                    val aUrl = bestOpusAudioUrl ?: bestAacAudioUrl
                    val aSz = if (bestOpusAudioUrl != null) bestOpusAudioSize else bestAacAudioSize
                    Tuple4(aUrl, aSz, "webm", "🎬 WebM")
                } else {
                    val aUrl = bestAacAudioUrl ?: bestOpusAudioUrl
                    val aSz = if (bestAacAudioUrl != null) bestAacAudioSize else bestOpusAudioSize
                    Tuple4(aUrl, aSz, "mp4", "🎬 MP4")
                }

                val totalSize = if (pairedAudioUrl != null && contentLength > 0 && pairedAudioSize > 0) {
                    contentLength + pairedAudioSize
                } else {
                    contentLength
                }
                val sizeStr = if (totalSize > 0) DownloadManagerHelper.formatBytes(totalSize) else null
                val badge = when (quality) {
                    "2160p" -> "4K Ultra HD"
                    "1440p" -> "2K Quad HD"
                    "1080p" -> "Full HD"
                    "720p" -> "HD"
                    "480p" -> "Standar"
                    "360p" -> "Hemat Data"
                    else -> quality
                }
                list.add(
                    VideoQualityOption(
                        label = "$labelPrefix $quality ($badge${if (pairedAudioUrl != null) " + Audio" else ""})",
                        resolution = quality,
                        videoUrl = url,
                        audioUrl = pairedAudioUrl,
                        extension = fileExt,
                        sizeFormatted = sizeStr,
                        isAudioOnly = false,
                        totalSizeBytes = totalSize
                    )
                )
            }
        }

        val finalAudioUrl = bestAacAudioUrl ?: bestOpusAudioUrl
        val finalAudioSize = if (bestAacAudioUrl != null) bestAacAudioSize else bestOpusAudioSize
        val audioExt = if (bestAacAudioUrl != null) "m4a" else "opus"
        if (!finalAudioUrl.isNullOrEmpty() && !seenRes.contains("audio")) {
            seenRes.add("audio")
            val sizeStr = if (finalAudioSize > 0) DownloadManagerHelper.formatBytes(finalAudioSize) else null
            list.add(
                VideoQualityOption(
                    label = "🎵 Audio ${audioExt.uppercase()} (Suara Jernih)",
                    resolution = "Audio",
                    videoUrl = finalAudioUrl,
                    audioUrl = null,
                    extension = audioExt,
                    sizeFormatted = sizeStr,
                    isAudioOnly = true,
                    totalSizeBytes = finalAudioSize
                )
            )
        }

        return sortQualities(list)
    }

    private fun sortQualities(list: List<VideoQualityOption>): List<VideoQualityOption> {
        fun priority(res: String): Int {
            return when {
                res.contains("2160") || res.contains("4k") -> 1
                res.contains("1440") || res.contains("2k") -> 2
                res.contains("1080") -> 3
                res.contains("720") -> 4
                res.contains("480") -> 5
                res.contains("360") -> 6
                res.contains("240") -> 7
                res.contains("144") -> 8
                res.equals("audio", ignoreCase = true) -> 9
                else -> 10
            }
        }
        return list.sortedBy { priority(it.resolution) }
    }
}
