package biz.adenix.browser

import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.util.Base64
import android.webkit.CookieManager
import okhttp3.Cookie
import okhttp3.CookieJar
import okhttp3.HttpUrl
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONObject
import java.math.BigInteger
import java.security.KeyPair
import java.security.KeyPairGenerator
import java.security.MessageDigest
import java.security.Signature
import java.security.interfaces.ECPublicKey
import java.security.spec.ECGenParameterSpec
import java.util.TimeZone
import java.util.concurrent.TimeUnit
import java.util.regex.Pattern
import javax.crypto.Cipher
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * Universal Video Resolver & Sniffer Helper.
 * Resolves video streams from multiple video hosts (Blogger googlevideo, Icefile, Filedon,
 * Filecoster, Vidoy, Mumu, Dood, Vidara, AceImg, YouTube, etc.) directly into raw media streams (.mp4, .m3u8, .mkv)
 * so Adenix Clean Player can play them natively without being blocked or overlapped by host players.
 */
object VideoResolverHelper {

    private fun newRedirectCookieJar(): CookieJar {
        val store = java.util.concurrent.ConcurrentHashMap<String, MutableMap<String, Cookie>>()
        return object : CookieJar {
            override fun saveFromResponse(url: HttpUrl, cookies: List<Cookie>) {
                if (cookies.isEmpty()) return
                val hostMap = store.getOrPut(url.host.lowercase()) { java.util.concurrent.ConcurrentHashMap() }
                for (c in cookies) {
                    hostMap[c.name] = c
                }
            }
            override fun loadForRequest(url: HttpUrl): List<Cookie> {
                val hostMap = store[url.host.lowercase()] ?: return emptyList()
                val now = System.currentTimeMillis()
                return hostMap.values.filter { it.expiresAt >= now && it.matches(url) }
            }
        }
    }

    private val httpClient: OkHttpClient
        get() = AntiBlockEngine.getClient().newBuilder()
            .cookieJar(newRedirectCookieJar())
            .connectTimeout(12, TimeUnit.SECONDS)
            .readTimeout(15, TimeUnit.SECONDS)
            .build()

    // Maps dynamically resolved stream URL / host -> exact embed origin referer (e.g. https://playmogo.com/)
    private val resolvedRefererByUrl = java.util.concurrent.ConcurrentHashMap<String, String>()
    private val resolvedRefererByHost = java.util.concurrent.ConcurrentHashMap<String, String>()
    private val resolvedNoRefererHosts = java.util.concurrent.ConcurrentHashMap.newKeySet<String>()

    fun registerStreamReferer(streamUrl: String, referer: String?) {
        val cleanRef = referer?.trim()
        if (cleanRef.isNullOrBlank() || !cleanRef.startsWith("http")) return
        val cleanStream = stripMediaFragment(streamUrl)
        if (cleanStream.startsWith("http")) {
            resolvedRefererByUrl[cleanStream] = cleanRef
        }
        try {
            Uri.parse(cleanStream).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                resolvedNoRefererHosts.remove(h)
                resolvedRefererByHost[h] = cleanRef
            }
        } catch (_: Exception) {}
    }

    fun isNoRefererStream(url: String): Boolean {
        return try {
            val h = Uri.parse(stripMediaFragment(url)).host?.lowercase() ?: ""
            h.isNotEmpty() && resolvedNoRefererHosts.contains(h)
        } catch (_: Exception) {
            false
        }
    }
    private val resolvedDirectStreams = java.util.concurrent.ConcurrentHashMap.newKeySet<String>()
    private val bysePosterCache = java.util.concurrent.ConcurrentHashMap<String, String>()
    private data class CachedTvidStream(val streamUrl: String, val posterUrl: String?, val expiresAtMs: Long)
    private val tvidEmbedCache = java.util.concurrent.ConcurrentHashMap<String, CachedTvidStream>()
    private data class ByseAttestEntry(
        val token: String,
        val viewerId: String,
        val deviceId: String,
        val confidence: Double,
        val expiresAtMs: Long
    )
    private val byseAttestCache = java.util.concurrent.ConcurrentHashMap<String, ByseAttestEntry>()
    private val byseEcKeyPair: KeyPair? by lazy {
        try {
            KeyPairGenerator.getInstance("EC").apply {
                initialize(ECGenParameterSpec("secp256r1"))
            }.generateKeyPair()
        } catch (_: Exception) {
            null
        }
    }

    fun isByseHost(hostOrUrl: String): Boolean {
        val h = hostOrUrl.lowercase()
        return h.contains("ystream.") || h.contains("fpgvjbo5k8c8rd.") || h.contains("byse.") || h.contains("bysekoze.") || h.contains("kr21.")
    }

    fun getCachedPosterUrl(url: String?): String? {
        if (url.isNullOrBlank()) return null
        return bysePosterCache[stripMediaFragment(url)]
    }

    fun isBigdoodEmbed(hostOrUrl: String): Boolean {
        val h = hostOrUrl.lowercase()
        if (!h.contains("bigdood.")) return false
        val path = try { Uri.parse(hostOrUrl).path?.lowercase() ?: "" } catch (_: Exception) { "" }
        return !path.startsWith("/api/") && !path.startsWith("/assets/") &&
               !path.startsWith("/p/") && !path.endsWith(".js") && !path.endsWith(".css") &&
               (path.startsWith("/g/") || path.startsWith("/e/") || path.startsWith("/v/") || path.startsWith("/embed/"))
    }

    fun isDoodMirrorHost(hostOrUrl: String): Boolean {
        val h = hostOrUrl.lowercase()
        if (h.contains("bigdood.")) return false
        return h.contains("dood") || h.contains("ds2play") || h.contains("ds2video") ||
               h.contains("d000d") || h.contains("d0000d") || h.contains("d-s.io") ||
               h.contains("do7go") || h.contains("dooood") || h.contains("myvidplay") ||
               h.contains("doply.") || h.contains("playmogo") || h.contains("vide0")
    }

    fun isDoodCdnStream(url: String): Boolean {
        val clean = stripMediaFragment(url)
        val lower = clean.lowercase()
        val host = try { Uri.parse(clean).host?.lowercase() ?: "" } catch (_: Exception) { "" }
        if (host.contains("overfetch.") || host.contains("icefile.") || host.contains("filedon.") ||
            host.contains("cdnsolutions.") || host.contains("xhcdn.") || host.contains("upbolt.")) {
            return false
        }
        if (resolvedDirectStreams.contains(clean)) return true
        if (host.contains("cloudatacdn.") || host.contains("doodcdn.")) return true
        return lower.contains("~") && lower.contains("token=") && lower.contains("expiry=")
    }

    fun isAdOrPreviewVideoUrl(url: String): Boolean {
        val lower = url.lowercase()
        return lower.contains("preroll") || lower.contains("/vast") || lower.contains("vast?") ||
               lower.contains("vpaid") || lower.contains("doubleclick") || lower.contains("googlesyndication") ||
               lower.contains("/pagead/") || lower.contains("googleads") || lower.contains("exoclick") ||
               lower.contains("tsyndicate") || lower.contains("trafficjunky") || lower.contains("realsrv") ||
               lower.contains("/ads/") || lower.contains("ad-delivery") || lower.contains("sponsor") ||
               lower.contains("cdnsolutions.media/a/") || lower.contains("unauthpreroll") ||
               lower.contains("universal_mobile") || lower.contains("vowajafonijove") ||
               lower.contains("ts_ad") || lower.contains("spot_id=") || lower.contains("/models/v1st") ||
               (lower.contains(".t.mp4") && lower.contains("thumb"))
    }

    fun isRefererProtectedCdnStream(url: String): Boolean {
        val clean = stripMediaFragment(url)
        if (isDoodCdnStream(clean)) return true
        val lower = clean.lowercase()
        val host = try { Uri.parse(clean).host?.lowercase() ?: "" } catch (_: Exception) { "" }
        if (resolvedRefererByUrl.containsKey(clean) ||
            (host.isNotEmpty() && (resolvedRefererByHost.containsKey(host) || resolvedNoRefererHosts.contains(host)))) {
            return true
        }
        return host.contains("overfetch.video") ||
               host.contains("vidcache.") ||
               host.contains("mxcontent.") ||
               host.contains("tvid.app") ||
               host.contains("xvideos-cdn.") ||
               host.contains("xnxx-cdn.") ||
               host.contains("cdnsolutions.media") ||
               host.contains("xhcdn.com") ||
               host.contains("m-cdn.video") ||
               host.contains("upbolt.") ||
               host.contains("dicrotin.") ||
               host.contains("petuah.") ||
               host.contains("simplepaste.") ||
               lower.contains("overfetch.video/")
    }

    private val directMediaExtensions = listOf(
        ".mp4", ".m3u8", ".webm", ".ts", ".mpd", ".m4v", ".m4s", ".flv", ".mov", ".3gp", ".mkv"
    )

    private val directMediaKeywords = listOf(
        "videoplayback",
        "overfetch.video",
        "cdnsolutions.media",
        "xhcdn.com",
        "m-cdn.video",
        "/hls/",
        "/dash/",
        "/vod/",
        "master.m3u8",
        "index.m3u8",
        "playlist.m3u8",
        "manifest.mpd",
        "odcloud.net",
        "cdn.odcloud.net",
        "api.tvid.app/api/public-hls/",
        "api.tvid.app/api/public-media/",
        "player.tvid.app/videos/",
        "player.tvid.app/backup/"
    )

    fun resolveAbsoluteUrl(rawUrl: String?, baseUrl: String?): String {
        val trimmed = rawUrl?.trim() ?: return ""
        if (trimmed.isEmpty()) return ""
        if (trimmed.startsWith("http://") || trimmed.startsWith("https://")) return trimmed
        if (trimmed.startsWith("//")) return "https:$trimmed"
        if (!baseUrl.isNullOrBlank()) {
            try {
                val resolved = java.net.URI(baseUrl).resolve(trimmed).toString()
                if (resolved.startsWith("http://") || resolved.startsWith("https://")) return resolved
            } catch (_: Exception) {}
        }
        return trimmed
    }

    fun stripMediaFragment(url: String): String {
        val trimmed = url.trim()
        val idx = trimmed.indexOf('#')
        if (idx == -1) return trimmed
        val frag = trimmed.substring(idx).lowercase()
        return if (frag == "#" || frag.startsWith("#t=")) trimmed.substring(0, idx) else trimmed
    }

    private fun buildMergedCookie(url: String, pageUrl: String?): String? {
        return try {
            val cm = CookieManager.getInstance()
            val merged = LinkedHashMap<String, String>()
            fun collect(target: String?) {
                if (target.isNullOrBlank()) return
                val raw = cm.getCookie(target) ?: return
                for (pair in raw.split(";")) {
                    val eq = pair.indexOf('=')
                    if (eq > 0) {
                        val k = pair.substring(0, eq).trim()
                        val v = pair.substring(eq + 1).trim()
                        if (k.isNotEmpty() && !merged.containsKey(k)) merged[k] = v
                    }
                }
            }
            collect(url)
            collect(pageUrl)
            val host = try { Uri.parse(url).host?.lowercase() ?: "" } catch (_: Exception) { "" }
            if (host.endsWith(".gofile.io")) {
                collect("https://gofile.io/")
            }
            if (merged.isEmpty()) null else merged.entries.joinToString("; ") { "${it.key}=${it.value}" }
        } catch (_: Exception) {
            null
        }
    }

    fun isDirectMediaStream(url: String): Boolean {
        val cleanUrl = stripMediaFragment(url)
        val lower = cleanUrl.lowercase()
        if (isDoodCdnStream(cleanUrl)) {
            return true
        }
        if (lower.contains("blogger.com") || lower.contains("adsbatch") ||
            lower.contains("mumu.watch/") || lower.contains("mumustream.com/") ||
            isByseHost(lower) || isBigdoodEmbed(lower) ||
            lower.contains("busmaster.w2o.com.br") || lower.contains("vidlyx") ||
            lower.contains("aceimg.com/upload") || lower.contains("aceimp.com/upload") || lower.contains("qceimg.") || lower.contains("slicedrives.blog") ||
            lower.contains("/utils/player/") || lower.contains("/uploads/yup/") ||
            lower.contains("yourupload.com") || lower.contains("miiiixdrop") ||
            lower.contains("mxdrop") || lower.contains("doply.net") ||
            lower.contains("playmogo") || lower.contains("abyssplayer") ||
            lower.contains("jomblo.org") || lower.contains("myvidplay") ||
            lower.contains("ds2play") || lower.contains("ds2video") ||
            lower.contains("d000d") || lower.contains("d0000d") || lower.contains("d-s.io") ||
            lower.contains("do7go") || lower.contains("dooood") ||
            (lower.contains("dood") && (lower.contains("/e/") || lower.contains("/d/"))) ||
            lower.contains("154999000.xyz") || lower.contains("vikingfile.com") ||
            lower.contains("buzzheavier.com") ||
            (lower.contains("dropbox.com/") && !lower.contains("raw=1")) ||
            (lower.contains("pixeldrain.com/") && !lower.contains("/api/file/"))) {
            return false
        }
        if (lower.contains("googlevideo.com/videoplayback") ||
            lower.contains("videoplayback") ||
            lower.contains("pixeldrain.com/api/file/") ||
            lower.contains("dropboxusercontent.com/") ||
            ((lower.contains("aceimp.") || lower.contains("aceimg.")) && lower.contains("/raw/")) ||
            (lower.contains("dropbox.com/") && lower.contains("raw=1"))) {
            return true
        }
        val pathOnly = lower.substringBefore("?").substringBefore("#")
        for (ext in directMediaExtensions) {
            if (pathOnly.endsWith(ext) || (ext != ".ts" && pathOnly.contains("$ext/"))) return true
        }
        val query = lower.substringAfter("?", "")
        if (query.isNotEmpty() &&
            !pathOnly.contains("/upload") && !pathOnly.contains("/watch") &&
            !pathOnly.contains("/embed") && !pathOnly.contains("/e/") && !pathOnly.contains("/v/") &&
            (pathOnly.contains("/raw") || pathOnly.contains("/stream") || pathOnly.contains("/file") ||
             pathOnly.contains("/dl") || pathOnly.contains("/media") || pathOnly.contains("/download")) &&
            (query.contains(".mp4") || query.contains(".m3u8") || query.contains(".mpd") || query.contains(".webm"))
        ) {
            return true
        }
        for (kw in directMediaKeywords) {
            if (lower.contains(kw)) return true
        }
        return false
    }

    fun isTvidEmbedUrl(url: String): Boolean {
        return url.lowercase().contains("tvid.app/embed/")
    }

    /**
     * Determines if a URL is an unresolvable embed player requiring Chromium Web sandbox (e.g. YouTube, Mega, Blogger).
     */
    fun isEmbedPlayerUrl(url: String): Boolean {
        val lower = url.lowercase()
        if (isBigdoodEmbed(lower) || isTvidEmbedUrl(lower)) return false
        return lower.contains("mega.nz/embed") ||
               lower.contains("youtube.com/embed") ||
               lower.contains("youtube-nocookie.com/embed") ||
               lower.contains("dailymotion.com/embed") ||
               lower.contains("blogger.com/video.g") ||
               lower.contains("adsbatch") ||
               lower.contains("busmaster.w2o.com.br") ||
               lower.contains("vidhide") ||
               lower.contains("lulustream") ||
               lower.contains("desustream") ||
               lower.contains("odstream") ||
               lower.contains("abyssplayer.com/")
    }

    fun getEffectiveReferer(videoUrl: String, pageUrl: String?): String {
        val cleanStream = stripMediaFragment(videoUrl)
        val reqHost = try { Uri.parse(cleanStream).host?.lowercase() ?: "" } catch (_: Exception) { "" }
        if (reqHost.isNotEmpty() && resolvedNoRefererHosts.contains(reqHost)) {
            return ""
        }
        resolvedRefererByUrl[cleanStream]?.let { return it }
        if (reqHost.isNotEmpty()) {
            resolvedRefererByHost[reqHost]?.let { return it }
        }
        val lower = videoUrl.lowercase()
        return when {
            lower.contains("vidcache") || lower.contains("yourupload") -> {
                "https://www.yourupload.com/"
            }
            lower.contains("mxcontent") || lower.contains("mxdrop") || lower.contains("miiiixdrop") -> {
                "https://mxdrop.click/"
            }
            lower.contains("gofile.io") -> {
                "https://gofile.io/"
            }
            lower.contains("pixeldrain") -> {
                "https://pixeldrain.com/"
            }
            lower.contains("dropbox") -> {
                "https://www.dropbox.com/"
            }
            lower.contains("anisail") || lower.contains("animesail") || lower.contains("154999000") -> {
                "https://anisail.com/"
            }
            lower.contains("cloudatacdn") || lower.contains("doodcdn") -> {
                if (!pageUrl.isNullOrBlank() && isDoodMirrorHost(pageUrl)) {
                    try {
                        val pUri = Uri.parse(pageUrl)
                        "${pUri.scheme}://${pUri.host}/"
                    } catch (_: Exception) { "https://playmogo.com/" }
                } else {
                    "https://playmogo.com/"
                }
            }
            lower.contains("doply") || lower.contains("playmogo") -> {
                "https://playmogo.com/"
            }
            lower.contains("jomblo.org") -> {
                "https://jomblo.org/"
            }
            lower.contains("myvidplay") -> {
                "https://myvidplay.com/"
            }
            lower.contains("ds2play") || lower.contains("ds2video") || lower.contains("d000d") ||
            lower.contains("d0000d") || lower.contains("d-s.io") || lower.contains("do7go") ||
            lower.contains("dooood") || lower.contains("vide0") -> {
                if (reqHost.isNotEmpty()) "https://$reqHost/" else "https://doodstream.com/"
            }
            lower.contains("odcloud") || lower.contains("desustream") || lower.contains("odstream") || lower.contains("odcdn") -> {
                "https://desustream.net/"
            }
            lower.contains("tvid.app") -> {
                "https://api.tvid.app/"
            }
            lower.contains("vidhide") || lower.contains("lulustream") -> {
                "https://vidhide.org/"
            }
            lower.contains("btube") || lower.contains("busmaster") -> {
                if (!pageUrl.isNullOrBlank()) pageUrl else "https://anoboy.at/"
            }
            lower.contains("sokuja") || lower.contains("storages.sokuja") -> {
                "https://x6.sokuja.uk/"
            }
            lower.contains("anoboy") -> {
                "https://anoboy.at/"
            }
            lower.contains("overfetch.video") || lower.contains("filecoster") || lower.contains("vidoy") || lower.contains("jvplayer") -> {
                if (!pageUrl.isNullOrBlank() && pageUrl.startsWith("http") && !pageUrl.contains("overfetch.video", ignoreCase = true)) {
                    try {
                        val pUri = Uri.parse(pageUrl)
                        "${pUri.scheme}://${pUri.host}/"
                    } catch (_: Exception) {
                        "https://jvplayer.org/"
                    }
                } else {
                    "https://jvplayer.org/"
                }
            }
            lower.contains("upbolt.to") || lower.contains("upbolt.com") -> {
                "https://upbolt.to/"
            }
            lower.contains("xvideos-cdn.com") || lower.contains("xvideos.com") -> {
                "https://www.xvideos.com/"
            }
            lower.contains("eporner.com") -> {
                "https://www.eporner.com/"
            }
            lower.contains("xnxx-cdn.com") || lower.contains("xnxx.com") -> {
                "https://www.xnxx.com/"
            }
            lower.contains("cdnsolutions.media") || lower.contains("xhcdn.com") || lower.contains("xhamster.com") -> {
                "https://xhamster.com/"
            }
            lower.contains("vidara") || lower.contains("mxzhxco8dft") || lower.contains("u9gbsaiobg") || lower.contains("s1q2105") -> {
                "https://vidara.to/"
            }
            isByseHost(lower) -> {
                if (reqHost.isNotEmpty()) "https://$reqHost/" else "https://ystream.id/"
            }
            lower.contains("aceimp.") -> {
                if (reqHost.isNotEmpty()) "https://$reqHost/" else "https://cdn2.aceimp.com/"
            }
            lower.contains("aceimg") || lower.contains("slicedrives") -> {
                "https://aceimg.com/"
            }
            lower.contains("m-cdn.video") || lower.contains("mumu") -> {
                "https://mumu.watch/"
            }
            lower.contains("blogger.com") || lower.contains("googlevideo.com") || lower.contains("adsbatch") -> {
                if (!pageUrl.isNullOrBlank()) pageUrl else "https://www.blogger.com/"
            }
            lower.contains("icefile") -> {
                if (lower.contains("/api/v1/media/")) {
                    if (reqHost.isNotEmpty()) "https://$reqHost/" else "https://icefile.web.id/"
                } else if (!pageUrl.isNullOrBlank() && pageUrl.startsWith("http") && !pageUrl.contains("icefile", ignoreCase = true)) {
                    pageUrl
                } else {
                    "https://v2.samehadaku.how/"
                }
            }
            lower.contains("filedon") || (lower.contains("cloudflarestorage.com") && (lower.contains("/filedon") || pageUrl?.contains("filedon", ignoreCase = true) == true)) -> {
                "https://filedon.co/"
            }
            lower.contains("mega.nz") -> {
                "https://mega.nz/"
            }
            lower.contains("rpmvip.com") -> {
                "https://s1.rpmvip.com/"
            }
            lower.contains("bigdood.") -> {
                if (!pageUrl.isNullOrBlank() && pageUrl.startsWith("http") && !pageUrl.contains("bigdood.", ignoreCase = true)) {
                    pageUrl
                } else {
                    "https://player.bigdood.asia/"
                }
            }
            lower.contains("dood") -> {
                "https://doodstream.com/"
            }
            lower.contains("mp4upload") -> {
                "https://www.mp4upload.com/"
            }
            !pageUrl.isNullOrBlank() -> {
                try {
                    val pUri = Uri.parse(pageUrl)
                    "${pUri.scheme}://${pUri.host}/"
                } catch (_: Exception) {
                    pageUrl
                }
            }
            else -> if (reqHost.isNotEmpty()) "https://$reqHost/" else ""
        }
    }

    private fun isKnownFastDirectCdn(url: String): Boolean {
        val lower = url.lowercase()
        return lower.contains("googlevideo.com/videoplayback") ||
               lower.contains("m-cdn.video/") ||
               lower.contains("cdn.aceimg.com/") ||
               lower.contains("overfetch.video/") ||
               lower.contains("icefile.web.id/api/v1/media/") ||
               lower.contains("upbolt.to/hls") ||
               lower.contains("cdnsolutions.media/") ||
               lower.contains("pixeldrain.com/api/file/") ||
               lower.contains("vidcache.net") ||
               lower.contains(".mxcontent.net/") ||
               lower.contains("xvideos-cdn.com/") ||
               lower.contains("xnxx-cdn.com/") ||
               lower.contains("cdn.eporner.com/") ||
               lower.contains("dicrotin.bond/") ||
               lower.contains("r2.cloudflarestorage.com/") ||
               lower.contains("sprintcdn.") ||
               lower.contains("r66nv9ed.") ||
               lower.contains("api.tvid.app/api/public-hls/") ||
               lower.contains("api.tvid.app/api/public-media/") ||
               lower.contains("player.tvid.app/videos/") ||
               lower.contains("player.tvid.app/backup/") ||
               isDoodCdnStream(url)
    }

    /**
     * Checks with a lightweight Range=0-511 request whether a URL claiming a media extension is actually an HTML wrapper page.
     */
    private fun isHtmlWrapperPeek(url: String, pageUrl: String?, userAgent: String?): Boolean {
        val cleanUrl = stripMediaFragment(url)
        if (!cleanUrl.startsWith("http://") && !cleanUrl.startsWith("https://")) return false
        if (isKnownFastDirectCdn(cleanUrl)) return false
        val ua = userAgent ?: "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"
        val effRef = getEffectiveReferer(cleanUrl, pageUrl)
        val cookieHdr = buildMergedCookie(cleanUrl, pageUrl)
        return try {
            val req = Request.Builder()
                .url(cleanUrl)
                .header("User-Agent", ua)
                .header("Range", "bytes=0-511")
                .apply {
                    if (effRef.isNotBlank()) header("Referer", effRef)
                    if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr)
                }
                .build()
            httpClient.newCall(req).execute().use { resp ->
                val ct = (resp.header("Content-Type") ?: "").lowercase()
                if (ct.contains("text/html") || ct.contains("application/xhtml")) {
                    return true
                }
                if (ct.startsWith("video/") || ct.startsWith("audio/") || ct.contains("mpegurl") || ct.contains("dash+xml")) {
                    return false
                }
                val peekBytes = try {
                    resp.body?.source()?.let { src ->
                        val arr = ByteArray(256)
                        val n = src.read(arr, 0, arr.size)
                        if (n > 0) String(arr, 0, n, Charsets.UTF_8).trim().lowercase() else ""
                    } ?: ""
                } catch (_: Exception) { "" }
                if (peekBytes.startsWith("<!doctype") || peekBytes.startsWith("<html") ||
                    peekBytes.contains("/hcdn-cgi/") || peekBytes.contains("/cdn-cgi/challenge") ||
                    peekBytes.contains("checking your browser")) {
                    return true
                }
                false
            }
        } catch (_: Exception) {
            false
        }
    }

    /**
     * Asynchronously resolves a page/embed URL into a playable URL and indicates whether it is a verified direct stream.
     */
    fun resolvePlayableAsync(
        targetUrl: String,
        pageUrl: String?,
        userAgent: String?,
        callback: (resolvedVideoUrl: String, referer: String, isDirectMedia: Boolean) -> Unit
    ) {
        val mainHandler = Handler(Looper.getMainLooper())
        val cleanedInput = stripMediaFragment(targetUrl)
        if (isDirectMediaStream(cleanedInput) && isKnownFastDirectCdn(cleanedInput)) {
            val ref = getEffectiveReferer(cleanedInput, pageUrl)
            callback(cleanedInput, ref, true)
            return
        }

        Thread {
            try {
                val absTarget = stripMediaFragment(resolveAbsoluteUrl(targetUrl, pageUrl))
                val targetIsHtml = !isDirectMediaStream(absTarget) || isHtmlWrapperPeek(absTarget, pageUrl, userAgent)
                val candidate = if (targetIsHtml) {
                    val resolved = resolveSync(absTarget, pageUrl, userAgent, 0)
                    stripMediaFragment(resolveAbsoluteUrl(resolved ?: absTarget, pageUrl ?: absTarget))
                } else {
                    absTarget
                }
                val isDirect = isDirectMediaStream(candidate) &&
                    !(candidate == absTarget && targetIsHtml) &&
                    !isHtmlWrapperPeek(candidate, pageUrl ?: absTarget, userAgent)
                val finalReferer = getEffectiveReferer(candidate, pageUrl ?: absTarget)
                mainHandler.post {
                    callback(candidate, finalReferer, isDirect)
                }
            } catch (_: Exception) {
                val absTarget = stripMediaFragment(resolveAbsoluteUrl(targetUrl, pageUrl))
                val fallbackRef = getEffectiveReferer(absTarget, pageUrl ?: absTarget)
                val isDirect = isDirectMediaStream(absTarget)
                mainHandler.post {
                    callback(absTarget, fallbackRef, isDirect)
                }
            }
        }.start()
    }

    /**
     * Asynchronously resolves a page/embed URL into a direct playable stream URL.
     */
    fun resolveAsync(
        targetUrl: String,
        pageUrl: String?,
        userAgent: String?,
        callback: (resolvedVideoUrl: String, referer: String) -> Unit
    ) {
        resolvePlayableAsync(targetUrl, pageUrl, userAgent) { resolvedUrl, referer, _ ->
            callback(resolvedUrl, referer)
        }
    }

    fun decodeXHamsterHex(hex: String): String? {
        if (hex.length < 12 || hex.length % 2 != 0) return null
        return try {
            val len = hex.length / 2
            val bytes = IntArray(len)
            for (idx in 0 until len) {
                bytes[idx] = hex.substring(idx * 2, idx * 2 + 2).toInt(16)
            }
            if (bytes.size < 5) return null
            val algo = bytes[0]
            if (algo !in 1..7) return null
            val seed = bytes[1] or (bytes[2] shl 8) or (bytes[3] shl 16) or (bytes[4] shl 24)
            var i = seed
            fun imul(a: Int, b: Int): Int = (a.toLong() * b.toLong()).toInt()
            val prng: () -> Int = when (algo) {
                1 -> { { i = imul(i, 1664525) + 0x3c6ef35f; i and 0xFF } }
                2 -> { { i = i xor (i shl 13); i = i xor (i ushr 17); i = i xor (i shl 5); i and 0xFF } }
                3 -> { {
                    i += 0x9e3779b9.toInt()
                    var e = i xor (i ushr 16)
                    e = imul(e, 0x85ebca77.toInt())
                    e = e xor (e ushr 13)
                    e = imul(e, 0xc2b2ae3d.toInt())
                    (e xor (e ushr 16)) and 0xFF
                } }
                4 -> { {
                    i += 0x6d2b79f5
                    var e = (i shl 7) or (i ushr 25)
                    e += 0x9e3779b9.toInt()
                    e = e xor (e ushr 11)
                    imul(e, 0x27d4eb2d) and 0xFF
                } }
                5 -> { {
                    i += 0x7feb352d
                    var e = i xor (i ushr 15)
                    e = imul(e, 0x846ca68b.toInt())
                    e = e xor (e ushr 12)
                    imul(e, 0x435c243f) and 0xFF
                } }
                6 -> { {
                    i += 0x85157af5.toInt()
                    var e = imul(i xor (i ushr 16), 0x471d4911)
                    e = imul(e xor (e ushr 15), 0x6e8e5033)
                    (e xor (e ushr 16)) and 0xFF
                } }
                7 -> { {
                    i += 0x6a09e667
                    var e = imul(i xor (i ushr 17), 0xbb67ae85.toInt())
                    e = imul(e xor (e ushr 13), 0x3c6ef372)
                    (e xor (e ushr 16)) and 0xFF
                } }
                else -> return null
            }
            val outBytes = ByteArray(bytes.size - 5)
            for (o in 5 until bytes.size) {
                outBytes[o - 5] = ((bytes[o] xor prng()) and 0xFF).toByte()
            }
            val sb = java.lang.StringBuilder()
            for (b in outBytes) {
                sb.append(String.format("%%%02x", b.toInt() and 0xFF))
            }
            try {
                java.net.URLDecoder.decode(sb.toString(), "UTF-8")
            } catch (_: Exception) {
                String(outBytes, Charsets.ISO_8859_1)
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun extractVidaraFilecode(url: String): String {
        return try {
            val uri = Uri.parse(url)
            val qCode = uri.getQueryParameter("filecode")?.trim()
            if (!qCode.isNullOrBlank()) return qCode
            val segs = uri.pathSegments.filter { it.isNotBlank() }
            if (segs.size >= 2 && (segs[0].equals("e", true) || segs[0].equals("v", true))) {
                return segs[1]
            }
            segs.lastOrNull()?.takeIf { it.matches(Regex("^[a-zA-Z0-9_-]{4,40}$")) } ?: ""
        } catch (_: Exception) {
            ""
        }
    }

    /**
     * Resolves an UpBolt embed URL (e.g. https://upbolt.to/e/7fz517utbi7m) directly to its HLS master.m3u8
     * by submitting the embed form POST to /dl, bypassing click overlays and anti-adblock redirects.
     */
    fun resolveUpboltSync(targetUrl: String, pageUrl: String?, userAgent: String?): String? {
        return try {
            val uri = Uri.parse(targetUrl)
            val scheme = uri.scheme ?: "https"
            val host = uri.host ?: return null
            val rawPath = (uri.path ?: "").replace(".html", "")
            val code = rawPath.split("/").lastOrNull { it.isNotBlank() }?.split("-")?.lastOrNull()?.trim() ?: return null
            if (code.isBlank()) return null

            val ua = (userAgent ?: AntiBlockEngine.defaultUserAgent
                ?: "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36")
                .replace("; wv", "")
            val refSite = if (!pageUrl.isNullOrBlank() && pageUrl.startsWith("http")) pageUrl else "https://oploverz.diy/"
            val formBody = okhttp3.FormBody.Builder()
                .add("op", "embed")
                .add("file_code", code)
                .add("auto", "1")
                .add("referer", refSite)
                .build()

            val postReq = Request.Builder()
                .url("$scheme://$host/dl")
                .post(formBody)
                .header("User-Agent", ua)
                .header("Referer", targetUrl)
                .header("Origin", "$scheme://$host")
                .header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")
                .build()

            val body = httpClient.newCall(postReq).execute().use { resp ->
                if (!resp.isSuccessful) "" else (resp.body?.string() ?: "")
            }
            if (body.isBlank()) return null

            val m3u8Matcher = Pattern.compile("file\\s*:\\s*[\"'](https?://[^\"']+\\.m3u8[^\"']*)[\"']", Pattern.CASE_INSENSITIVE).matcher(body)
            val stream = if (m3u8Matcher.find()) {
                m3u8Matcher.group(1)
            } else {
                val mp4Matcher = Pattern.compile("file\\s*:\\s*[\"'](https?://[^\"']+\\.mp4[^\"']*)[\"']", Pattern.CASE_INSENSITIVE).matcher(body)
                if (mp4Matcher.find()) mp4Matcher.group(1) else null
            }
            if (!stream.isNullOrBlank() && stream.startsWith("http")) {
                resolvedDirectStreams.add(stream)
                try {
                    Uri.parse(stream).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                        resolvedRefererByHost[h] = "$scheme://$host/"
                    }
                } catch (_: Exception) {}
                return stream
            }
            null
        } catch (_: Exception) {
            null
        }
    }

    fun resolveVidaraApiStream(url: String, userAgent: String?): String? {
        val filecode = extractVidaraFilecode(url)
        if (filecode.isBlank()) return null
        val ua = userAgent ?: "Mozilla/5.0 (Linux; Android 13; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
        return try {
            val uri = Uri.parse(url)
            val scheme = uri.scheme ?: "https"
            val host = uri.host ?: return null
            val origin = "$scheme://$host"
            val qp = StringBuilder()
            for (name in uri.queryParameterNames) {
                if (!name.equals("filecode", ignoreCase = true)) {
                    for (v in uri.getQueryParameters(name)) {
                        if (qp.isNotEmpty()) qp.append('&')
                        qp.append(Uri.encode(name)).append('=').append(Uri.encode(v))
                    }
                }
            }
            val apiUrl = if (qp.isNotEmpty()) "$origin/api/stream?$qp" else "$origin/api/stream"
            val payload = JSONObject().apply {
                put("filecode", filecode)
                put("device", "android")
                put("codecs", JSONObject().apply {
                    put("av1", false)
                    put("h265", false)
                })
            }.toString()
            val req = Request.Builder()
                .url(apiUrl)
                .post(payload.toRequestBody("application/json; charset=utf-8".toMediaType()))
                .header("User-Agent", ua)
                .header("Origin", origin)
                .header("Referer", url)
                .header("Accept", "application/json, */*")
                .build()
            val bodyStr = httpClient.newCall(req).execute().use { it.body?.string() } ?: return null
            val json = JSONObject(bodyStr)
            val streamUrl = json.optString("streaming_url", "").trim()
            if (streamUrl.startsWith("http://") || streamUrl.startsWith("https://")) streamUrl else null
        } catch (_: Exception) {
            null
        }
    }

    private fun encodeDeanToken(num: Int, radix: Int): String {
        val prefix = if (num < radix) "" else encodeDeanToken(num / radix, radix)
        val rem = num % radix
        val suffix = if (rem > 35) (rem + 29).toChar().toString() else rem.toString(36)
        return prefix + suffix
    }

    private fun unpackPackedJs(scriptText: String): String {
        if (!scriptText.contains("function(p,a,c,k,e,d)")) return ""
        val unpacked = StringBuilder()
        var cursor = 0
        while (true) {
            val start = scriptText.indexOf("eval(function(p,a,c,k,e,d)", cursor)
            if (start == -1) break
            val endSplit = scriptText.indexOf(".split(", start)
            if (endSplit == -1) break
            val endBlock = minOf(scriptText.length, endSplit + 80)
            val chunk = scriptText.substring(start, endBlock)
            cursor = endBlock

            val m = Pattern.compile(
                "return\\s+p\\}\\(\\s*(['\"])(.*?)\\1\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(['\"])(.*?)\\5\\.split\\(['\"]\\|['\"]\\)",
                Pattern.DOTALL
            ).matcher(chunk)
            if (!m.find()) continue

            val payloadQuote = m.group(1) ?: "'"
            var payload = m.group(2) ?: ""
            payload = payload.replace("\\$payloadQuote", payloadQuote).replace("\\\\", "\\")
            val radix = m.group(3)?.toIntOrNull()?.coerceIn(2, 62) ?: 36
            val count = m.group(4)?.toIntOrNull() ?: 0
            val dict = (m.group(6) ?: "").split('|')
            val dictMap = HashMap<String, String>(count)
            for (i in 0 until minOf(count, dict.size)) {
                val word = dict[i]
                if (word.isNotEmpty()) {
                    dictMap[encodeDeanToken(i, radix)] = word
                }
            }
            val tokenMatcher = Pattern.compile("\\b[0-9A-Za-z]+\\b").matcher(payload)
            val sb = StringBuffer()
            while (tokenMatcher.find()) {
                val tok = tokenMatcher.group()
                val rep = dictMap[tok]
                if (rep != null) {
                    tokenMatcher.appendReplacement(sb, java.util.regex.Matcher.quoteReplacement(rep))
                }
            }
            tokenMatcher.appendTail(sb)
            unpacked.append(sb).append('\n')
        }
        return unpacked.toString()
    }

    private fun extractDoodPassMd5Stream(
        html: String,
        finalEmbedUrl: String,
        ua: String
    ): String? {
        val mPass = Pattern.compile("(/pass_md5/[^'\"\\s<>]+)", Pattern.CASE_INSENSITIVE).matcher(html)
        if (!mPass.find()) return null
        val passPath = mPass.group(1)?.trim() ?: return null
        val embedUri = try { Uri.parse(finalEmbedUrl) } catch (_: Exception) { return null }
        val scheme = embedUri.scheme ?: "https"
        val host = embedUri.host ?: return null
        val embedOrigin = "$scheme://$host"

        val mTok = Pattern.compile("\\?token=([A-Za-z0-9_-]+)").matcher(html)
        val token = if (mTok.find()) {
            mTok.group(1) ?: ""
        } else {
            passPath.trimEnd('/').substringAfterLast('/', "")
        }
        if (token.isBlank()) return null

        val cookieHdr = buildMergedCookie(finalEmbedUrl, embedOrigin)
        val passUrl = "$embedOrigin$passPath"
        val passReq = Request.Builder()
            .url(passUrl)
            .header("User-Agent", ua)
            .header("Referer", finalEmbedUrl)
            .header("Origin", embedOrigin)
            .header("Accept", "*/*")
            .header("Accept-Language", "id-ID,id;q=0.9,en-US;q=0.8,en;q=0.7")
            .header("X-Requested-With", "XMLHttpRequest")
            .header("Sec-Fetch-Dest", "empty")
            .header("Sec-Fetch-Mode", "cors")
            .header("Sec-Fetch-Site", "same-origin")
            .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
            .build()

        val prefix = try {
            httpClient.newCall(passReq).execute().use { resp ->
                if (!resp.isSuccessful) return@use ""
                resp.body?.string()?.trim() ?: ""
            }
        } catch (_: Exception) { "" }

        if (prefix.isBlank() || prefix.equals("RELOAD", ignoreCase = true) ||
            (!prefix.startsWith("http://") && !prefix.startsWith("https://"))
        ) {
            return null
        }

        val chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"
        val rnd = buildString(10) {
            val rng = java.util.concurrent.ThreadLocalRandom.current()
            for (i in 0 until 10) append(chars[rng.nextInt(chars.length)])
        }
        val streamUrl = "$prefix$rnd?token=$token&expiry=${System.currentTimeMillis()}"
        try {
            val sHost = Uri.parse(streamUrl).host?.lowercase() ?: ""
            if (sHost.isNotEmpty()) {
                resolvedRefererByHost[sHost] = "$embedOrigin/"
            }
        } catch (_: Exception) {}
        resolvedDirectStreams.add(streamUrl)
        return streamUrl
    }

    private fun resolveDoodStream(embedUrl: String, pageUrl: String?, userAgent: String?): String? {
        val normalizedTarget = embedUrl.substringBefore("#").let { raw ->
            if (raw.contains("/d/", ignoreCase = true)) {
                raw.replace(Regex("/d/([A-Za-z0-9_-]+)"), "/e/$1")
            } else raw
        }
        val ua = userAgent ?: "Mozilla/5.0 (Linux; Android 13; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
        val ref = if (!pageUrl.isNullOrBlank() && pageUrl.startsWith("http")) pageUrl else normalizedTarget
        val cookieHdr = buildMergedCookie(normalizedTarget, pageUrl)
        val req = Request.Builder()
            .url(normalizedTarget)
            .header("User-Agent", ua)
            .header("Referer", ref)
            .header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")
            .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
            .build()

        return try {
            httpClient.newCall(req).execute().use { resp ->
                if (!resp.isSuccessful) return@use null
                val finalUrl = resp.request.url.toString()
                val html = resp.body?.string() ?: ""
                if (html.isBlank()) return@use null
                extractDoodPassMd5Stream(html, finalUrl, ua)
            }
        } catch (_: Exception) {
            null
        }
    }

    fun isMumuEmbedUrl(url: String): Boolean {
        val lower = url.lowercase()
        return (lower.contains("mumu.watch/") || lower.contains("mumustream.com/")) &&
               (lower.contains("/v/") || lower.contains("/e/") || lower.contains("/fp"))
    }

    /**
     * Resolves MumuStream / mumu.watch embeds (/v/<id>, /e/<id>, or /fp?...) directly to their real HLS URL
     * by inspecting MASTER_URL / FRAME_URL / <source> inside the embed HTML (since CDN IDs often differ from /v/<id>).
     */
    fun resolveMumuSync(embedUrl: String, pageUrl: String?, userAgent: String?): String? {
        val ua = userAgent ?: "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"
        val cleanEmbed = stripMediaFragment(embedUrl)
        val effRef = pageUrl?.takeIf { it.startsWith("http") && !it.contains("mumu.watch", true) }
            ?: "https://mumu.watch/"
        val cookieHdr = buildMergedCookie(cleanEmbed, pageUrl)

        fun scanMumuHtml(rawHtml: String, baseUrl: String): Pair<String?, String?> {
            val html = rawHtml.replace("\\/", "/").replace("\\u002F", "/", ignoreCase = true)
                .replace("\\u0026", "&", ignoreCase = true).replace("&amp;", "&")
            val masterPat = Pattern.compile("(?:MASTER_URL|LOWEST_RENDITION_URL|hlsUrl|masterUrl)\\s*[:=]\\s*[\"'](https?://[^\"'\\s]+\\.m3u8[^\"'\\s]*)[\"']", Pattern.CASE_INSENSITIVE)
            val mMaster = masterPat.matcher(html)
            if (mMaster.find()) {
                val u = resolveAbsoluteUrl(mMaster.group(1), baseUrl)
                if (u.startsWith("http") && !isAdOrPreviewVideoUrl(u)) return u to null
            }
            val anyM3u8 = Pattern.compile("(https?://[^\"'\\s<>]+\\.(?:m3u8|mpd|mp4)(?:\\?[^\"'\\s<>]*)?)", Pattern.CASE_INSENSITIVE).matcher(html)
            while (anyM3u8.find()) {
                val u = resolveAbsoluteUrl(anyM3u8.group(1), baseUrl)
                if (u.startsWith("http") && !isAdOrPreviewVideoUrl(u) && !ShieldsEngine.isAdOrTracker(u)) {
                    return u to null
                }
            }
            val framePat = Pattern.compile("(?:FRAME_URL|frameUrl|embedUrl)\\s*[:=]\\s*[\"'](https?://[^\"'\\s]+)[\"']", Pattern.CASE_INSENSITIVE)
            val mFrame = framePat.matcher(html)
            val frameUrl = if (mFrame.find()) resolveAbsoluteUrl(mFrame.group(1), baseUrl) else null
            return null to frameUrl
        }

        return try {
            val req = Request.Builder()
                .url(cleanEmbed)
                .header("User-Agent", ua)
                .header("Referer", effRef)
                .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                .build()
            val html = httpClient.newCall(req).execute().use { resp ->
                if (resp.isSuccessful) resp.body?.string() ?: "" else ""
            }
            if (html.isBlank()) return null

            val (direct1, frameUrl) = scanMumuHtml(html, cleanEmbed)
            if (!direct1.isNullOrBlank()) {
                resolvedDirectStreams.add(direct1)
                resolvedRefererByUrl[direct1] = "https://mumu.watch/"
                try {
                    Uri.parse(direct1).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                        resolvedRefererByHost[h] = "https://mumu.watch/"
                    }
                } catch (_: Exception) {}
                return direct1
            }

            if (!frameUrl.isNullOrBlank() && frameUrl != cleanEmbed) {
                val fpReq = Request.Builder()
                    .url(frameUrl)
                    .header("User-Agent", ua)
                    .header("Referer", cleanEmbed)
                    .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                    .build()
                val fpHtml = httpClient.newCall(fpReq).execute().use { resp ->
                    if (resp.isSuccessful) resp.body?.string() ?: "" else ""
                }
                if (fpHtml.isNotBlank()) {
                    val (direct2, _) = scanMumuHtml(fpHtml, frameUrl)
                    if (!direct2.isNullOrBlank()) {
                        resolvedDirectStreams.add(direct2)
                        resolvedRefererByUrl[direct2] = "https://mumu.watch/"
                        try {
                            Uri.parse(direct2).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                                resolvedRefererByHost[h] = "https://mumu.watch/"
                            }
                        } catch (_: Exception) {}
                        return direct2
                    }
                }
            }
            null
        } catch (_: Exception) {
            null
        }
    }

    private fun resolveSync(url: String, pageUrl: String?, userAgent: String?, depth: Int = 0): String? {
        if (depth > 4) return null
        val cleanUrl = stripMediaFragment(url)
        val lower = cleanUrl.lowercase()
        val ua = userAgent ?: "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"

        // Gofile CDN fragments already cleaned
        if (lower.contains("gofile.io/download/")) {
            return cleanUrl
        }

        // MumuStream / mumu.watch embed resolver (extracts true MASTER_URL / FRAME_URL HLS stream)
        if (isMumuEmbedUrl(cleanUrl)) {
            val mumuStream = resolveMumuSync(cleanUrl, pageUrl, ua)
            if (!mumuStream.isNullOrBlank()) return mumuStream
        }

        // Bigdood async player resolver (/g/api/resolve?url=...)
        if (isBigdoodEmbed(cleanUrl)) {
            val bigdoodStream = resolveBigdoodSync(cleanUrl, pageUrl, ua)
            if (!bigdoodStream.isNullOrBlank()) return bigdoodStream
        }

        // Single-use TVid/VidLyx embed resolver (api.tvid.app/embed/<token> -> __VX_BOOTSTRAP_VIDEO__.direct_url)
        if (isTvidEmbedUrl(cleanUrl)) {
            val tvidStream = resolveTvidEmbedSync(cleanUrl, pageUrl, ua)
            if (!tvidStream.isNullOrBlank()) return tvidStream
        }

        // Eporner native resolver (EP.video.player.vid + base36(hash) -> /xhr/video/<vid>)
        if (lower.contains("eporner.com/") && !lower.contains("cdn.eporner.com/")) {
            val epornerStream = resolveEpornerSync(cleanUrl, pageUrl, ua)
            if (!epornerStream.isNullOrBlank()) return epornerStream
        }

        // DoodStream & rotating mirrors (playmogo, doply, myvidplay, ds2play, d0000d, d-s.io, dood.*)
        if (isDoodMirrorHost(lower) && !isDoodCdnStream(cleanUrl)) {
            val doodStream = resolveDoodStream(cleanUrl, pageUrl, ua)
            if (!doodStream.isNullOrBlank()) return doodStream
        }

        // AnimeSail popup wrapper (/utils/player/popup/?url=...) -> resolve inner host directly
        if (lower.contains("/utils/player/popup/")) {
            val innerUrl = try {
                Uri.parse(cleanUrl.replace("&amp;", "&")).getQueryParameter("url")?.trim()
            } catch (_: Exception) { null }
            if (!innerUrl.isNullOrBlank()) {
                val absInner = resolveAbsoluteUrl(innerUrl.replace("v1.animesail.xyz", "anisail.com"), cleanUrl)
                return resolveSync(absInner, cleanUrl, ua, depth + 1) ?: absInner
            }
        }

        // AnimeSail framezilla wrapper (/utils/player/framezilla/?bsrc=...)
        if (lower.contains("/utils/player/framezilla/")) {
            val bsrc = try {
                Uri.parse(cleanUrl.replace("&amp;", "&")).getQueryParameter("bsrc")?.trim()
            } catch (_: Exception) { null }
            if (!bsrc.isNullOrBlank()) {
                val decoded = try {
                    String(Base64.decode(bsrc, Base64.DEFAULT), Charsets.UTF_8).trim()
                } catch (_: Exception) { "" }
                if (decoded.isNotBlank()) {
                    val absInner = resolveAbsoluteUrl(decoded.replace("v1.animesail.xyz", "anisail.com"), cleanUrl)
                    return resolveSync(absInner, cleanUrl, ua, depth + 1) ?: absInner
                }
            }
        }

        // Anoboy YUP Server (/uploads/yup/data.php?data=...&data2=...&data3=...&data4=...)
        if (lower.contains("/uploads/yup/")) {
            val requestedQ = if (cleanUrl.contains("#")) cleanUrl.substringAfter("#").trim() else ""
            val cleanNoHash = cleanUrl.substringBefore("#")
            try {
                val uri = Uri.parse(cleanNoHash)
                val q4 = uri.getQueryParameter("data4")?.trim()?.takeIf { it.length >= 4 && it != "-" }
                val q3 = uri.getQueryParameter("data3")?.trim()?.takeIf { it.length >= 4 && it != "-" }
                val q2 = uri.getQueryParameter("data2")?.trim()?.takeIf { it.length >= 4 && it != "-" }
                val q1 = uri.getQueryParameter("data")?.trim()?.takeIf { it.length >= 4 && it != "-" }
                val chosenId = when (requestedQ) {
                    "720" -> q4 ?: q3 ?: q2 ?: q1
                    "480" -> q3 ?: q4 ?: q2 ?: q1
                    "360" -> q2 ?: q3 ?: q4 ?: q1
                    "240" -> q1 ?: q2 ?: q3 ?: q4
                    else -> q4 ?: q3 ?: q2 ?: q1
                }
                if (!chosenId.isNullOrBlank()) {
                    val embedUrl = "https://www.yourupload.com/embed/$chosenId"
                    return resolveSync(embedUrl, pageUrl ?: cleanNoHash, ua, depth + 1) ?: embedUrl
                }
            } catch (_: Exception) {}

            // Fallback: fetch YUP selector HTML and pick the best yourupload embed link
            val req = Request.Builder()
                .url(cleanNoHash)
                .header("User-Agent", ua)
                .header("Referer", if (!pageUrl.isNullOrBlank()) pageUrl else "https://anoboy.at/")
                .build()
            val yupHtml = try { httpClient.newCall(req).execute().use { it.body?.string() } ?: "" } catch (_: Exception) { "" }
            if (yupHtml.isNotBlank()) {
                val mYu = Pattern.compile("https?://(?:www\\.)?yourupload\\.com/embed/[A-Za-z0-9_-]+", Pattern.CASE_INSENSITIVE).matcher(yupHtml)
                var bestYu: String? = null
                while (mYu.find()) {
                    bestYu = mYu.group()
                }
                if (!bestYu.isNullOrBlank()) {
                    return resolveSync(bestYu, cleanNoHash, ua, depth + 1) ?: bestYu
                }
            }
        }

        // YourUpload Embed / Watch Resolver -> direct https://vidcache.net.../video.mp4
        if (lower.contains("yourupload.com/embed") || lower.contains("yourupload.com/watch")) {
            val embedTarget = if (lower.contains("/watch/")) {
                cleanUrl.substringBefore("#").replace("/watch/", "/embed/")
            } else {
                cleanUrl.substringBefore("#")
            }
            val req = Request.Builder()
                .url(embedTarget)
                .header("User-Agent", ua)
                .header("Referer", if (!pageUrl.isNullOrBlank()) pageUrl else "https://anoboy.at/")
                .build()
            val html = try { httpClient.newCall(req).execute().use { it.body?.string() } ?: "" } catch (_: Exception) { "" }
            if (html.isNotBlank()) {
                val mOg = Pattern.compile("<meta[^>]+property=[\"']og:video[\"'][^>]+content=[\"'](https?://[^\"']+)[\"']", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mOg.find()) {
                    val v = mOg.group(1)
                    if (!v.isNullOrBlank()) return v
                }
                val mFile = Pattern.compile("file\\s*:\\s*[\"'](https?://[^\"']+\\.(?:mp4|m3u8)[^\"']*)[\"']", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mFile.find()) {
                    val v = mFile.group(1)
                    if (!v.isNullOrBlank()) return v
                }
            }
        }

        // Pixeldrain Direct File Stream (/u/<id> or /d/<id> -> /api/file/<id>)
        if (lower.contains("pixeldrain.com/") && !lower.contains("/api/file/")) {
            val mPd = Pattern.compile("pixeldrain\\.com/(?:u|d)/([A-Za-z0-9_-]+)", Pattern.CASE_INSENSITIVE).matcher(cleanUrl)
            if (mPd.find()) {
                return "https://pixeldrain.com/api/file/${mPd.group(1)}"
            }
        }

        // Dropbox Direct Raw Stream (?raw=1)
        if (lower.contains("dropbox.com/")) {
            val noHash = cleanUrl.substringBefore("#")
            return when {
                lower.contains("raw=1") -> noHash
                lower.contains("dl=0") -> noHash.replace(Regex("([?&])dl=0"), "$1raw=1")
                lower.contains("dl=1") -> noHash.replace(Regex("([?&])dl=1"), "$1raw=1")
                noHash.contains("?") -> "$noHash&raw=1"
                else -> "$noHash?raw=1"
            }
        }

        // Mixdrop / Miiiixdrop / Mxdrop Resolver -> unpacked MDCore.wurl
        if (lower.contains("miiiixdrop") || lower.contains("mxdrop") || lower.contains("mixdrop")) {
            val req = Request.Builder()
                .url(cleanUrl.substringBefore("#"))
                .header("User-Agent", ua)
                .header("Referer", if (!pageUrl.isNullOrBlank()) pageUrl else "https://anisail.com/")
                .build()
            val html = try { httpClient.newCall(req).execute().use { it.body?.string() } ?: "" } catch (_: Exception) { "" }
            if (html.isNotBlank()) {
                val unpacked = unpackPackedJs(html) + "\n" + html
                val mWurl = Pattern.compile("MDCore\\.wurl\\s*=\\s*[\"']([^\"']+)[\"']", Pattern.CASE_INSENSITIVE).matcher(unpacked)
                if (mWurl.find()) {
                    val raw = mWurl.group(1)?.trim() ?: ""
                    if (raw.isNotBlank()) return resolveAbsoluteUrl(raw, cleanUrl)
                }
            }
        }

        // AceImg / AceImp direct CDN resolver
        if (lower.contains("aceimg.com/upload")) {
            val fParam = try { Uri.parse(url).getQueryParameter("f")?.trim() } catch (_: Exception) { null }
            if (!fParam.isNullOrBlank()) {
                return "https://cdn.aceimg.com/$fParam"
            }
        }
        if (lower.contains("aceimp.") && lower.contains("/upload")) {
            val fParam = try { Uri.parse(url).getQueryParameter("f")?.trim() } catch (_: Exception) { null }
            val uHost = try { Uri.parse(cleanUrl).host?.takeIf { it.isNotBlank() } } catch (_: Exception) { null }
            if (!fParam.isNullOrBlank() && !uHost.isNullOrBlank()) {
                return "https://$uHost/raw/?f=$fParam"
            }
        }

        // Vidara / Mirror JSON API resolver
        if (lower.contains("vidara.to") || lower.contains("vidara.so") || lower.contains("mxzhxco8dft.com")) {
            val vidaraStream = resolveVidaraApiStream(url, ua)
            if (!vidaraStream.isNullOrBlank()) return vidaraStream
        }

        // Byse / Ystream embed resolver (PoW + ECDSA-P256 attestation + AES-256-GCM playback)
        if (isByseHost(lower)) {
            val byseStream = resolveByseSync(cleanUrl, pageUrl, ua)
            if (!byseStream.isNullOrBlank()) return byseStream
        }

        // 0. AnoBoy / Adsbatch wrapper to Blogger
        if (lower.contains("/adsbatch") || lower.contains("adsbatch720.php")) {
            val token = when {
                url.contains("url=") -> try { Uri.parse(url).getQueryParameter("url") ?: "" } catch (_: Exception) { "" }
                url.contains("token=") -> try { Uri.parse(url).getQueryParameter("token") ?: "" } catch (_: Exception) { "" }
                else -> ""
            }
            if (token.isNotBlank()) {
                val bloggerUrl = "https://www.blogger.com/video.g?token=$token"
                return resolveSync(bloggerUrl, pageUrl ?: url, ua)
            }
        }

        // Sokuja API Resolver (Direct 1080p, 720p, 480p MP4)
        if (lower.contains("/api/video-mirrors/")) {
            val requestedQuality = if (url.contains("#")) url.substringAfter("#").trim().lowercase() else ""
            val apiUrl = if (url.contains("#")) url.substringBefore("#") else url
            val req = Request.Builder()
                .url(apiUrl)
                .header("User-Agent", ua)
                .header("Referer", if (!pageUrl.isNullOrBlank()) pageUrl else "https://x6.sokuja.uk/")
                .build()
            val jsonStr = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }

            if (jsonStr.isNotBlank()) {
                try {
                    val json = JSONObject(jsonStr)
                    val mirrors = json.optJSONArray("mirrors")
                    if (mirrors != null && mirrors.length() > 0) {
                        var bestUrl: String? = null
                        for (i in 0 until mirrors.length()) {
                            val m = mirrors.optJSONObject(i) ?: continue
                            val mUrl = m.optString("embedUrl", "")
                            val mQual = m.optString("quality", "").lowercase()
                            if (mUrl.isNotBlank()) {
                                if (requestedQuality.isNotBlank() && mQual == requestedQuality) {
                                    return mUrl
                                }
                                if (bestUrl == null || mQual.contains("1080") || (bestUrl.contains("480") && mQual.contains("720"))) {
                                    bestUrl = mUrl
                                }
                            }
                        }
                        if (bestUrl != null) return bestUrl
                    }
                } catch (_: Exception) {}
            }
        }

        // Sokuja Webpage Resolver (Extracts episodeId from Next.js payload)
        if (lower.contains("sokuja") && !lower.contains("/api/")) {
            val req = Request.Builder()
                .url(url)
                .header("User-Agent", ua)
                .build()
            val html = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }

            if (html.isNotBlank()) {
                val epMatch = Pattern.compile("[\"']?episodeId[\"']?\\s*:\\s*(\\d+)").matcher(html)
                if (epMatch.find()) {
                    val epId = epMatch.group(1)
                    val sHost = try { Uri.parse(url).host ?: "x6.sokuja.uk" } catch (_: Exception) { "x6.sokuja.uk" }
                    val sApi = "https://$sHost/api/video-mirrors/?e=$epId"
                    val resolved = resolveSync(sApi, url, ua)
                    if (!resolved.isNullOrBlank()) return resolved
                }
            }
        }

        // Desustream / Odstream / Odcloud Resolver (Otakudesu, Anoboy, etc.)
        if (lower.contains("desustream") || lower.contains("odstream") || lower.contains("odcdn")) {
            val req = Request.Builder()
                .url(url)
                .header("User-Agent", ua)
                .header("Referer", if (!pageUrl.isNullOrBlank()) pageUrl else "https://otakudesu.blog/")
                .build()
            val html = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }

            if (html.isNotBlank()) {
                val mUrl = Pattern.compile("(?:videoURL|videoUrl|file|source|src)\\s*[:=]\\s*[\"'](https?://[^\"']+\\.(?:mp4|m3u8)[^\"']*)[\"']", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mUrl.find()) {
                    return mUrl.group(1)
                }
                val mDirect = Pattern.compile("https?://[^\\s\"'<>]+\\.(?:mp4|m3u8)[^\\s\"'<>]*").matcher(html)
                while (mDirect.find()) {
                    val c = mDirect.group()
                    if (!c.contains("pagead") && !c.contains("googleads") && !c.contains("ad-delivery")) {
                        return c
                    }
                }
            }
        }

        // MP4Upload Resolver
        if (lower.contains("mp4upload.com")) {
            val req = Request.Builder()
                .url(url)
                .header("User-Agent", ua)
                .apply { if (!pageUrl.isNullOrBlank()) header("Referer", pageUrl) }
                .build()
            val html = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }

            if (html.isNotBlank()) {
                val mMp4 = Pattern.compile("src:\\s*[\"'](https?://[^\"']+\\.mp4[^\"']*)[\"']").matcher(html)
                if (mMp4.find()) {
                    return mMp4.group(1)
                }
            }
        }

        // 1. Blogger Video Resolver: keep clean embed URL so Chromium player sandbox handles it with cookies
        if (lower.contains("blogger.com/video.g")) {
            return url
        }

        // 2. Icefile / Acefile Resolver (Extracts direct .mp4 / .mkv / .m3u8 stream)
        if (lower.contains("icefile") || lower.contains("acefile")) {
            val req = Request.Builder()
                .url(url)
                .header("User-Agent", ua)
                .apply { if (!pageUrl.isNullOrBlank()) header("Referer", pageUrl) }
                .build()

            val html = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }

            if (html.isNotBlank()) {
                val pattern = Pattern.compile("https?://[^\\s\"'<>]+\\.(?:mp4|mkv|m3u8)[^\\s\"'<>]*", Pattern.CASE_INSENSITIVE)
                val matcher = pattern.matcher(html)
                val candidateMatches = mutableListOf<String>()
                while (matcher.find()) {
                    candidateMatches.add(matcher.group())
                }
                val chosen = candidateMatches.firstOrNull {
                    it.contains("1080") || it.contains("720") || it.endsWith(".mp4", true) || it.endsWith(".mkv", true)
                } ?: candidateMatches.firstOrNull()
                if (!chosen.isNullOrBlank()) {
                    resolvedDirectStreams.add(chosen)
                    try {
                        val uUri = Uri.parse(url)
                        val cUri = Uri.parse(chosen)
                        if (!uUri.host.isNullOrBlank() && !cUri.host.isNullOrBlank()) {
                            resolvedRefererByHost[cUri.host!!.lowercase()] = "${uUri.scheme ?: "https"}://${uUri.host}/"
                        }
                    } catch (_: Exception) {}
                    return chosen
                }
            }
        }

        // 3. Filedon Resolver (Extracts Inertia data-page Cloudflare R2 direct .mkv / .mp4 URL)
        if (lower.contains("filedon.co")) {
            val req = Request.Builder()
                .url(url)
                .header("User-Agent", ua)
                .apply { if (!pageUrl.isNullOrBlank()) header("Referer", pageUrl) }
                .build()

            val html = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }

            if (html.isNotBlank()) {
                val mPage = Pattern.compile("data-page=\"([^\"]+)\"").matcher(html)
                if (mPage.find()) {
                    try {
                        val unescaped = mPage.group(1)!!
                            .replace("&quot;", "\"")
                            .replace("&amp;", "&")
                            .replace("&lt;", "<")
                            .replace("&gt;", ">")
                        val json = JSONObject(unescaped)
                        val props = json.optJSONObject("props")
                        val furl = props?.optString("url", "")
                        if (!furl.isNullOrBlank() && isDirectMediaStream(furl)) {
                            return furl
                        }
                    } catch (_: Exception) {}
                }
            }
        }

        // 4. Filecoster / Vidoy / JvPlayer deep iterative multi-stage resolution
        if (lower.contains("filecoster.com") || lower.contains("jvplayer.") || lower.contains("vidoy") || lower.contains("overfetch")) {
            var curUrl = cleanUrl.substringBefore("#")
            val originFallback = try {
                val u = Uri.parse(curUrl)
                if (!u.host.isNullOrBlank()) "${u.scheme ?: "https"}://${u.host}/" else "https://jvplayer.org/"
            } catch (_: Exception) { "https://jvplayer.org/" }
            var curRef = if (!pageUrl.isNullOrBlank() &&
                (pageUrl.contains("filecoster", true) || pageUrl.contains("jvplayer", true) || pageUrl.contains("vidoy", true))
            ) {
                pageUrl
            } else {
                originFallback
            }
            val visited = HashSet<String>()
            for (step in 0 until 6) {
                if (visited.contains(curUrl)) break
                visited.add(curUrl)

                val curOrigin = try {
                    val u = Uri.parse(curUrl)
                    if (!u.host.isNullOrBlank()) "${u.scheme ?: "https"}://${u.host}/" else originFallback
                } catch (_: Exception) { originFallback }

                val cookieHdr = buildMergedCookie(curUrl, pageUrl)
                val req = Request.Builder()
                    .url(curUrl)
                    .header("User-Agent", ua)
                    .header("Referer", curRef)
                    .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                    .build()

                val html = try {
                    httpClient.newCall(req).execute().use { resp ->
                        val ct = (resp.header("Content-Type") ?: "").lowercase()
                        val finalU = resp.request.url.toString()
                        if (ct.startsWith("video/") || ct.contains("mpegurl") || ct.contains("dash+xml")) {
                            resolvedDirectStreams.add(finalU)
                            try {
                                Uri.parse(finalU).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                                    resolvedRefererByHost[h] = curRef
                                }
                            } catch (_: Exception) {}
                            return finalU
                        }
                        resp.body?.string() ?: ""
                    }
                } catch (_: Exception) { "" }

                if (html.isBlank()) break

                fun cleanFcUrl(raw: String): String {
                    val unescaped = raw.replace("\\u0026", "&").replace("\\/", "/").replace("&amp;", "&").trim()
                    return resolveAbsoluteUrl(unescaped, curUrl)
                }

                // Check <source src="..."> or <video src="...">
                val mSource = Pattern.compile("<(?:source|video)[^>]+src=['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mSource.find()) {
                    val s = mSource.group(1)
                    if (!s.isNullOrBlank()) {
                        val finalStream = cleanFcUrl(s)
                        if (finalStream.startsWith("http") && !isAdOrPreviewVideoUrl(finalStream)) {
                            resolvedDirectStreams.add(finalStream)
                            try {
                                Uri.parse(finalStream).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                                    resolvedRefererByHost[h] = curOrigin
                                }
                            } catch (_: Exception) {}
                            return finalStream
                        }
                    }
                }

                // Check playerPath = '...'
                val mPath = Pattern.compile("playerPath\\s*=\\s*['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mPath.find()) {
                    val next = cleanFcUrl(mPath.group(1)!!)
                    curRef = curUrl
                    curUrl = next
                    continue
                }

                // Check <link rel="prefetch" href="...stream.php...">
                val mPrefetch = Pattern.compile("<link[^>]+rel=['\"]prefetch['\"][^>]+href=['\"]([^'\"]*stream\\.php[^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mPrefetch.find()) {
                    val next = cleanFcUrl(mPrefetch.group(1)!!)
                    curRef = curUrl
                    curUrl = next
                    continue
                }

                // Check var SRC = '...'
                val mSrc = Pattern.compile("var\\s+SRC\\s*=\\s*['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mSrc.find()) {
                    val next = cleanFcUrl(mSrc.group(1)!!)
                    curRef = curUrl
                    curUrl = next
                    continue
                }

                // Check iframe src
                val mIfr = Pattern.compile("<iframe[^>]+src=['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mIfr.find()) {
                    val next = cleanFcUrl(mIfr.group(1)!!)
                    if (!ShieldsEngine.isAdOrTracker(next)) {
                        curRef = curUrl
                        curUrl = next
                        continue
                    }
                }

                break
            }
        }

        // 4a-bis. UpBolt Embed Resolver (POST /dl with op=embed -> direct HLS master.m3u8)
        if (lower.contains("upbolt.to/e/") || lower.contains("upbolt.com/e/")) {
            val resolvedUpbolt = resolveUpboltSync(cleanUrl, pageUrl, ua)
            if (!resolvedUpbolt.isNullOrBlank()) return resolvedUpbolt
        }

        // 4a-ter. Oploverz SvelteKit SSR page -> extract first upbolt embed from streamUrl array and resolve
        if (lower.contains("oploverz.")) {
            try {
                val req = Request.Builder()
                    .url(cleanUrl)
                    .header("User-Agent", ua)
                    .build()
                val html = httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
                val mArr = Pattern.compile("streamUrl\\s*:\\s*\\[([^\\]]+)\\]", Pattern.CASE_INSENSITIVE).matcher(html)
                if (mArr.find()) {
                    val mUp = Pattern.compile("url\\s*:\\s*[\"'](https?://[^\"']*upbolt\\.(?:to|com)/e/[^\"']+)[\"']", Pattern.CASE_INSENSITIVE).matcher(mArr.group(1) ?: "")
                    if (mUp.find()) {
                        val upUrl = mUp.group(1)!!
                        val resolvedUpbolt = resolveUpboltSync(upUrl, cleanUrl, ua)
                        if (!resolvedUpbolt.isNullOrBlank()) return resolvedUpbolt
                    }
                }
            } catch (_: Exception) {}
        }

        // 4b. XHamster Resolver (Extracts decoded HLS / MP4 stream from window.initials)
        if (lower.contains("xhamster.com/videos/") || lower.contains("xhamster.desi/videos/") || lower.contains("xhamster2.com/videos/")) {
            val req = Request.Builder()
                .url(cleanUrl)
                .header("User-Agent", ua)
                .header("Referer", "https://xhamster.com/")
                .build()
            val html = try {
                httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
            } catch (_: Exception) { "" }
            if (html.isNotBlank()) {
                val mInit = Pattern.compile("window\\.initials\\s*=\\s*(\\{.*?\\});\\s*(?:window\\.|\\n|<)", Pattern.DOTALL).matcher(html)
                if (mInit.find()) {
                    try {
                        val initJson = JSONObject(mInit.group(1)!!)
                        val xpSettings = initJson.optJSONObject("xplayerSettings")
                        val sources = xpSettings?.optJSONObject("sources")
                        if (sources != null) {
                            val hlsH264 = sources.optJSONObject("hls")?.optJSONObject("h264")?.optString("url")
                            if (!hlsH264.isNullOrBlank()) {
                                val decodedHls = decodeXHamsterHex(hlsH264)
                                if (!decodedHls.isNullOrBlank() && decodedHls.startsWith("http")) {
                                    resolvedDirectStreams.add(decodedHls)
                                    resolvedRefererByHost["video-nss-b.cdnsolutions.media"] = "https://xhamster.com/"
                                    resolvedRefererByHost["video-nss-h.cdnsolutions.media"] = "https://xhamster.com/"
                                    return decodedHls
                                }
                            }
                            val stdH264 = sources.optJSONObject("standard")?.optJSONArray("h264")
                            if (stdH264 != null && stdH264.length() > 0) {
                                for (idx in stdH264.length() - 1 downTo 0) {
                                    val item = stdH264.optJSONObject(idx)
                                    val rawHex = item?.optString("url")
                                    if (!rawHex.isNullOrBlank()) {
                                        val decMp4 = decodeXHamsterHex(rawHex)
                                        if (!decMp4.isNullOrBlank() && decMp4.startsWith("http")) {
                                            resolvedDirectStreams.add(decMp4)
                                            return decMp4
                                        }
                                    }
                                }
                            }
                        }
                    } catch (_: Exception) {}
                }
            }
        }

        // 5. RPMVIP Resolver (Extracts direct stream from /api/public/resolve?file1=...)
        if (lower.contains("rpmvip.com")) {
            val fileId = when {
                url.contains("#") -> url.substringAfter("#").trim()
                url.contains("file1=") -> try { Uri.parse(url).getQueryParameter("file1") ?: "" } catch (_: Exception) { "" }
                else -> ""
            }
            if (fileId.isNotBlank()) {
                val apiUrl = "https://s1.rpmvip.com/api/public/resolve?file1=${Uri.encode(fileId)}"
                val req = Request.Builder()
                    .url(apiUrl)
                    .header("User-Agent", ua)
                    .header("Referer", if (!pageUrl.isNullOrBlank()) pageUrl else "https://s1.rpmvip.com/")
                    .build()
                val respStr = try {
                    httpClient.newCall(req).execute().use { it.body?.string() } ?: ""
                } catch (_: Exception) { "" }

                if (respStr.isNotBlank()) {
                    try {
                        val json = JSONObject(respStr)
                        val directUrl = json.optString("url", "")
                        if (directUrl.isNotBlank()) {
                            return directUrl
                        }
                    } catch (_: Exception) {}
                }
            }
        }

        // 6. Generic video host page resolution
        val genericCookie = buildMergedCookie(cleanUrl, pageUrl)
        val genericRef = getEffectiveReferer(cleanUrl, pageUrl)
        val cleanTargetNoHash = cleanUrl.substringBefore("#")
        val cleanOrigin = try {
            val u = Uri.parse(cleanTargetNoHash)
            if (!u.host.isNullOrBlank()) "${u.scheme ?: "https"}://${u.host}/" else genericRef
        } catch (_: Exception) { genericRef }
        val genericReq = Request.Builder()
            .url(cleanTargetNoHash)
            .header("User-Agent", ua)
            .apply {
                if (genericRef.isNotBlank()) header("Referer", genericRef)
                if (!genericCookie.isNullOrBlank()) header("Cookie", genericCookie)
            }
            .build()

        var genericFinalUrl = cleanTargetNoHash
        var genericContentType = ""
        val html = try {
            httpClient.newCall(genericReq).execute().use { resp ->
                genericFinalUrl = resp.request.url.toString()
                genericContentType = (resp.header("Content-Type") ?: "").lowercase()
                if (genericContentType.startsWith("video/") ||
                    genericContentType.contains("mpegurl") ||
                    genericContentType.contains("dash+xml") ||
                    (isDirectMediaStream(genericFinalUrl) && !genericContentType.contains("text/html"))
                ) {
                    if (!isAdOrPreviewVideoUrl(genericFinalUrl)) {
                        resolvedDirectStreams.add(genericFinalUrl)
                        try {
                            Uri.parse(genericFinalUrl).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                                if (genericRef.isNotBlank()) resolvedRefererByHost[h] = genericRef
                            }
                        } catch (_: Exception) {}
                        return genericFinalUrl
                    }
                }
                if (genericContentType.isBlank() || genericContentType.contains("html") || genericContentType.contains("text") || genericContentType.contains("json") || genericContentType.contains("javascript")) {
                    resp.body?.string() ?: ""
                } else ""
            }
        } catch (_: Exception) { "" }

        if (html.isNotBlank()) {
            // Follow shortlink / meta-refresh / JS location.replace redirects (e.g. t.co -> embed host)
            if (html.length < 8192 || lower.contains("://t.co/")) {
                val metaMatch = Pattern.compile(
                    "<meta[^>]+http-equiv=[\"']?refresh[\"']?[^>]+content=[\"'][^\"']*url=([^\"'\\s>]+)",
                    Pattern.CASE_INSENSITIVE
                ).matcher(html)
                val jsLocMatch = Pattern.compile(
                    "(?:window\\.)?location\\.(?:replace|assign)\\s*\\(\\s*[\"']([^\"']+)[\"']\\s*\\)",
                    Pattern.CASE_INSENSITIVE
                ).matcher(html)
                val rawRedirect = when {
                    jsLocMatch.find() -> jsLocMatch.group(1)
                    metaMatch.find() -> metaMatch.group(1)
                    else -> null
                }?.replace("\\/", "/")?.trim()
                if (!rawRedirect.isNullOrBlank()) {
                    val absRedirect = resolveAbsoluteUrl(rawRedirect, genericFinalUrl)
                    if (absRedirect.startsWith("http") && absRedirect != cleanUrl && absRedirect != pageUrl &&
                        !ShieldsEngine.isAdOrTracker(absRedirect)
                    ) {
                        val redirected = resolveSync(absRedirect, genericFinalUrl, ua, depth + 1)
                        if (!redirected.isNullOrBlank()) return redirected
                    }
                }
            }

            // Dynamic click-to-play / multi-stage wrapper (var SRC / playerPath / prefetch stream.php on any mirror domain)
            val mGenPath = Pattern.compile("(?:var\\s+SRC|playerPath)\\s*=\\s*['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(html)
            if (mGenPath.find()) {
                val rawNext = (mGenPath.group(1) ?: "").replace("\\u0026", "&").replace("\\/", "/").replace("&amp;", "&").trim()
                val absNext = resolveAbsoluteUrl(rawNext, genericFinalUrl)
                if (absNext.startsWith("http") && absNext != genericFinalUrl && absNext != cleanUrl && !ShieldsEngine.isAdOrTracker(absNext)) {
                    val resolvedChild = resolveSync(absNext, genericFinalUrl, ua, depth + 1)
                    if (!resolvedChild.isNullOrBlank()) return resolvedChild
                }
            }

            // Dynamic DoodStream /pass_md5/ embed detection even on unknown mirror domains
            if (html.contains("/pass_md5/")) {
                val dynDood = extractDoodPassMd5Stream(html, genericFinalUrl, ua)
                if (!dynDood.isNullOrBlank()) return dynDood
            }

            val combinedHtml = if (html.contains("function(p,a,c,k,e,d)")) html + "\n" + unpackPackedJs(html) else html
            val unescapedHtml = combinedHtml
                .replace("\\/", "/")
                .replace("\\u002F", "/", ignoreCase = true)
                .replace("\\u003A", ":", ignoreCase = true)
                .replace("\\u003D", "=", ignoreCase = true)
                .replace("\\u003F", "?", ignoreCase = true)
                .replace("\\u0026", "&", ignoreCase = true)
                .replace("\\x2f", "/", ignoreCase = true)
                .replace("\\x3a", ":", ignoreCase = true)
                .replace("\\x26", "&", ignoreCase = true)
                .replace("\\x3d", "=", ignoreCase = true)
                .replace("&amp;", "&")

            // XVideos / XNXX / html5player stream extraction BEFORE scanning generic <video> (which may contain pre-roll ads)
            val mXvHls = Pattern.compile("html5player\\.setVideoHLS\\s*\\(\\s*['\"]([^'\"]+)['\"]\\s*\\)", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            if (mXvHls.find()) {
                val s = resolveAbsoluteUrl(mXvHls.group(1), genericFinalUrl)
                if (s.startsWith("http") && !isAdOrPreviewVideoUrl(s)) return s
            }
            val mXvHigh = Pattern.compile("html5player\\.setVideoUrlHigh\\s*\\(\\s*['\"]([^'\"]+)['\"]\\s*\\)", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            if (mXvHigh.find()) {
                val s = resolveAbsoluteUrl(mXvHigh.group(1), genericFinalUrl)
                if (s.startsWith("http") && !isAdOrPreviewVideoUrl(s)) return s
            }
            val mXvLow = Pattern.compile("html5player\\.setVideoUrlLow\\s*\\(\\s*['\"]([^'\"]+)['\"]\\s*\\)", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            if (mXvLow.find()) {
                val s = resolveAbsoluteUrl(mXvLow.group(1), genericFinalUrl)
                if (s.startsWith("http") && !isAdOrPreviewVideoUrl(s)) return s
            }

            // Dynamic Vidara-style /api/stream embed detection across rotating mirror domains
            if (unescapedHtml.contains("/api/stream") && (unescapedHtml.contains("filecode") || unescapedHtml.contains("detectCodecs"))) {
                val dynStream = resolveVidaraApiStream(genericFinalUrl, ua)
                if (!dynStream.isNullOrBlank()) return dynStream
            }

            // Dynamic Byse Frontend detection across rotating embed domains
            if (html.contains("<title>Byse Frontend</title>", ignoreCase = true) ||
                html.contains("video-embed-mode", ignoreCase = true) ||
                html.contains("videoPagesBundle", ignoreCase = true) ||
                html.contains("| Byse</title>", ignoreCase = true)
            ) {
                val dynByse = resolveByseSync(genericFinalUrl, pageUrl, ua)
                if (!dynByse.isNullOrBlank()) return dynByse
            }

            // Check JSON-LD VideoObject contentUrl / embedUrl
            val mLd = Pattern.compile("[\"']contentUrl[\"']\\s*:\\s*[\"']([^\"']+)[\"']", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            while (mLd.find()) {
                val s = resolveAbsoluteUrl(mLd.group(1) ?: "", genericFinalUrl)
                if (s.startsWith("http") && !isAdOrPreviewVideoUrl(s) && !ShieldsEngine.isAdOrTracker(s)) {
                    resolvedDirectStreams.add(s)
                    return s
                }
            }

            // Check <meta property="og:video(:url|:secure_url)?" content="..."> & twitter:player:stream
            val mOg = Pattern.compile("<meta[^>]+(?:property|name)=[\"'](?:og:video(?::url|:secure_url)?|twitter:player:stream)[\"'][^>]+content=[\"'](https?://[^\"']+)[\"']", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            if (mOg.find()) {
                val s = resolveAbsoluteUrl(mOg.group(1), genericFinalUrl)
                if (isDirectMediaStream(s) && !isAdOrPreviewVideoUrl(s)) return s
            }

            // Check <source src/data-src="..."> and <video src/data-src="..."> (including extensionless video CDNs)
            val mSource = Pattern.compile("<(?:source|video)[^>]+(?:src|data-src)=['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            while (mSource.find()) {
                val s = resolveAbsoluteUrl(mSource.group(1) ?: "", genericFinalUrl)
                val sl = s.lowercase()
                val looksLikeNonVideo = sl.startsWith("blob:") || sl.startsWith("data:") ||
                    sl.endsWith(".jpg") || sl.endsWith(".jpeg") || sl.endsWith(".png") || sl.endsWith(".webp") ||
                    sl.endsWith(".gif") || sl.endsWith(".svg") || sl.endsWith(".js") || sl.endsWith(".css")
                if (s.startsWith("http") && !looksLikeNonVideo && !isAdOrPreviewVideoUrl(s) && !ShieldsEngine.isAdOrTracker(s)) {
                    resolvedDirectStreams.add(s)
                    try {
                        Uri.parse(s).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                            if (cleanOrigin.isNotBlank()) resolvedRefererByHost[h] = cleanOrigin
                        }
                    } catch (_: Exception) {}
                    return s
                }
            }

            // Check file: / source: / src: / hls: / mp4: / MASTER_URL / videoURL / stream_url / manifestUrl:
            val mFile = Pattern.compile(
                "[\"']?(?:file|source|sourceUrl|src|videoSrc|video_src|hls|hlsUrl|hls_url|hlsManifestUrl|MASTER_URL|masterUrl|mp4|mp4Url|mp4_url|videoURL|videoUrl|video_url|streamUrl|stream_url|stream_link|playUrl|playbackUrl|manifestUrl|wurl)[\"']?\\s*[:=]\\s*[\"']((?:https?:)?//[^\"'\\s]+\\.(?:m3u8|mpd|mp4|webm|mkv|mov)(?:[^\"'\\s]*)?)[\"']",
                Pattern.CASE_INSENSITIVE
            ).matcher(unescapedHtml)
            while (mFile.find()) {
                val s = resolveAbsoluteUrl(mFile.group(1) ?: "", genericFinalUrl)
                if (!isAdOrPreviewVideoUrl(s) && !ShieldsEngine.isAdOrTracker(s)) {
                    resolvedDirectStreams.add(s)
                    try {
                        Uri.parse(s).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                            if (cleanOrigin.isNotBlank()) resolvedRefererByHost[h] = cleanOrigin
                        }
                    } catch (_: Exception) {}
                    return s
                }
            }

            // Check hls.loadSource("...")
            val mHls = Pattern.compile("hls\\.loadSource\\s*\\(\\s*[\"']([^\"']+)[\"']\\s*\\)", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            while (mHls.find()) {
                val s = resolveAbsoluteUrl(mHls.group(1), genericFinalUrl)
                if (!isAdOrPreviewVideoUrl(s)) return s
            }

            // Check raw .m3u8 / .mpd URL anywhere in unescaped scripts/JSON (universal fallback for JS players)
            val mAnyManifest = Pattern.compile("((?:https?:)?//[^\"'\\s<>\\\\]+\\.(?:m3u8|mpd)(?:\\?[^\"'\\s<>\\\\]*)?)", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            while (mAnyManifest.find()) {
                val s = resolveAbsoluteUrl(mAnyManifest.group(1) ?: "", genericFinalUrl)
                if (s.startsWith("http") && !isAdOrPreviewVideoUrl(s) && !ShieldsEngine.isAdOrTracker(s)) {
                    resolvedDirectStreams.add(s)
                    try {
                        Uri.parse(s).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                            if (cleanOrigin.isNotBlank()) resolvedRefererByHost[h] = cleanOrigin
                        }
                    } catch (_: Exception) {}
                    return s
                }
            }

            // Check raw .mp4 / .webm URLs inside unescaped scripts/JSON (skipping thumbnails/previews/ads)
            val mAnyVideo = Pattern.compile("((?:https?:)?//[^\"'\\s<>\\\\]+\\.(?:mp4|webm|m4v)(?:\\?[^\"'\\s<>\\\\]*)?)", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
            while (mAnyVideo.find()) {
                val s = resolveAbsoluteUrl(mAnyVideo.group(1) ?: "", genericFinalUrl)
                val sl = s.lowercase()
                if (s.startsWith("http") && !isAdOrPreviewVideoUrl(s) && !ShieldsEngine.isAdOrTracker(s) &&
                    !sl.contains("/thumb") && !sl.contains("/preview") && !sl.contains("/teaser")) {
                    resolvedDirectStreams.add(s)
                    try {
                        Uri.parse(s).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                            if (cleanOrigin.isNotBlank()) resolvedRefererByHost[h] = cleanOrigin
                        }
                    } catch (_: Exception) {}
                    return s
                }
            }

            // Decode Base64-encoded http(s) stream or embed URLs (atob('aHR0cHM6Ly8...'))
            val mB64 = Pattern.compile("(?:atob\\s*\\(\\s*[\"']|[\"'])(aHR0c[A-Za-z0-9+/=]{12,})[\"']", Pattern.CASE_INSENSITIVE).matcher(combinedHtml)
            while (mB64.find()) {
                val b64Token = mB64.group(1) ?: continue
                val decodedUrl = try {
                    String(Base64.decode(b64Token, Base64.DEFAULT), Charsets.UTF_8).trim()
                } catch (_: Exception) { "" }
                if (decodedUrl.startsWith("http") && !isAdOrPreviewVideoUrl(decodedUrl) && !ShieldsEngine.isAdOrTracker(decodedUrl)) {
                    if (isDirectMediaStream(decodedUrl)) {
                        resolvedDirectStreams.add(decodedUrl)
                        return decodedUrl
                    }
                    if (depth < 2 && decodedUrl != genericFinalUrl && decodedUrl != cleanUrl) {
                        val r = resolveSync(decodedUrl, genericFinalUrl, ua, depth + 1)
                        if (!r.isNullOrBlank()) return r
                    }
                }
            }

            // Check JS FRAME_URL / EMBED_URL / PLAYER_URL / VIDEO_IFRAME pointers
            if (depth < 2) {
                val mJsFrame = Pattern.compile("(?:FRAME_URL|frameUrl|EMBED_URL|embedUrl|PLAYER_URL|playerUrl)\\s*[:=]\\s*[\"']((?:https?:)?//[^\"'\\s]+)[\"']", Pattern.CASE_INSENSITIVE).matcher(unescapedHtml)
                while (mJsFrame.find()) {
                    val fUrl = resolveAbsoluteUrl(mJsFrame.group(1) ?: "", genericFinalUrl)
                    if (fUrl.startsWith("http") && fUrl != genericFinalUrl && fUrl != cleanUrl &&
                        !isAdOrPreviewVideoUrl(fUrl) && !ShieldsEngine.isAdOrTracker(fUrl)) {
                        val r = resolveSync(fUrl, genericFinalUrl, ua, depth + 1)
                        if (!r.isNullOrBlank()) return r
                    }
                }
            }

            // Check nested iframe pointing to embeds (including lazy-loaded data-source / data-src / data-url iframes)
            val mIfrTag = Pattern.compile("<iframe([^>]+)>", Pattern.CASE_INSENSITIVE).matcher(html)
            val ifrAttrPat = Pattern.compile("(?:data-source|data-src|data-litespeed-src|data-url|src)\\s*=\\s*['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE)
            while (mIfrTag.find()) {
                val attrs = mIfrTag.group(1) ?: continue
                val mAttr = ifrAttrPat.matcher(attrs)
                val attrCandidates = LinkedHashSet<String>()
                while (mAttr.find()) {
                    val rawAttr = (mAttr.group(1) ?: "").replace("&amp;", "&").trim()
                    if (rawAttr.isNotEmpty() && !rawAttr.startsWith("about:", ignoreCase = true) && !rawAttr.startsWith("javascript:", ignoreCase = true)) {
                        attrCandidates.add(rawAttr)
                    }
                }
                for (rawIfr in attrCandidates) {
                    val ifrSrc = resolveAbsoluteUrl(rawIfr, genericFinalUrl)
                    val ifrLower = ifrSrc.lowercase()
                    if (!ifrSrc.startsWith("http") || ifrSrc == genericFinalUrl || ifrSrc == cleanUrl) continue
                    if (ShieldsEngine.isAdOrTracker(ifrSrc) || ShieldsEngine.isAffiliateOrAppHijack(ifrSrc, "") ||
                        ifrLower.contains("recaptcha") || ifrLower.contains("hcaptcha") || ifrLower.contains("turnstile") ||
                        ifrLower.contains("challenges.cloudflare") || ifrLower.contains("disqus") ||
                        ifrLower.contains("facebook.com/plugins") || ifrLower.contains("platform.twitter")
                    ) {
                        continue
                    }
                    val isKnownEmbedHost = ifrLower.contains("blogger.com/video.g") || ifrLower.contains("icefile") ||
                        ifrLower.contains("filedon.co") || ifrLower.contains("rpmvip.com") ||
                        ifrLower.contains("desustream") || ifrLower.contains("odstream") ||
                        ifrLower.contains("filecoster") || ifrLower.contains("jvplayer") || ifrLower.contains("vidoy") || ifrLower.contains("mumu") ||
                        ifrLower.contains("mp4upload") || ifrLower.contains("vidhide") || ifrLower.contains("streamwish") ||
                        ifrLower.contains("lulustream") || ifrLower.contains("vidara") || ifrLower.contains("mxzhxco8dft") ||
                        isByseHost(ifrLower) || ifrLower.contains("bigdood.") ||
                        ifrLower.contains("aceimg") || ifrLower.contains("slicedrives") ||
                        ifrLower.contains("yourupload") || ifrLower.contains("/uploads/yup/") ||
                        ifrLower.contains("miiiixdrop") || ifrLower.contains("mxdrop") ||
                        ifrLower.contains("doply") || ifrLower.contains("playmogo") || ifrLower.contains("jomblo.org") ||
                        ifrLower.contains("myvidplay") || ifrLower.contains("ds2play") || ifrLower.contains("ds2video") ||
                        ifrLower.contains("d000d") || ifrLower.contains("d0000d") || ifrLower.contains("d-s.io") ||
                        ifrLower.contains("do7go") || ifrLower.contains("dooood") || ifrLower.contains("dood") ||
                        ifrLower.contains("pixeldrain") || ifrLower.contains("154999000") ||
                        ifrLower.contains("api.tvid.app/embed") ||
                        ifrLower.contains("/e/") || ifrLower.contains("/v/") || ifrLower.contains("/d/") ||
                        ifrLower.contains("/embed") || ifrLower.contains("/play") || ifrLower.contains("player") ||
                        ifrLower.contains("video") || ifrLower.contains("stream")
                    if (isKnownEmbedHost || depth < 2) {
                        val tryDirectFirst = ifrLower.contains("vidhide") || ifrLower.contains("lulustream") ||
                            ifrLower.contains("streamwish") || ifrLower.contains("filemoon") ||
                            ifrLower.contains("filelions") || ifrLower.contains("abyssplayer")
                        if (!tryDirectFirst && isEmbedPlayerUrl(ifrSrc)) return ifrSrc
                        val resolvedNested = resolveSync(ifrSrc, genericFinalUrl, userAgent, depth + 1)
                        if (!resolvedNested.isNullOrBlank()) return resolveAbsoluteUrl(resolvedNested, ifrSrc)
                        if (isKnownEmbedHost || isEmbedPlayerUrl(ifrSrc)) return ifrSrc
                    }
                }
            }
        }

        return null
    }

    private fun extractByseCode(url: String): String {
        return try {
            val segs = Uri.parse(url).pathSegments.filter { it.isNotBlank() }
            segs.lastOrNull()?.trim() ?: ""
        } catch (_: Exception) {
            ""
        }
    }

    private fun decodeBase64Url(s: String): ByteArray {
        var norm = s.replace('-', '+').replace('_', '/')
        val mod = norm.length % 4
        if (mod != 0) norm += "=".repeat(4 - mod)
        return Base64.decode(norm, Base64.DEFAULT)
    }

    private fun encodeBase64Url(bytes: ByteArray): String {
        return Base64.encodeToString(bytes, Base64.NO_WRAP or Base64.URL_SAFE or Base64.NO_PADDING)
    }

    private fun bigIntToFixed32(v: BigInteger): ByteArray {
        val raw = v.toByteArray()
        val out = ByteArray(32)
        if (raw.size >= 32) {
            System.arraycopy(raw, raw.size - 32, out, 0, 32)
        } else {
            System.arraycopy(raw, 0, out, 32 - raw.size, raw.size)
        }
        return out
    }

    private fun derToP1363(der: ByteArray): ByteArray? {
        if (der.size < 8 || der[0] != 0x30.toByte()) return null
        var pos = 1
        var seqLen = der[pos++].toInt() and 0xFF
        if ((seqLen and 0x80) != 0) {
            val count = seqLen and 0x7F
            if (count <= 0 || count > 2 || pos + count > der.size) return null
            seqLen = 0
            for (i in 0 until count) seqLen = (seqLen shl 8) or (der[pos++].toInt() and 0xFF)
        }
        if (pos >= der.size || der[pos++] != 0x02.toByte()) return null
        val rLen = der[pos++].toInt() and 0xFF
        if (pos + rLen > der.size) return null
        val rBytes = der.copyOfRange(pos, pos + rLen)
        pos += rLen
        if (pos >= der.size || der[pos++] != 0x02.toByte()) return null
        val sLen = der[pos++].toInt() and 0xFF
        if (pos + sLen > der.size) return null
        val sBytes = der.copyOfRange(pos, pos + sLen)

        val out = ByteArray(64)
        val rCopy = minOf(rBytes.size, 32)
        System.arraycopy(rBytes, rBytes.size - rCopy, out, 32 - rCopy, rCopy)
        val sCopy = minOf(sBytes.size, 32)
        System.arraycopy(sBytes, sBytes.size - sCopy, out, 64 - sCopy, sCopy)
        return out
    }

    private fun rotl32(t: Int, e: Int): Int = (t shl e) or (t ushr (32 - e))

    private fun byseMix(e: IntArray) {
        e[0] = e[0] + e[1]
        e[3] = rotl32(e[3] xor e[0], 16)
        e[2] = e[2] + e[3]
        e[1] = rotl32(e[1] xor e[2], 12)
        e[0] = e[0] + e[1]
        e[3] = rotl32(e[3] xor e[0], 8)
        e[2] = e[2] + e[3]
        e[1] = rotl32(e[1] xor e[2], 7)
    }

    private fun solveBysePow(nonce: String, difficulty: Int): String {
        if (difficulty <= 0) return "0"
        val prefix = "$nonce:"
        val state = IntArray(4)
        val buf = IntArray(512)
        var s = 0L
        while (s < 2_000_000L) {
            val candidate = prefix + s.toString()
            state[0] = 1779033703
            state[1] = -1150833019 // 3144134277
            state[2] = 1013904242
            state[3] = -1521486534 // 2773480762
            for (i in 0 until candidate.length) {
                val b = candidate[i].code and 0xFF
                state[0] = rotl32(state[0] + b, 7)
                byseMix(state)
            }
            for (i in 0 until 8) byseMix(state)
            for (i in 0 until 512) {
                byseMix(state)
                buf[i] = state[0] xor state[2]
            }
            for (round in 0 until 2) {
                for (i in 0 until 512) {
                    val a = buf[i] and 511
                    var c = rotl32(buf[i] + buf[a], 13)
                    c = c xor (buf[(i + 1) and 511] * -1640531535) // 2654435761
                    buf[i] = c
                    state[0] = state[0] xor c
                    byseMix(state)
                }
            }
            var leadingZeros = 0
            for (i in 0 until 8) {
                byseMix(state)
                var sum = state[0]
                val base = i * 64
                for (j in 0 until 64) {
                    val d = buf[base + j]
                    sum = rotl32(sum + d, 5) xor (d * -2048144777) // 2246822519
                }
                val word = sum xor state[2]
                if (word == 0) {
                    leadingZeros += 32
                } else {
                    leadingZeros += Integer.numberOfLeadingZeros(word)
                    break
                }
            }
            if (leadingZeros >= difficulty) return s.toString()
            s++
        }
        return "0"
    }

    private fun getOrCreateByseAttest(origin: String, refererUrl: String, ua: String): ByseAttestEntry? {
        val now = System.currentTimeMillis()
        byseAttestCache[origin]?.let { cached ->
            if (cached.expiresAtMs - 30_000L > now) return cached
        }
        val kp = byseEcKeyPair ?: return null
        val ecPub = kp.public as? ECPublicKey ?: return null

        return try {
            val chReq = Request.Builder()
                .url("$origin/api/videos/access/challenge")
                .post("{}".toRequestBody("application/json; charset=utf-8".toMediaType()))
                .header("User-Agent", ua)
                .header("Origin", origin)
                .header("Referer", refererUrl)
                .header("Accept", "application/json, */*")
                .build()
            val chBody = httpClient.newCall(chReq).execute().use { resp ->
                if (!resp.isSuccessful) return@use "" else (resp.body?.string() ?: "")
            }
            if (chBody.isBlank()) return null
            val chJson = JSONObject(chBody)
            val challengeId = chJson.optString("challenge_id", "")
            val nonce = chJson.optString("nonce", "")
            if (challengeId.isBlank() || nonce.isBlank()) return null

            val signer = Signature.getInstance("SHA256withECDSA").apply {
                initSign(kp.private)
                update(nonce.toByteArray(Charsets.UTF_8))
            }
            val p1363 = derToP1363(signer.sign()) ?: return null
            val sigB64 = encodeBase64Url(p1363)

            val jwk = JSONObject().apply {
                put("kty", "EC")
                put("crv", "P-256")
                put("x", encodeBase64Url(bigIntToFixed32(ecPub.w.affineX)))
                put("y", encodeBase64Url(bigIntToFixed32(ecPub.w.affineY)))
            }
            val md = MessageDigest.getInstance("SHA-256")
            fun shaB64(tag: String): String = encodeBase64Url(md.digest("$tag:$ua".toByteArray(Charsets.UTF_8)))
            val clientObj = JSONObject().apply {
                put("user_agent", ua)
                put("platform", "Linux armv8l")
                put("pixel_ratio", 2.625)
                put("screen_width", 412)
                put("screen_height", 915)
                put("color_depth", 24)
                put("languages", org.json.JSONArray(listOf("id-ID", "en-US")))
                put("timezone", TimeZone.getDefault().id)
                put("hardware_concurrency", Runtime.getRuntime().availableProcessors().coerceAtLeast(4))
                put("device_memory", 8)
                put("touch_points", 5)
                put("webgl_vendor", "Qualcomm")
                put("webgl_renderer", "Adreno")
                put("canvas_hash", shaB64("canvas"))
                put("audio_hash", shaB64("audio"))
                put("webgl_params_hash", shaB64("webgl"))
                put("fonts_hash", shaB64("fonts"))
                put("codecs_hash", shaB64("codecs"))
                put("media_devices", "ai1ao1vi1")
                put("pointer_type", "coarse,touch")
                put("extra", JSONObject().apply {
                    put("vendor", "Google Inc.")
                    put("appVersion", "5.0")
                })
            }
            val attestPayload = JSONObject().apply {
                put("viewer_id", "")
                put("device_id", "")
                put("challenge_id", challengeId)
                put("nonce", nonce)
                put("signature", sigB64)
                put("public_key", jwk)
                put("client", clientObj)
                put("storage", JSONObject())
                put("attributes", JSONObject().apply { put("entropy", "high") })
            }
            val attReq = Request.Builder()
                .url("$origin/api/videos/access/attest")
                .post(attestPayload.toString().toRequestBody("application/json; charset=utf-8".toMediaType()))
                .header("User-Agent", ua)
                .header("Origin", origin)
                .header("Referer", refererUrl)
                .header("Accept", "application/json, */*")
                .build()
            val attBody = httpClient.newCall(attReq).execute().use { resp ->
                if (!resp.isSuccessful) return@use "" else (resp.body?.string() ?: "")
            }
            if (attBody.isBlank()) return null
            val attJson = JSONObject(attBody)
            val tok = attJson.optString("token", "")
            val vid = attJson.optString("viewer_id", "")
            val did = attJson.optString("device_id", "")
            val conf = attJson.optDouble("confidence", 0.55)
            if (tok.isBlank()) return null
            val entry = ByseAttestEntry(tok, vid, did, conf, System.currentTimeMillis() + 5 * 60_000L)
            byseAttestCache[origin] = entry
            entry
        } catch (_: Exception) {
            null
        }
    }

    private fun decryptBysePlayback(playbackObj: JSONObject): String? {
        return try {
            val ivStr = playbackObj.optString("iv", "")
            val payloadStr = playbackObj.optString("payload", "")
            val partsArr = playbackObj.optJSONArray("key_parts") ?: return null
            if (ivStr.isBlank() || payloadStr.isBlank() || partsArr.length() == 0) return null

            val allParts = ArrayList<String>(partsArr.length())
            for (i in 0 until partsArr.length()) {
                val item = partsArr.optString(i, "")
                if (item.isNotBlank()) allParts.add(item)
            }
            val verInt = playbackObj.optString("version", "").trim().toIntOrNull()
            val chosenParts = if (verInt != null && verInt in 1..20 && allParts.size >= (31 - verInt)) {
                listOf(allParts[verInt - 1], allParts[(31 - verInt) - 1])
            } else {
                allParts
            }

            val keyChunks = chosenParts.map { decodeBase64Url(it) }
            val totalKeyLen = keyChunks.sumOf { it.size }
            val keyBytes = ByteArray(totalKeyLen)
            var offset = 0
            for (chunk in keyChunks) {
                System.arraycopy(chunk, 0, keyBytes, offset, chunk.size)
                offset += chunk.size
            }

            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE, SecretKeySpec(keyBytes, "AES"), GCMParameterSpec(128, decodeBase64Url(ivStr)))
            val plainJson = String(cipher.doFinal(decodeBase64Url(payloadStr)), Charsets.UTF_8)
            val decObj = JSONObject(plainJson)
            val sources = decObj.optJSONArray("sources") ?: return null

            var bestUrl: String? = null
            var bestScore = -1
            for (i in 0 until sources.length()) {
                val srcObj = sources.optJSONObject(i) ?: continue
                val u = srcObj.optString("url", "").trim()
                if (!u.startsWith("http")) continue
                val h = srcObj.optInt("height", 0)
                val mime = srcObj.optString("mime_type", "").lowercase()
                val score = h + if (mime.contains("mpegurl") || u.contains(".m3u8", true)) 5000 else 0
                if (score > bestScore) {
                    bestScore = score
                    bestUrl = u
                }
            }
            bestUrl
        } catch (_: Exception) {
            null
        }
    }

    fun resolveByseSync(targetUrl: String, pageUrl: String?, userAgent: String?): String? {
        val code = extractByseCode(targetUrl)
        if (code.length < 4) return null
        val ua = (userAgent ?: AntiBlockEngine.defaultUserAgent
            ?: "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36")
            .replace("; wv", "")
        val origUri = try { Uri.parse(targetUrl) } catch (_: Exception) { return null }
        val origScheme = origUri.scheme ?: "https"
        val origHost = origUri.host ?: return null
        val origOrigin = "$origScheme://$origHost"

        val parentUri = try { if (!pageUrl.isNullOrBlank()) Uri.parse(pageUrl) else null } catch (_: Exception) { null }
        val parentHost = parentUri?.host?.removePrefix("www.")?.lowercase() ?: ""
        val parentRef = if (!pageUrl.isNullOrBlank() && pageUrl.startsWith("http")) pageUrl else "$origOrigin/"

        fun addByseEmbedHeaders(b: Request.Builder, refPage: String, eOrigin: String?, eRef: String?, eParent: String?) {
            b.header("User-Agent", ua)
            b.header("Referer", refPage)
            b.header("Accept", "application/json, */*")
            if (!eOrigin.isNullOrBlank()) b.header("X-Embed-Origin", eOrigin)
            if (!eRef.isNullOrBlank()) b.header("X-Embed-Referer", eRef)
            if (!eParent.isNullOrBlank()) b.header("X-Embed-Parent", eParent)
        }

        // 1. Probe /embed/details to uncover rotated embed_frame_url and poster_url
        var activeOrigin = origOrigin
        var activeFrameUrl = targetUrl
        val detReq = Request.Builder().url("$origOrigin/api/videos/$code/embed/details").apply {
            addByseEmbedHeaders(this, targetUrl, parentHost.ifBlank { null }, parentRef, null)
        }.build()
        try {
            httpClient.newCall(detReq).execute().use { resp ->
                if (resp.isSuccessful) {
                    val dJson = JSONObject(resp.body?.string() ?: "{}")
                    val poster = dJson.optString("poster_url", "").trim()
                    if (poster.startsWith("http")) {
                        bysePosterCache[stripMediaFragment(targetUrl)] = poster
                    }
                    val frameUrl = dJson.optString("embed_frame_url", "").trim()
                    if (frameUrl.startsWith("http")) {
                        val fUri = Uri.parse(frameUrl)
                        if (!fUri.host.isNullOrBlank()) {
                            activeOrigin = "${fUri.scheme ?: "https"}://${fUri.host}"
                            activeFrameUrl = frameUrl
                        }
                    }
                }
            }
        } catch (_: Exception) {}

        val headerAttempts = mutableListOf<Triple<String, String, String?>>()
        if (activeOrigin != origOrigin) {
            if (parentHost.isNotBlank()) {
                headerAttempts.add(Triple(parentHost, parentRef, targetUrl))
            }
            headerAttempts.add(Triple(origHost, "$origOrigin/", targetUrl))
        } else {
            if (parentHost.isNotBlank()) {
                headerAttempts.add(Triple(parentHost, parentRef, null))
            }
            headerAttempts.add(Triple(origHost, "$origOrigin/", targetUrl))
        }

        val attest = getOrCreateByseAttest(activeOrigin, activeFrameUrl, ua) ?: return null
        val fpJson = JSONObject().apply {
            put("token", attest.token)
            put("viewer_id", attest.viewerId)
            put("device_id", attest.deviceId)
            put("confidence", attest.confidence)
        }

        for ((idx, hdrTuple) in headerAttempts.withIndex()) {
            val (eOrigin, eRef, eParent) = hdrTuple
            var captchaToken: String? = null

            // 2. Check /embed/settings for captcha requirement and poster fallback
            var captchaRequired = true
            try {
                val setReq = Request.Builder().url("$activeOrigin/api/videos/$code/embed/settings").apply {
                    addByseEmbedHeaders(this, activeFrameUrl, eOrigin, eRef, eParent)
                }.build()
                httpClient.newCall(setReq).execute().use { resp ->
                    if (resp.isSuccessful) {
                        val sJson = JSONObject(resp.body?.string() ?: "{}")
                        captchaRequired = sJson.optBoolean("captcha_required", true)
                    }
                }
            } catch (_: Exception) {}

            // 3. Solve PoW captcha when required
            if (captchaRequired) {
                try {
                    val capBody = JSONObject().apply { put("fingerprint", fpJson) }.toString()
                    val capReq = Request.Builder()
                        .url("$activeOrigin/api/videos/$code/embed/captcha")
                        .post(capBody.toRequestBody("application/json; charset=utf-8".toMediaType()))
                        .header("Origin", activeOrigin)
                        .apply { addByseEmbedHeaders(this, activeFrameUrl, eOrigin, eRef, eParent) }
                        .build()
                    val capJsonStr = httpClient.newCall(capReq).execute().use { resp ->
                        if (resp.isSuccessful) (resp.body?.string() ?: "") else ""
                    }
                    if (capJsonStr.isNotBlank()) {
                        val capJson = JSONObject(capJsonStr)
                        val nonce = capJson.optString("pow_nonce", "")
                        val diff = capJson.optInt("pow_difficulty", 0)
                        val powToken = capJson.optString("pow_token", "")
                        if (nonce.isNotBlank() && powToken.isNotBlank()) {
                            val solution = solveBysePow(nonce, diff)
                            val verPayload = JSONObject().apply {
                                put("pow_token", powToken)
                                put("solution", solution)
                                put("fingerprint", fpJson)
                            }.toString()
                            val verReq = Request.Builder()
                                .url("$activeOrigin/api/videos/$code/embed/captcha/verify")
                                .post(verPayload.toRequestBody("application/json; charset=utf-8".toMediaType()))
                                .header("Origin", activeOrigin)
                                .apply { addByseEmbedHeaders(this, activeFrameUrl, eOrigin, eRef, eParent) }
                                .build()
                            httpClient.newCall(verReq).execute().use { vResp ->
                                if (vResp.isSuccessful) {
                                    val vJson = JSONObject(vResp.body?.string() ?: "{}")
                                    if (vJson.optString("status") == "ok") {
                                        captchaToken = vJson.optString("token", "").takeIf { it.isNotBlank() }
                                    }
                                }
                            }
                        }
                    }
                } catch (_: Exception) {}
            }

            // 4. Request encrypted playback payload and decrypt sources
            try {
                val pbPayload = JSONObject().apply { put("fingerprint", fpJson) }.toString()
                val pbReq = Request.Builder()
                    .url("$activeOrigin/api/videos/$code/embed/playback")
                    .post(pbPayload.toRequestBody("application/json; charset=utf-8".toMediaType()))
                    .header("Origin", activeOrigin)
                    .apply {
                        addByseEmbedHeaders(this, activeFrameUrl, eOrigin, eRef, eParent)
                        if (!captchaToken.isNullOrBlank()) header("X-Captcha-Token", captchaToken!!)
                    }
                    .build()
                val pbBody = httpClient.newCall(pbReq).execute().use { resp ->
                    resp.body?.string() ?: ""
                }
                if (pbBody.isNotBlank()) {
                    val pbJson = JSONObject(pbBody)
                    val encPb = pbJson.optJSONObject("playback")
                    if (encPb != null) {
                        val streamUrl = decryptBysePlayback(encPb)
                        if (!streamUrl.isNullOrBlank()) {
                            resolvedDirectStreams.add(streamUrl)
                            registerStreamReferer(streamUrl, "$activeOrigin/")
                            return streamUrl
                        }
                    } else if (idx == 0 && pbJson.optString("error").contains("embedding from this domain", ignoreCase = true)) {
                        continue
                    }
                }
            } catch (_: Exception) {}
        }

        // 5. Fallback: try direct /playback endpoint on outer origin
        try {
            val watchPayload = JSONObject().apply { put("fingerprint", fpJson) }.toString()
            val wReq = Request.Builder()
                .url("$origOrigin/api/videos/$code/playback")
                .post(watchPayload.toRequestBody("application/json; charset=utf-8".toMediaType()))
                .header("Origin", origOrigin)
                .header("Referer", "$origOrigin/d/$code")
                .header("User-Agent", ua)
                .header("Accept", "application/json, */*")
                .build()
            val wBody = httpClient.newCall(wReq).execute().use { resp -> resp.body?.string() ?: "" }
            if (wBody.isNotBlank()) {
                val wJson = JSONObject(wBody)
                wJson.optJSONObject("playback")?.let { encPb ->
                    val streamUrl = decryptBysePlayback(encPb)
                    if (!streamUrl.isNullOrBlank()) {
                        resolvedDirectStreams.add(streamUrl)
                        registerStreamReferer(streamUrl, "$origOrigin/")
                        return streamUrl
                    }
                }
            }
        } catch (_: Exception) {}

        return null
    }

    fun resolveBigdoodSync(targetUrl: String, pageUrl: String?, userAgent: String? = null): String? {
        val clean = stripMediaFragment(targetUrl).substringBefore("#")
        val uri = try { Uri.parse(clean) } catch (_: Exception) { return null }
        val host = uri.host?.lowercase()?.takeIf { it.isNotBlank() } ?: return null
        val origin = "${uri.scheme ?: "https"}://$host"
        val effUa = userAgent
            ?: "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"

        val gIdx = clean.indexOf("/g/", ignoreCase = true)
        if (gIdx != -1) {
            val rawAfterG = clean.substring(gIdx + 3).substringBefore("?").trim()
            if (rawAfterG.isNotEmpty()) {
                val decodedTarget = try {
                    java.net.URLDecoder.decode(rawAfterG, "UTF-8")
                } catch (_: Exception) {
                    rawAfterG
                }
                val encodedParam = try {
                    java.net.URLEncoder.encode(decodedTarget, "UTF-8")
                } catch (_: Exception) {
                    rawAfterG
                }
                val apiUrl = "$origin/g/api/resolve?url=$encodedParam"
                val req = Request.Builder()
                    .url(apiUrl)
                    .header("User-Agent", effUa)
                    .header("Referer", clean)
                    .header("Origin", origin)
                    .header("Accept", "application/json, */*")
                    .build()
                val jsonStr = try {
                    httpClient.newCall(req).execute().use { resp ->
                        if (resp.isSuccessful) resp.body?.string() ?: "" else ""
                    }
                } catch (_: Exception) { "" }
                if (jsonStr.isNotBlank()) {
                    try {
                        val json = JSONObject(jsonStr)
                        val poster = json.optString("poster", "").ifBlank { json.optString("posterUrl", "") }.trim()
                        if (poster.startsWith("http")) {
                            bysePosterCache[clean] = poster
                        }
                        if (json.optBoolean("fallback", false)) {
                            val fbUrl = json.optString("url", "").trim()
                            if (fbUrl.startsWith("http")) {
                                return resolveSync(fbUrl, clean, effUa, 1) ?: fbUrl
                            }
                        }
                        val sourceUrl = json.optString("sourceUrl", "").trim()
                        if (sourceUrl.startsWith("http")) {
                            val noRef = json.optBoolean("noReferrer", false)
                            val mediaRef = json.optString("mediaReferer", "").trim()
                            try {
                                Uri.parse(sourceUrl).host?.lowercase()?.takeIf { it.isNotEmpty() }?.let { h ->
                                    if (noRef) {
                                        resolvedNoRefererHosts.add(h)
                                        resolvedRefererByHost.remove(h)
                                    } else {
                                        resolvedNoRefererHosts.remove(h)
                                        resolvedRefererByHost[h] = if (mediaRef.startsWith("http")) mediaRef else "$origin/"
                                    }
                                }
                            } catch (_: Exception) {}
                            resolvedDirectStreams.add(sourceUrl)
                            return sourceUrl
                        }
                    } catch (_: Exception) {}
                }
            }
            return null
        }

        // Standard Bigdood wrapper (/e/<id>, /v/<id>, /embed/<id>) hosting lazy-loaded mirrors (data-source / data-url)
        val pageRef = pageUrl?.takeIf { it.startsWith("http") } ?: "$origin/"
        val html = try {
            val req = Request.Builder()
                .url(clean)
                .header("User-Agent", effUa)
                .header("Referer", pageRef)
                .header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")
                .build()
            httpClient.newCall(req).execute().use { resp ->
                if (resp.isSuccessful) resp.body?.string() ?: "" else ""
            }
        } catch (_: Exception) { "" }

        if (html.isNotBlank()) {
            val mirrorCandidates = LinkedHashSet<String>()
            val attrPat = Pattern.compile("(?:data-source|data-url|data-src)\\s*=\\s*['\"](https?://[^'\"]+)['\"]", Pattern.CASE_INSENSITIVE)
            val mAttr = attrPat.matcher(html)
            while (mAttr.find()) {
                val u = (mAttr.group(1) ?: "").replace("&amp;", "&").trim()
                if (u.startsWith("http") && !ShieldsEngine.isAdOrTracker(u)) {
                    mirrorCandidates.add(u)
                }
            }
            val ifrPat = Pattern.compile("<iframe[^>]+src=['\"](https?://[^'\"]+)['\"]", Pattern.CASE_INSENSITIVE)
            val mIfr = ifrPat.matcher(html)
            while (mIfr.find()) {
                val u = (mIfr.group(1) ?: "").replace("&amp;", "&").trim()
                if (u.startsWith("http") && !u.equals(clean, ignoreCase = true) && !ShieldsEngine.isAdOrTracker(u)) {
                    mirrorCandidates.add(u)
                }
            }
            for (mirrorUrl in mirrorCandidates) {
                val resolved = resolveSync(mirrorUrl, clean, effUa, 1)
                if (!resolved.isNullOrBlank() && isDirectMediaStream(resolved)) {
                    return resolved
                }
            }
        }
        return null
    }

    /**
     * Resolves single-use TVid/VidLyx embed tokens (`https://api.tvid.app/embed/<token>`) ONCE,
     * extracting `window.__VX_BOOTSTRAP_VIDEO__.direct_url` (HLS `.m3u8` or MP4 `public-media`)
     * and caching it so Clean Player / Download never re-hits an already-consumed token (`LINK_EXPIRED`).
     */
    fun resolveTvidEmbedSync(targetUrl: String, pageUrl: String?, userAgent: String? = null, allowMintRetry: Boolean = true): String? {
        val clean = stripMediaFragment(targetUrl).substringBefore("#")
        if (!isTvidEmbedUrl(clean)) return null

        val now = System.currentTimeMillis()
        tvidEmbedCache[clean]?.let { cached ->
            if (now < cached.expiresAtMs) {
                if (!cached.posterUrl.isNullOrBlank()) {
                    bysePosterCache[clean] = cached.posterUrl
                }
                return cached.streamUrl
            }
        }

        val effUa = userAgent
            ?: "Mozilla/5.0 (Linux; Android 12) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"
        val embedReferer = try {
            val refSource = pageUrl?.takeIf { it.startsWith("http") && !it.contains("tvid.app", ignoreCase = true) }
            if (refSource != null) {
                val pUri = Uri.parse(refSource)
                "${pUri.scheme ?: "https"}://${pUri.host}/"
            } else {
                "https://vidlyx.com.de/"
            }
        } catch (_: Exception) {
            "https://vidlyx.com.de/"
        }

        val req = Request.Builder()
            .url(clean)
            .header("User-Agent", effUa)
            .header("Referer", embedReferer)
            .header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")
            .header("Accept-Language", "id-ID,id;q=0.9,en-US;q=0.8,en;q=0.7")
            .build()

        var statusCode = 0
        val body = try {
            httpClient.newCall(req).execute().use { resp ->
                statusCode = resp.code
                resp.body?.string() ?: ""
            }
        } catch (_: Exception) {
            ""
        }

        if (statusCode in 200..299 && body.isNotBlank()) {
            val mDirect = Pattern.compile("\"direct_url\"\\s*:\\s*\"([^\"]+)\"").matcher(body)
            if (mDirect.find()) {
                val rawDirect = mDirect.group(1)
                    ?.replace("\\u0026", "&")
                    ?.replace("\\/", "/")
                    ?.replace("&amp;", "&")
                    ?.replace("|", "%7C")
                    ?.trim() ?: ""
                if (rawDirect.startsWith("http://") || rawDirect.startsWith("https://")) {
                    val mThumb = Pattern.compile("\"thumbnail\"\\s*:\\s*\"([^\"]+)\"").matcher(body)
                    val posterUrl = if (mThumb.find()) {
                        mThumb.group(1)
                            ?.replace("\\u0026", "&")
                            ?.replace("\\/", "/")
                            ?.replace("&amp;", "&")
                            ?.trim()
                    } else null
                    if (!posterUrl.isNullOrBlank() && posterUrl.startsWith("http")) {
                        bysePosterCache[clean] = posterUrl
                    }

                    val mExp = Pattern.compile("\"expires_at\"\\s*:\\s*(\\d+)").matcher(body)
                    val expiresAtMs = if (mExp.find()) {
                        val expSec = mExp.group(1)?.toLongOrNull() ?: 0L
                        val targetMs = if (expSec > 0L) (expSec * 1000L) - 60_000L else now + 15 * 60_000L
                        targetMs.coerceIn(now + 5 * 60_000L, now + 25 * 60_000L)
                    } else {
                        now + 15 * 60_000L
                    }

                    if (tvidEmbedCache.size > 120) tvidEmbedCache.clear()
                    tvidEmbedCache[clean] = CachedTvidStream(rawDirect, posterUrl, expiresAtMs)
                    registerStreamReferer(rawDirect, "https://api.tvid.app/")
                    resolvedRefererByHost["api.tvid.app"] = "https://api.tvid.app/"
                    resolvedRefererByHost["player.tvid.app"] = "https://api.tvid.app/"
                    resolvedDirectStreams.add(rawDirect)
                    return rawDirect
                }
            }
        }

        // Token was already consumed (410 Gone / LINK_EXPIRED): mint a fresh embed token from the parent share/open page
        val tokenExpired = statusCode == 410 || statusCode == 403 || statusCode == 404 ||
            body.contains("LINK_EXPIRED", ignoreCase = true) || body.contains("Token used", ignoreCase = true)
        if (allowMintRetry && tokenExpired && !pageUrl.isNullOrBlank() && pageUrl.startsWith("http") &&
            !pageUrl.equals(clean, ignoreCase = true) && !pageUrl.contains("tvid.app/embed/", ignoreCase = true)
        ) {
            try {
                val cookieHdr = buildMergedCookie(pageUrl, pageUrl)
                val pageReq = Request.Builder()
                    .url(pageUrl)
                    .header("User-Agent", effUa)
                    .header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")
                    .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                    .build()
                val pageHtml = httpClient.newCall(pageReq).execute().use { resp ->
                    if (resp.isSuccessful) resp.body?.string() ?: "" else ""
                }
                val mFresh = Pattern.compile("https?://api\\.tvid\\.app/embed/[A-Za-z0-9_-]+", Pattern.CASE_INSENSITIVE).matcher(pageHtml)
                if (mFresh.find()) {
                    val freshEmbed = mFresh.group(0)?.trim() ?: ""
                    if (freshEmbed.startsWith("http") && !freshEmbed.equals(clean, ignoreCase = true)) {
                        val freshStream = resolveTvidEmbedSync(freshEmbed, pageUrl, effUa, allowMintRetry = false)
                        if (!freshStream.isNullOrBlank()) {
                            tvidEmbedCache[freshEmbed]?.let { tvidEmbedCache[clean] = it }
                            return freshStream
                        }
                    }
                }
            } catch (_: Exception) {}
        }

        return null
    }

    /**
     * Resolves Eporner video pages (`eporner.com/video-...`, `/hd-porn/...`, `/embed/...`)
     * by converting `EP.video.player.hash` (32-char hex -> 4x8 base36 chunks) and querying `/xhr/video/<vid>`.
     */
    fun resolveEpornerSync(targetUrl: String, pageUrl: String?, userAgent: String? = null): String? {
        val clean = stripMediaFragment(targetUrl).substringBefore("#")
        val uri = try { Uri.parse(clean) } catch (_: Exception) { return null }
        val host = uri.host?.lowercase()?.takeIf { it.contains("eporner.com") } ?: return null
        val origin = "${uri.scheme ?: "https"}://$host"
        val effUa = userAgent
            ?: "Mozilla/5.0 (Linux; Android 12) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"

        val cookieHdr = buildMergedCookie(clean, pageUrl)
        val html = try {
            val req = Request.Builder()
                .url(clean)
                .header("User-Agent", effUa)
                .header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")
                .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                .build()
            httpClient.newCall(req).execute().use { resp ->
                if (resp.isSuccessful) resp.body?.string() ?: "" else ""
            }
        } catch (_: Exception) { "" }
        if (html.isBlank()) return null

        val mVid = Pattern.compile("EP\\.video\\.player\\.vid\\s*=\\s*['\"]([A-Za-z0-9_-]+)['\"]").matcher(html)
        val mHash = Pattern.compile("EP\\.video\\.player\\.hash\\s*=\\s*['\"]([0-9a-fA-F]{32})['\"]").matcher(html)
        if (!mVid.find() || !mHash.find()) return null
        val vid = mVid.group(1)?.trim() ?: return null
        val rawHash = mHash.group(1)?.trim() ?: return null
        if (rawHash.length != 32) return null

        val b36Hash = try {
            (0 until 32 step 8).joinToString("") { i ->
                rawHash.substring(i, i + 8).toLong(16).toString(36)
            }
        } catch (_: Exception) { return null }

        val xhrUrl = "$origin/xhr/video/$vid?hash=$b36Hash&domain=$host&fallback=false&embed=false&supportedFormats=hls,dash,mp4"
        val xhrJsonStr = try {
            val xhrReq = Request.Builder()
                .url(xhrUrl)
                .header("User-Agent", effUa)
                .header("Referer", clean)
                .header("X-Requested-With", "XMLHttpRequest")
                .header("Accept", "application/json, text/javascript, */*; q=0.01")
                .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                .build()
            httpClient.newCall(xhrReq).execute().use { resp ->
                if (resp.isSuccessful) resp.body?.string() ?: "" else ""
            }
        } catch (_: Exception) { "" }
        if (xhrJsonStr.isBlank()) return null

        return extractBestEpornerStreamFromJson(xhrJsonStr, "$origin/")
    }

    fun extractBestEpornerStreamFromJson(jsonStr: String, refererOrigin: String = "https://www.eporner.com/"): String? {
        return try {
            val root = JSONObject(jsonStr)
            val sources = root.optJSONObject("sources") ?: return null
            var bestMp4: String? = null
            var bestRes = -1
            val mp4Obj = sources.optJSONObject("mp4")
            if (mp4Obj != null) {
                val keys = mp4Obj.keys()
                while (keys.hasNext()) {
                    val k = keys.next()
                    val entry = mp4Obj.optJSONObject(k) ?: continue
                    val src = entry.optString("src", "").trim()
                    if (src.startsWith("http")) {
                        val res = Regex("(\\d{3,4})p", RegexOption.IGNORE_CASE).find(k)?.groupValues?.get(1)?.toIntOrNull()
                            ?: if (entry.optBoolean("default", false)) 720 else 360
                        if (res > bestRes) {
                            bestRes = res
                            bestMp4 = src
                        }
                    }
                }
            }
            val hlsSrc = sources.optJSONObject("hls")?.optJSONObject("auto")?.optString("src", "")?.trim()
                ?.takeIf { it.startsWith("http") }
            val chosen = bestMp4 ?: hlsSrc ?: return null
            registerStreamReferer(chosen, refererOrigin)
            resolvedDirectStreams.add(chosen)
            chosen
        } catch (_: Exception) {
            null
        }
    }
}
