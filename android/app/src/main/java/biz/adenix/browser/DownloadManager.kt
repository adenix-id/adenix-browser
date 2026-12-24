package biz.adenix.browser

import android.Manifest
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.media.MediaScannerConnection
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import android.webkit.CookieManager
import android.webkit.URLUtil
import android.widget.Toast
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.documentfile.provider.DocumentFile
import okhttp3.Call
import okhttp3.Request
import okhttp3.Response
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStream
import java.net.URI
import java.text.DecimalFormat
import java.util.concurrent.ConcurrentHashMap
import javax.crypto.Cipher
import javax.crypto.spec.IvParameterSpec
import javax.crypto.spec.SecretKeySpec

data class DownloadTask(
    val id: Int,
    val url: String,
    val filename: String,
    val mimeType: String,
    @Volatile var totalBytes: Long,
    @Volatile var downloadedBytes: Long = 0L,
    @Volatile var progressPercent: Int = 0,
    @Volatile var statusText: String = "Mempersiapkan...",
    val timestamp: Long = System.currentTimeMillis(),
    @Volatile var isPaused: Boolean = false,
    @Volatile var isCancelled: Boolean = false,
    var userAgent: String? = null,
    var referer: String? = null,
    var tempFile: File? = null,
    @Volatile var currentCall: Call? = null
)

object DownloadManagerHelper {

    const val ACTION_DOWNLOAD_PAUSE = "biz.adenix.browser.ACTION_DOWNLOAD_PAUSE"
    const val ACTION_DOWNLOAD_RESUME = "biz.adenix.browser.ACTION_DOWNLOAD_RESUME"
    const val ACTION_DOWNLOAD_CANCEL = "biz.adenix.browser.ACTION_DOWNLOAD_CANCEL"

    private const val CHANNEL_ID = "adenix_downloads"
    private const val CHANNEL_NAME = "Adenix Downloads"
    private val mainHandler = Handler(Looper.getMainLooper())

    private val activeTasks = ConcurrentHashMap<Int, DownloadTask>()

    fun getActiveTasks(): List<DownloadTask> {
        return activeTasks.values
            .filter { !it.isCancelled }
            .sortedByDescending { it.timestamp }
    }

    fun getPendingIntentFlags(): Int {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        } else {
            PendingIntent.FLAG_UPDATE_CURRENT
        }
    }

    val webAssetExtensions = setOf(
        "woff", "woff2", "ttf", "otf", "eot",
        "css", "js", "mjs", "json", "xml",
        "png", "jpg", "jpeg", "webp", "gif", "ico", "svg", "avif", "bmp",
        "html", "htm", "php", "asp", "aspx", "jsp",
        "wasm", "map", "m3u8"
    )

    fun isWebAsset(url: String?, filename: String? = null, mimeType: String? = null): Boolean {
        val cleanUrl = (url ?: "").substringBefore("?").substringBefore("#").lowercase()
        val urlExt = cleanUrl.substringAfterLast(".", "")
        val fn = (filename ?: "").lowercase()
        val fnExt = fn.substringAfterLast(".", "")
        val mime = (mimeType ?: "").lowercase().trim()

        if (urlExt in webAssetExtensions || fnExt in webAssetExtensions) {
            return true
        }

        if (mime.startsWith("font/") ||
            mime.startsWith("text/css") ||
            mime.startsWith("text/javascript") ||
            mime.startsWith("application/javascript") ||
            mime.startsWith("application/x-javascript") ||
            mime.startsWith("image/") ||
            mime.startsWith("text/html") ||
            mime == "application/json" ||
            mime == "application/wasm"
        ) {
            return true
        }

        return false
    }

    fun resolveFilename(url: String, contentDisposition: String?, mimeType: String?): String {
        // 1. Try Content-Disposition filename* or filename
        if (!contentDisposition.isNullOrEmpty()) {
            val cd = contentDisposition
            val fnStar = Regex("filename\\*\\s*=\\s*UTF-8''([^;]+)", RegexOption.IGNORE_CASE).find(cd)
            if (fnStar != null) {
                try {
                    val decoded = Uri.decode(fnStar.groupValues[1].trim('\"', '\''))
                    if (decoded.isNotBlank()) return sanitizeFilename(decoded)
                } catch (_: Exception) {}
            }
            val fnNormal = Regex("filename\\s*=\\s*\"?([^\";]+)\"?", RegexOption.IGNORE_CASE).find(cd)
            if (fnNormal != null) {
                val candidate = fnNormal.groupValues[1].trim('\"', '\'')
                if (candidate.isNotBlank()) return sanitizeFilename(candidate)
            }
        }

        // 2. Try URL path
        try {
            val path = Uri.parse(url).lastPathSegment
            if (!path.isNullOrEmpty() && path.contains(".") && !path.endsWith("/")) {
                return sanitizeFilename(path)
            }
        } catch (_: Exception) {}

        // 3. Fallback to URLUtil.guessFileName
        val guessed = URLUtil.guessFileName(url, contentDisposition, mimeType)
        return sanitizeFilename(guessed)
    }

    private fun sanitizeFilename(name: String): String {
        return name.replace(Regex("[\\\\/:*?\"<>|]"), "_")
            .ifBlank { "download_${System.currentTimeMillis()}" }
    }

    private fun ensureChannel(context: Context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val nm = context.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
            if (nm != null && nm.getNotificationChannel(CHANNEL_ID) == null) {
                val channel = NotificationChannel(CHANNEL_ID, CHANNEL_NAME, NotificationManager.IMPORTANCE_LOW).apply {
                    description = "Status unduhan file Adenix Browser"
                    setShowBadge(false)
                }
                nm.createNotificationChannel(channel)
            }
        }
    }

    private fun resolveAbsoluteDownloadUrl(rawUrl: String, baseUrl: String?): String {
        val trimmed = rawUrl.trim()
        if (trimmed.isEmpty()) return ""
        if (trimmed.startsWith("http://") || trimmed.startsWith("https://")) return trimmed
        if (trimmed.startsWith("//")) return "https:$trimmed"
        if (!baseUrl.isNullOrBlank()) {
            try {
                val resolved = URI(baseUrl).resolve(trimmed).toString()
                if (resolved.startsWith("http://") || resolved.startsWith("https://")) return resolved
            } catch (_: Exception) {}
        }
        return trimmed
    }

    private fun isHlsUrl(url: String, mimeType: String?): Boolean {
        val lower = url.substringBefore("?").substringBefore("#").lowercase()
        val mime = (mimeType ?: "").lowercase()
        return lower.endsWith(".m3u8") || mime.contains("mpegurl") || mime.contains("vnd.apple.mpegurl")
    }

    /**
     * Start a new download from URL (automatically resolves relative URLs & converts HLS .m3u8 to MP4).
     */
    fun download(
        context: Context,
        url: String,
        userAgent: String?,
        contentDisposition: String?,
        mimeType: String?,
        referer: String? = null,
        expectedTotalBytes: Long = 0L
    ) {
        val appCtx = context.applicationContext
        val rawAbs = resolveAbsoluteDownloadUrl(url, referer)
        val absUrl = VideoResolverHelper.stripMediaFragment(rawAbs)
        if (!absUrl.startsWith("http://") && !absUrl.startsWith("https://")) {
            mainHandler.post {
                Toast.makeText(appCtx, "Unduhan gagal: tautan tidak valid ($absUrl)", Toast.LENGTH_LONG).show()
            }
            return
        }

        if (isHlsUrl(absUrl, mimeType)) {
            val hlsName = resolveFilename(absUrl, contentDisposition, "video/mp4")
                .let { if (it.endsWith(".m3u8", ignoreCase = true)) "${it.substringBeforeLast(".")}.mp4" else if (!it.endsWith(".mp4", ignoreCase = true)) "${it.substringBeforeLast(".")}.mp4" else it }
            downloadHlsVideo(appCtx, absUrl, hlsName, userAgent, referer)
            return
        }

        if (isWebAsset(absUrl, null, mimeType)) return

        ensureChannel(appCtx)

        val notifId = (System.currentTimeMillis() % 100000).toInt() + 1000
        val finalFilename = resolveFilename(absUrl, contentDisposition, mimeType)
        if (isWebAsset(absUrl, finalFilename, mimeType)) return

        val finalMime = mimeType ?: "application/octet-stream"
        val tempDir = appCtx.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS) ?: appCtx.cacheDir
        val tempFile = File(tempDir, "adenix_dl_${notifId}.part")

        val task = DownloadTask(
            id = notifId,
            url = absUrl,
            filename = finalFilename,
            mimeType = finalMime,
            totalBytes = if (expectedTotalBytes > 0L) expectedTotalBytes else -1L,
            statusText = "Mempersiapkan...",
            userAgent = userAgent ?: AntiBlockEngine.defaultUserAgent,
            referer = referer,
            tempFile = tempFile
        )
        activeTasks[notifId] = task

        mainHandler.post {
            Toast.makeText(appCtx, "Mulai mengunduh: $finalFilename", Toast.LENGTH_SHORT).show()
        }

        Thread {
            if (absUrl.contains("googlevideo.com")) {
                val nm = appCtx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
                var lastErr: String? = null
                val ok = downloadStreamToFile(
                    appCtx, nm, task, absUrl, tempFile,
                    "Mengunduh", 0L, expectedTotalBytes
                ) { err -> lastErr = err }
                if (task.isCancelled) {
                    tempFile.delete()
                    nm.cancel(task.id)
                    activeTasks.remove(task.id)
                } else if (ok && tempFile.exists() && tempFile.length() > 0L) {
                    task.progressPercent = 100
                    publishCompletedDownload(appCtx, nm, task, tempFile)
                    activeTasks.remove(task.id)
                } else {
                    tempFile.delete()
                    showFailedNotification(appCtx, nm, task, lastErr ?: "Gagal mengunduh media YouTube")
                    activeTasks.remove(task.id)
                }
            } else {
                executeDownload(appCtx, task, initialInputStream = null, initialResponse = null)
            }
        }.start()
    }

    /**
     * Download streaming from an already-executed OkHttp response.
     */
    fun downloadFromResponse(
        context: Context,
        response: Response,
        url: String,
        contentDisposition: String?,
        mimeType: String?,
        referer: String?
    ) {
        if (isWebAsset(url, null, mimeType)) {
            try { response.close() } catch (_: Exception) {}
            return
        }

        val appCtx = context.applicationContext
        ensureChannel(appCtx)

        val notifId = (System.currentTimeMillis() % 100000).toInt() + 1000
        val finalCd = response.header("Content-Disposition") ?: contentDisposition
        val finalMime = response.header("Content-Type")?.split(";")?.first()?.trim()
            ?.ifBlank { mimeType } ?: mimeType ?: "application/octet-stream"
        val finalFilename = resolveFilename(response.request.url.toString().ifBlank { url }, finalCd, finalMime)
        if (isWebAsset(url, finalFilename, finalMime)) {
            try { response.close() } catch (_: Exception) {}
            return
        }

        val body = response.body
        if (body == null) {
            try { response.close() } catch (_: Exception) {}
            mainHandler.post {
                Toast.makeText(appCtx, "Unduhan gagal: Konten kosong", Toast.LENGTH_LONG).show()
            }
            return
        }

        val totalBytes = body.contentLength()
        val tempDir = appCtx.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS) ?: appCtx.cacheDir
        val tempFile = File(tempDir, "adenix_dl_${notifId}.part")

        val task = DownloadTask(
            id = notifId,
            url = url,
            filename = finalFilename,
            mimeType = finalMime,
            totalBytes = totalBytes,
            userAgent = AntiBlockEngine.defaultUserAgent,
            referer = referer,
            tempFile = tempFile
        )
        activeTasks[notifId] = task

        mainHandler.post {
            Toast.makeText(appCtx, "Mulai mengunduh: $finalFilename", Toast.LENGTH_SHORT).show()
        }

        Thread {
            executeDownload(appCtx, task, initialInputStream = body.byteStream(), initialResponse = response)
        }.start()
    }

    /**
     * Download separate video and audio streams and mux them into a single standard MP4 or WebM file.
     */
    fun downloadMuxedVideo(
        context: Context,
        videoUrl: String,
        audioUrl: String,
        filename: String,
        resolution: String,
        extension: String = "mp4",
        referer: String? = null,
        expectedTotalBytes: Long = 0L,
        fallbackDirectUrl: String? = null,
        userAgent: String? = null
    ) {
        val appCtx = context.applicationContext
        val absVideoUrl = resolveAbsoluteDownloadUrl(videoUrl, referer)
        val absAudioUrl = resolveAbsoluteDownloadUrl(audioUrl, referer)
        if (!absVideoUrl.startsWith("http") || !absAudioUrl.startsWith("http")) {
            mainHandler.post {
                Toast.makeText(appCtx, "Unduhan gagal: tautan stream tidak valid", Toast.LENGTH_LONG).show()
            }
            return
        }
        ensureChannel(appCtx)

        android.util.Log.d("DownloadManagerHelper", "downloadMuxedVideo requested: res=$resolution, ext=$extension")

        val notifId = (System.currentTimeMillis() % 100000).toInt() + 1000
        val isWebM = extension.equals("webm", ignoreCase = true)
        val finalFilename = if (filename.endsWith(".$extension", ignoreCase = true)) {
            filename
        } else {
            "${filename.substringBeforeLast(".")}.$extension"
        }

        val tempDir = appCtx.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS) ?: appCtx.cacheDir
        val tempVideo = File(tempDir, "adenix_vid_${notifId}.${if (isWebM) "webm" else "mp4"}")
        val tempAudio = File(tempDir, "adenix_aud_${notifId}.${if (isWebM) "opus" else "m4a"}")
        val tempMuxed = File(tempDir, "adenix_mux_${notifId}.$extension")

        val task = DownloadTask(
            id = notifId,
            url = absVideoUrl,
            filename = finalFilename,
            mimeType = if (isWebM) "video/webm" else "video/mp4",
            totalBytes = if (expectedTotalBytes > 0L) expectedTotalBytes else -1L,
            statusText = "Mengunduh video ($resolution)",
            userAgent = userAgent ?: AntiBlockEngine.defaultUserAgent,
            referer = referer,
            tempFile = tempMuxed
        )
        activeTasks[notifId] = task

        mainHandler.post {
            Toast.makeText(appCtx, "Mulai mengunduh: $finalFilename (Video + Audio)", Toast.LENGTH_SHORT).show()
        }

        Thread {
            val notifManager = appCtx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            try {
                // 1. Download Video stream
                android.util.Log.d("DownloadManagerHelper", "Downloading video stream to ${tempVideo.name}")
                showMuxProgressNotification(appCtx, notifManager, task, "Mengunduh video ($resolution)", 0, task.totalBytes)
                var lastError: String? = null
                val vidOk = downloadStreamToFile(
                    appCtx, notifManager, task, absVideoUrl, tempVideo,
                    "Mengunduh video ($resolution)", 0L, expectedTotalBytes
                ) { err -> lastError = err }
                android.util.Log.d("DownloadManagerHelper", "Video stream downloaded: ok=$vidOk, len=${tempVideo.length()}")

                var audOk = false
                if (vidOk && !task.isCancelled) {
                    val videoDoneBytes = tempVideo.length()
                    // 2. Download Audio stream
                    android.util.Log.d("DownloadManagerHelper", "Downloading audio stream to ${tempAudio.name}")
                    showMuxProgressNotification(appCtx, notifManager, task, "Mengunduh audio", videoDoneBytes, task.totalBytes)
                    audOk = downloadStreamToFile(
                        appCtx, notifManager, task, absAudioUrl, tempAudio,
                        "Mengunduh audio", videoDoneBytes, expectedTotalBytes
                    ) { err -> lastError = err }
                    android.util.Log.d("DownloadManagerHelper", "Audio stream downloaded: ok=$audOk, len=${tempAudio.length()}")
                }

                if (task.isCancelled) {
                    tempVideo.delete()
                    tempAudio.delete()
                    tempMuxed.delete()
                    notifManager.cancel(task.id)
                    activeTasks.remove(task.id)
                    return@Thread
                }

                if (!vidOk || !audOk) {
                    tempVideo.delete()
                    tempAudio.delete()

                    // Automatic fallback to pre-muxed 360p MP4 stream if adaptive stream hit 403/failed
                    if (!fallbackDirectUrl.isNullOrBlank()) {
                        android.util.Log.w("DownloadManagerHelper", "Adaptive failed ($lastError), falling back to direct MP4 stream")
                        mainHandler.post {
                            Toast.makeText(appCtx, "Resolusi HD butuh sesi pemutaran aktif, beralih ke MP4 360p...", Toast.LENGTH_SHORT).show()
                        }
                        task.downloadedBytes = 0L
                        task.totalBytes = -1L
                        task.progressPercent = 0
                        task.statusText = "Mengunduh MP4 (360p)"
                        var fbErr: String? = null
                        val fbOk = downloadStreamToFile(
                            appCtx, notifManager, task, fallbackDirectUrl, tempMuxed,
                            "Mengunduh MP4 (360p)", 0L, 0L
                        ) { err -> fbErr = err }
                        if (fbOk && !task.isCancelled && tempMuxed.exists() && tempMuxed.length() > 0L) {
                            publishCompletedDownload(appCtx, notifManager, task, tempMuxed)
                            activeTasks.remove(task.id)
                            return@Thread
                        }
                        lastError = fbErr ?: lastError
                    }

                    tempMuxed.delete()
                    showFailedNotification(appCtx, notifManager, task, lastError ?: "Gagal mengunduh stream YouTube")
                    activeTasks.remove(task.id)
                    return@Thread
                }

                // 3. Mux Video and Audio together
                android.util.Log.d("DownloadManagerHelper", "Starting MediaMuxer...")
                task.progressPercent = 98
                task.statusText = "Menggabungkan video & audio..."
                showMuxingStatusNotification(appCtx, notifManager, task, "Menggabungkan video & audio...")
                val muxOk = MediaMuxerHelper.mux(tempVideo, tempAudio, tempMuxed)
                android.util.Log.d("DownloadManagerHelper", "MediaMuxer result: ok=$muxOk, muxedLen=${tempMuxed.length()}")

                tempAudio.delete()

                val completedFile = if (muxOk && tempMuxed.exists() && tempMuxed.length() > 0L) {
                    tempVideo.delete()
                    tempMuxed
                } else {
                    tempMuxed.delete()
                    tempVideo
                }

                task.progressPercent = 100
                publishCompletedDownload(appCtx, notifManager, task, completedFile)
                activeTasks.remove(task.id)
        } catch (e: Exception) {
            android.util.Log.e("DownloadManagerHelper", "downloadMuxedVideo error: ${e.message}", e)
            tempVideo.delete()
            tempAudio.delete()
            tempMuxed.delete()
            showFailedNotification(appCtx, notifManager, task, e.message ?: "Gagal memproses video")
            activeTasks.remove(task.id)
        }
    }.start()
}

    /**
     * Download an HLS (.m3u8) playlist by resolving master variants, decrypting optional AES-128 segments,
     * concatenating chunks with live percentage tracking, and remuxing cleanly to standard MP4.
     */
    fun downloadHlsVideo(
        context: Context,
        playlistUrl: String,
        filename: String,
        userAgent: String? = null,
        referer: String? = null
    ) {
        val appCtx = context.applicationContext
        val absPlaylistUrl = resolveAbsoluteDownloadUrl(playlistUrl, referer)
        if (!absPlaylistUrl.startsWith("http")) {
            mainHandler.post {
                Toast.makeText(appCtx, "Unduhan gagal: tautan HLS tidak valid", Toast.LENGTH_LONG).show()
            }
            return
        }
        ensureChannel(appCtx)

        val notifId = (System.currentTimeMillis() % 100000).toInt() + 1000
        val cleanFn = sanitizeFilename(filename).let {
            if (it.endsWith(".mp4", ignoreCase = true)) it else "${it.substringBeforeLast(".")}.mp4"
        }
        val tempDir = appCtx.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS) ?: appCtx.cacheDir
        val rawSegmentsFile = File(tempDir, "adenix_hls_${notifId}.ts")
        val remuxedFile = File(tempDir, "adenix_hls_${notifId}.mp4")

        val task = DownloadTask(
            id = notifId,
            url = absPlaylistUrl,
            filename = cleanFn,
            mimeType = "video/mp4",
            totalBytes = -1L,
            statusText = "Memeriksa daftar putar HLS...",
            userAgent = userAgent ?: AntiBlockEngine.defaultUserAgent,
            referer = referer,
            tempFile = remuxedFile
        )
        activeTasks[notifId] = task

        mainHandler.post {
            Toast.makeText(appCtx, "Mulai mengunduh HLS: $cleanFn", Toast.LENGTH_SHORT).show()
        }

        Thread {
            val nm = appCtx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            val client = AntiBlockEngine.getClient().newBuilder()
                .connectTimeout(20, java.util.concurrent.TimeUnit.SECONDS)
                .readTimeout(60, java.util.concurrent.TimeUnit.SECONDS)
                .build()
            val ua = task.userAgent ?: AntiBlockEngine.defaultUserAgent

            fun buildReq(u: String): Request {
                val rb = Request.Builder().url(u).header("Accept", "*/*")
                if (!ua.isNullOrEmpty()) rb.header("User-Agent", ua)
                if (!task.referer.isNullOrBlank()) {
                    rb.header("Referer", task.referer!!)
                    try {
                        val rUri = Uri.parse(task.referer!!)
                        rb.header("Origin", "${rUri.scheme}://${rUri.host}")
                    } catch (_: Exception) {}
                }
                val c = try { CookieManager.getInstance().getCookie(u) } catch (_: Exception) { null }
                if (!c.isNullOrBlank()) rb.header("Cookie", c)
                return rb.build()
            }

            try {
                var targetPlaylist = absPlaylistUrl
                var playlistText = client.newCall(buildReq(targetPlaylist)).execute().use { r ->
                    if (!r.isSuccessful) throw java.io.IOException("Server merespon HTTP ${r.code}")
                    r.body?.string() ?: throw java.io.IOException("Playlist HLS kosong")
                }

                // If Master playlist, pick highest bandwidth stream
                if (playlistText.contains("#EXT-X-STREAM-INF")) {
                    var bestBw = -1L
                    var bestSubUrl: String? = null
                    val lines = playlistText.lines()
                    val baseUri = URI(targetPlaylist)
                    var i = 0
                    while (i < lines.size) {
                        val ln = lines[i].trim()
                        if (ln.startsWith("#EXT-X-STREAM-INF:")) {
                            val bw = Regex("""BANDWIDTH=\s*(\d+)""", RegexOption.IGNORE_CASE).find(ln)
                                ?.groupValues?.get(1)?.toLongOrNull() ?: 0L
                            var j = i + 1
                            while (j < lines.size) {
                                val next = lines[j].trim()
                                if (next.isNotEmpty() && !next.startsWith("#")) {
                                    if (bw > bestBw) {
                                        bestBw = bw
                                        bestSubUrl = try { baseUri.resolve(next).toString() } catch (_: Exception) { next }
                                    }
                                    break
                                }
                                j++
                            }
                            i = j
                        }
                        i++
                    }
                    if (!bestSubUrl.isNullOrBlank()) {
                        targetPlaylist = bestSubUrl
                        playlistText = client.newCall(buildReq(targetPlaylist)).execute().use { r ->
                            if (!r.isSuccessful) throw java.io.IOException("Server sub-playlist HTTP ${r.code}")
                            r.body?.string() ?: throw java.io.IOException("Sub-playlist HLS kosong")
                        }
                    }
                }

                val mediaUri = URI(targetPlaylist)
                var aesKey: ByteArray? = null
                var aesIv: ByteArray? = null
                var mediaSeq = 0L
                val segmentUrls = mutableListOf<Pair<String, Int>>() // (url, sequenceIndex)
                var initMapUrl: String? = null

                for (rawLine in playlistText.lines()) {
                    val line = rawLine.trim()
                    if (line.isEmpty()) continue
                    if (line.startsWith("#EXT-X-MEDIA-SEQUENCE:")) {
                        mediaSeq = line.substringAfter(":").trim().toLongOrNull() ?: 0L
                    } else if (line.startsWith("#EXT-X-MAP:")) {
                        val mUri = Regex("""URI="([^"]+)"""").find(line)?.groupValues?.get(1)
                        if (!mUri.isNullOrBlank()) {
                            initMapUrl = try { mediaUri.resolve(mUri).toString() } catch (_: Exception) { mUri }
                        }
                    } else if (line.startsWith("#EXT-X-KEY:")) {
                        if (line.contains("METHOD=AES-128", ignoreCase = true)) {
                            val kUri = Regex("""URI="([^"]+)"""").find(line)?.groupValues?.get(1)
                            if (!kUri.isNullOrBlank()) {
                                val fullKeyUrl = try { mediaUri.resolve(kUri).toString() } catch (_: Exception) { kUri }
                                aesKey = client.newCall(buildReq(fullKeyUrl)).execute().use { r ->
                                    if (r.isSuccessful) r.body?.bytes() else null
                                }
                            }
                            val ivHex = Regex("""IV=0x([0-9a-fA-F]+)""").find(line)?.groupValues?.get(1)
                            if (!ivHex.isNullOrBlank()) {
                                val padded = ivHex.padStart(32, '0').takeLast(32)
                                aesIv = ByteArray(16) { idx ->
                                    padded.substring(idx * 2, idx * 2 + 2).toInt(16).toByte()
                                }
                            }
                        } else if (line.contains("METHOD=NONE", ignoreCase = true)) {
                            aesKey = null
                            aesIv = null
                        }
                    } else if (!line.startsWith("#")) {
                        val absSeg = try { mediaUri.resolve(line).toString() } catch (_: Exception) { line }
                        if (absSeg.startsWith("http")) {
                            segmentUrls.add(Pair(absSeg, segmentUrls.size))
                        }
                    }
                }

                if (segmentUrls.isEmpty()) {
                    throw java.io.IOException("Tidak ditemukan segmen video dalam playlist HLS")
                }

                val totalSegs = segmentUrls.size
                FileOutputStream(rawSegmentsFile, false).use { out ->
                    if (!initMapUrl.isNullOrBlank()) {
                        client.newCall(buildReq(initMapUrl)).execute().use { r ->
                            if (r.isSuccessful) r.body?.bytes()?.let { b ->
                                out.write(b)
                                task.downloadedBytes += b.size
                            }
                        }
                    }

                    var lastNotifTime = 0L
                    for ((segUrl, idx) in segmentUrls) {
                        if (task.isCancelled) {
                            rawSegmentsFile.delete()
                            remuxedFile.delete()
                            nm.cancel(task.id)
                            activeTasks.remove(task.id)
                            return@Thread
                        }

                        var segBytes: ByteArray? = null
                        for (tryIdx in 0 until 3) {
                            try {
                                val call = client.newCall(buildReq(segUrl))
                                task.currentCall = call
                                segBytes = call.execute().use { r ->
                                    if (!r.isSuccessful) throw java.io.IOException("HTTP ${r.code}")
                                    r.body?.bytes()
                                }
                                if (segBytes != null) break
                            } catch (_: Exception) {
                                if (tryIdx < 2 && !task.isCancelled) Thread.sleep(500L * (tryIdx + 1))
                            }
                        }

                        if (segBytes == null) {
                            throw java.io.IOException("Gagal mengunduh segmen HLS #${idx + 1}/$totalSegs")
                        }

                        val finalSeg = if (aesKey != null) {
                            val iv = aesIv ?: ByteArray(16).also { arr ->
                                val seq = mediaSeq + idx
                                for (k in 0..7) arr[15 - k] = ((seq ushr (k * 8)) and 0xFF).toByte()
                            }
                            val cipher = Cipher.getInstance("AES/CBC/PKCS5Padding")
                            cipher.init(Cipher.DECRYPT_MODE, SecretKeySpec(aesKey, "AES"), IvParameterSpec(iv))
                            cipher.doFinal(segBytes)
                        } else {
                            segBytes
                        }

                        out.write(finalSeg)
                        task.downloadedBytes += finalSeg.size
                        val pct = (((idx + 1) * 95) / totalSegs).coerceIn(1, 95)
                        task.progressPercent = pct
                        task.statusText = "Mengunduh video ($pct%)"

                        val now = System.currentTimeMillis()
                        if (now - lastNotifTime > 450 || idx == totalSegs - 1) {
                            lastNotifTime = now
                            val estTotal = if (idx >= 2) (task.downloadedBytes * totalSegs) / (idx + 1) else -1L
                            showMuxProgressNotification(appCtx, nm, task, "Mengunduh (${idx + 1}/$totalSegs)", task.downloadedBytes, estTotal)
                        }
                    }
                    out.flush()
                }

                if (task.isCancelled) {
                    rawSegmentsFile.delete()
                    remuxedFile.delete()
                    nm.cancel(task.id)
                    activeTasks.remove(task.id)
                    return@Thread
                }

                task.progressPercent = 98
                task.statusText = "Mengonversi ke MP4..."
                showMuxingStatusNotification(appCtx, nm, task, "Mengonversi ke MP4...")
                val remuxed = MediaMuxerHelper.remuxToMp4(rawSegmentsFile, remuxedFile)
                val finalFile = if (remuxed && remuxedFile.exists() && remuxedFile.length() > 0L) {
                    rawSegmentsFile.delete()
                    remuxedFile
                } else {
                    remuxedFile.delete()
                    rawSegmentsFile
                }

                task.progressPercent = 100
                publishCompletedDownload(appCtx, nm, task, finalFile)
                activeTasks.remove(task.id)
            } catch (e: Exception) {
                rawSegmentsFile.delete()
                remuxedFile.delete()
                showFailedNotification(appCtx, nm, task, e.message ?: "Gagal mengunduh stream HLS")
                activeTasks.remove(task.id)
            }
        }.start()
    }

    private fun downloadStreamToFile(
        context: Context,
        notifManager: NotificationManager,
        task: DownloadTask,
        url: String,
        targetFile: File,
        labelPrefix: String,
        baseDownloadedOffset: Long = 0L,
        expectedOverallBytes: Long = 0L,
        onError: ((String) -> Unit)? = null
    ): Boolean {
        val maxRetries = 5
        var attempt = 0
        var totalBytes = -1L
        var useChunkedRange = false
        val chunkSize = 1024L * 1024L // 1 MB bounded chunks for servers rejecting open-ended requests
        val buffer = ByteArray(128 * 1024)

        while (attempt < maxRetries && !task.isCancelled) {
            val downloaded = if (targetFile.exists()) targetFile.length() else 0L
            if (totalBytes > 0 && downloaded >= totalBytes) {
                return true
            }

            val client = AntiBlockEngine.getClient().newBuilder()
                .connectTimeout(20, java.util.concurrent.TimeUnit.SECONDS)
                .readTimeout(60, java.util.concurrent.TimeUnit.SECONDS)
                .build()

            val reqBuilder = Request.Builder().url(url)
            val ua = task.userAgent ?: AntiBlockEngine.defaultUserAgent
            if (!ua.isNullOrEmpty()) reqBuilder.header("User-Agent", ua)
            if (!task.referer.isNullOrBlank()) {
                reqBuilder.header("Referer", task.referer!!)
                try {
                    val refUri = Uri.parse(task.referer!!)
                    if (!refUri.scheme.isNullOrBlank() && !refUri.host.isNullOrBlank()) {
                        reqBuilder.header("Origin", "${refUri.scheme}://${refUri.host}")
                    }
                } catch (_: Exception) {}
            } else if (url.contains("googlevideo.com")) {
                reqBuilder.header("Referer", "https://m.youtube.com/")
                reqBuilder.header("Origin", "https://m.youtube.com")
            }
            reqBuilder.header("Accept", "*/*")
            reqBuilder.header("Accept-Encoding", "identity")

            if (useChunkedRange) {
                val endByte = if (totalBytes > 0) {
                    minOf(downloaded + chunkSize - 1L, totalBytes - 1L)
                } else {
                    downloaded + chunkSize - 1L
                }
                reqBuilder.header("Range", "bytes=$downloaded-$endByte")
            } else if (downloaded > 0L) {
                reqBuilder.header("Range", "bytes=$downloaded-")
            }

            var call: Call? = null
            var resp: Response? = null
            try {
                call = client.newCall(reqBuilder.build())
                task.currentCall = call
                resp = call.execute()

                android.util.Log.d("DownloadManagerHelper", "downloadStreamToFile HTTP code: ${resp.code} for $url (downloaded=$downloaded, chunked=$useChunkedRange)")

                if (resp.code == 403 && !useChunkedRange && url.contains("googlevideo.com")) {
                    // Retry bounded chunk Range mode on googlevideo.com if non-range request returned 403
                    useChunkedRange = true
                    resp.close()
                    continue
                }

                if (resp.code == 206 || (resp.isSuccessful && downloaded == 0L)) {
                    val appendMode = (resp.code == 206 && downloaded > 0L)
                    val body = resp.body ?: throw java.io.IOException("Konten stream kosong")
                    val bodyLen = body.contentLength()
                    val contentRange = resp.header("Content-Range")
                    if (!contentRange.isNullOrBlank() && contentRange.contains("/")) {
                        val totalPart = contentRange.substringAfterLast("/").trim().toLongOrNull()
                        if (totalPart != null && totalPart > 0L) {
                            totalBytes = totalPart
                        }
                    }
                    if (totalBytes <= 0 && !useChunkedRange) {
                        totalBytes = if (bodyLen > 0) downloaded + bodyLen else -1L
                    }

                    val overallTotal = when {
                        expectedOverallBytes > 0L -> maxOf(expectedOverallBytes, baseDownloadedOffset + maxOf(totalBytes, 0L))
                        totalBytes > 0L -> baseDownloadedOffset + totalBytes
                        else -> -1L
                    }
                    task.totalBytes = overallTotal
                    task.statusText = labelPrefix

                    FileOutputStream(targetFile, appendMode).use { outStream ->
                        body.byteStream().use { inStream ->
                            var lastNotifTime = 0L
                            var currentDownloaded = downloaded
                            var read: Int
                            while (inStream.read(buffer).also { read = it } != -1) {
                                if (task.isCancelled) {
                                    outStream.flush()
                                    targetFile.delete()
                                    return false
                                }
                                outStream.write(buffer, 0, read)
                                currentDownloaded += read

                                val overallDownloaded = baseDownloadedOffset + currentDownloaded
                                task.downloadedBytes = overallDownloaded
                                if (overallTotal > 0L) {
                                    task.progressPercent = ((overallDownloaded * 100) / overallTotal).toInt().coerceIn(0, 99)
                                }

                                val now = System.currentTimeMillis()
                                if (now - lastNotifTime > 450) {
                                    lastNotifTime = now
                                    showMuxProgressNotification(context, notifManager, task, labelPrefix, overallDownloaded, overallTotal)
                                }
                            }
                            outStream.flush()
                        }
                    }

                    if (targetFile.exists() && (totalBytes <= 0 || targetFile.length() >= totalBytes)) {
                        return true
                    }
                    // In chunked mode, loop cleanly to fetch the next chunk without counting as an error retry
                    if (useChunkedRange && totalBytes > 0 && targetFile.length() < totalBytes) {
                        attempt = 0
                        continue
                    }
                } else if (resp.code == 416) {
                    if (targetFile.exists() && targetFile.length() > 0L) return true
                    throw java.io.IOException("Server merespon HTTP 416")
                } else {
                    throw java.io.IOException("Server merespon HTTP ${resp.code}")
                }
            } catch (e: Exception) {
                attempt++
                onError?.invoke(e.message ?: "Kesalahan jaringan")
                android.util.Log.w("DownloadManagerHelper", "Retry $attempt/$maxRetries for ${targetFile.name} due to: ${e.message}")
                if (task.isCancelled) {
                    targetFile.delete()
                    return false
                }
                if (attempt >= maxRetries) {
                    android.util.Log.e("DownloadManagerHelper", "Max retries reached for ${targetFile.name}", e)
                    return false
                }
                try { Thread.sleep(1000L * attempt) } catch (_: Exception) {}
            } finally {
                try { resp?.close() } catch (_: Exception) {}
            }
        }
        return totalBytes > 0 && targetFile.exists() && targetFile.length() >= totalBytes
    }

    private fun showMuxProgressNotification(
        context: Context,
        notifManager: NotificationManager,
        task: DownloadTask,
        stageText: String,
        downloaded: Long,
        total: Long
    ) {
        task.statusText = stageText
        task.downloadedBytes = downloaded
        if (total > 0) {
            task.totalBytes = total
            task.progressPercent = ((downloaded * 100) / total).toInt().coerceIn(0, 99)
        } else {
            task.progressPercent = -1
        }

        val cancelIntent = Intent(context, DownloadActionReceiver::class.java).apply {
            action = ACTION_DOWNLOAD_CANCEL
            putExtra("EXTRA_DOWNLOAD_ID", task.id)
        }
        val cancelPending = PendingIntent.getBroadcast(
            context,
            task.id * 10 + 2,
            cancelIntent,
            getPendingIntentFlags()
        )

        val builder = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle(task.filename)
            .setOngoing(true)
            .setAutoCancel(false)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .addAction(R.drawable.ic_close, "Batal", cancelPending)

        if (total > 0) {
            val progress = ((downloaded * 100) / total).toInt().coerceIn(0, 100)
            builder.setProgress(100, progress, false)
            builder.setContentText("$stageText • $progress% (${formatBytes(downloaded)} / ${formatBytes(total)})")
        } else {
            builder.setProgress(0, 0, true)
            builder.setContentText("$stageText • ${formatBytes(downloaded)}")
        }

        try {
            notifManager.notify(task.id, builder.build())
        } catch (_: Exception) {}
    }

    private fun showMuxingStatusNotification(
        context: Context,
        notifManager: NotificationManager,
        task: DownloadTask,
        statusText: String
    ) {
        task.statusText = statusText
        task.progressPercent = 98
        val builder = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle(task.filename)
            .setContentText(statusText)
            .setOngoing(true)
            .setAutoCancel(false)
            .setProgress(0, 0, true)
            .setPriority(NotificationCompat.PRIORITY_LOW)

        try {
            notifManager.notify(task.id, builder.build())
        } catch (_: Exception) {}
    }

    fun pauseDownload(context: Context, downloadId: Int) {
        val task = activeTasks[downloadId] ?: return
        task.isPaused = true
        try {
            task.currentCall?.cancel()
        } catch (_: Exception) {}
        updatePausedNotification(context.applicationContext, task)
        mainHandler.post {
            Toast.makeText(context.applicationContext, "Unduhan dijeda: ${task.filename}", Toast.LENGTH_SHORT).show()
        }
    }

    fun resumeDownload(context: Context, downloadId: Int) {
        val task = activeTasks[downloadId] ?: return
        task.isPaused = false
        task.isCancelled = false
        mainHandler.post {
            Toast.makeText(context.applicationContext, "Melanjutkan unduhan: ${task.filename}", Toast.LENGTH_SHORT).show()
        }
        Thread {
            executeDownload(context.applicationContext, task, initialInputStream = null, initialResponse = null)
        }.start()
    }

    fun cancelDownload(context: Context, downloadId: Int) {
        val appCtx = context.applicationContext
        val task = activeTasks.remove(downloadId)
        if (task != null) {
            task.isCancelled = true
            try {
                task.currentCall?.cancel()
            } catch (_: Exception) {}
            try {
                task.tempFile?.delete()
            } catch (_: Exception) {}
        }
        val nm = appCtx.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
        nm?.cancel(downloadId)
        mainHandler.post {
            Toast.makeText(appCtx, "Unduhan dibatalkan", Toast.LENGTH_SHORT).show()
        }
    }

    private fun executeDownload(
        context: Context,
        task: DownloadTask,
        initialInputStream: InputStream?,
        initialResponse: Response?
    ) {
        val notifManager = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        val tempFile = task.tempFile ?: File(context.cacheDir, "dl_${task.id}.part")
        task.tempFile = tempFile

        var inStream: InputStream? = initialInputStream
        var responseToClose: Response? = initialResponse
        var appendMode = false
        val maxRetries = 5
        var attempt = 0

        while (attempt < maxRetries && !task.isCancelled && !task.isPaused) {
            try {
                if (inStream == null) {
                    val client = AntiBlockEngine.getClient()
                    val reqBuilder = Request.Builder().url(task.url)

                    val ua = task.userAgent ?: AntiBlockEngine.defaultUserAgent
                    if (!ua.isNullOrEmpty()) reqBuilder.header("User-Agent", ua)

                    val cookieParts = LinkedHashMap<String, String>()
                    fun collectCookies(target: String?) {
                        if (target.isNullOrBlank()) return
                        val raw = try { CookieManager.getInstance().getCookie(target) } catch (_: Exception) { null } ?: return
                        for (pair in raw.split(";")) {
                            val eq = pair.indexOf('=')
                            if (eq > 0) {
                                val k = pair.substring(0, eq).trim()
                                val v = pair.substring(eq + 1).trim()
                                if (k.isNotEmpty() && !cookieParts.containsKey(k)) cookieParts[k] = v
                            }
                        }
                    }
                    collectCookies(task.url)
                    if (task.url.contains("gofile.io", ignoreCase = true)) {
                        collectCookies("https://gofile.io/")
                    }
                    if (cookieParts.isNotEmpty() && !task.url.contains("googlevideo.com")) {
                        reqBuilder.header("Cookie", cookieParts.entries.joinToString("; ") { "${it.key}=${it.value}" })
                    }

                    if (!task.referer.isNullOrEmpty() && !task.url.contains("googlevideo.com")) {
                        reqBuilder.header("Referer", task.referer!!)
                    }

                    val existingLength = if (tempFile.exists()) tempFile.length() else 0L
                    if (existingLength > 0L) {
                        task.downloadedBytes = existingLength
                        reqBuilder.header("Range", "bytes=$existingLength-")
                    } else {
                        task.downloadedBytes = 0L
                    }

                    reqBuilder.header("Accept", "*/*")
                    reqBuilder.header("Accept-Encoding", "identity")

                    val call = client.newCall(reqBuilder.build())
                    task.currentCall = call
                    val resp = call.execute()
                    responseToClose = resp

                    if (resp.code == 206) {
                        appendMode = true
                        if (task.totalBytes <= 0) {
                            val bodyLen = resp.body?.contentLength() ?: -1L
                            if (bodyLen > 0) task.totalBytes = existingLength + bodyLen
                        }
                    } else if (resp.isSuccessful) {
                        appendMode = false
                        task.downloadedBytes = 0L
                        val bodyLen = resp.body?.contentLength() ?: -1L
                        if (bodyLen > 0) task.totalBytes = bodyLen
                    } else if (resp.code == 416) {
                        // Fully downloaded
                        break
                    } else {
                        throw IllegalStateException("Server merespon HTTP ${resp.code}")
                    }

                    inStream = resp.body?.byteStream()
                        ?: throw IllegalStateException("Konten respon kosong")
                } else {
                    appendMode = false
                    task.downloadedBytes = 0L
                }

                // Show downloading notification with Pause & Cancel action buttons
                task.statusText = "Mengunduh"
                showDownloadingNotification(context, notifManager, task)

                val buffer = ByteArray(64 * 1024)
                FileOutputStream(tempFile, appendMode).use { outStream ->
                    inStream.use { input ->
                        var lastNotifTime = 0L
                        var read: Int
                        while (input.read(buffer).also { read = it } != -1) {
                            if (task.isCancelled) {
                                outStream.flush()
                                tempFile.delete()
                                notifManager.cancel(task.id)
                                activeTasks.remove(task.id)
                                return
                            }

                            if (task.isPaused) {
                                outStream.flush()
                                updatePausedNotification(context, task)
                                return
                            }

                            outStream.write(buffer, 0, read)
                            task.downloadedBytes += read
                            if (task.totalBytes > 0) {
                                task.progressPercent = ((task.downloadedBytes * 100) / task.totalBytes).toInt().coerceIn(0, 99)
                            } else {
                                task.progressPercent = -1
                            }

                            val now = System.currentTimeMillis()
                            if (now - lastNotifTime > 450) {
                                lastNotifTime = now
                                showDownloadingNotification(context, notifManager, task)
                            }
                        }
                        outStream.flush()
                    }
                }

                if (task.isCancelled) {
                    tempFile.delete()
                    notifManager.cancel(task.id)
                    activeTasks.remove(task.id)
                    return
                }

                if (task.isPaused) {
                    updatePausedNotification(context, task)
                    return
                }

                // Download completed successfully
                publishCompletedDownload(context, notifManager, task, tempFile)
                activeTasks.remove(task.id)
                return

            } catch (e: Exception) {
                attempt++
                android.util.Log.w("DownloadManagerHelper", "Download stream interrupted ($attempt/$maxRetries): ${e.message}")
                if (task.isCancelled) {
                    tempFile.delete()
                    notifManager.cancel(task.id)
                    activeTasks.remove(task.id)
                    return
                }
                if (task.isPaused) {
                    updatePausedNotification(context, task)
                    return
                }
                if (attempt >= maxRetries) {
                    showFailedNotification(context, notifManager, task, e.message ?: "Kesalahan jaringan")
                    activeTasks.remove(task.id)
                    return
                }
                // Prepare for next attempt: reconnect with Range header to resume from current tempFile size
                inStream = null
                try { responseToClose?.close() } catch (_: Exception) {}
                responseToClose = null
                appendMode = true
                try { Thread.sleep(1000L * attempt) } catch (_: Exception) {}
            } finally {
                try { responseToClose?.close() } catch (_: Exception) {}
                responseToClose = null
            }
        }
    }

    private fun showDownloadingNotification(context: Context, notifManager: NotificationManager, task: DownloadTask) {
        val pauseIntent = Intent(context, DownloadActionReceiver::class.java).apply {
            action = ACTION_DOWNLOAD_PAUSE
            putExtra("EXTRA_DOWNLOAD_ID", task.id)
        }
        val pausePending = PendingIntent.getBroadcast(
            context,
            task.id * 10 + 1,
            pauseIntent,
            getPendingIntentFlags()
        )

        val cancelIntent = Intent(context, DownloadActionReceiver::class.java).apply {
            action = ACTION_DOWNLOAD_CANCEL
            putExtra("EXTRA_DOWNLOAD_ID", task.id)
        }
        val cancelPending = PendingIntent.getBroadcast(
            context,
            task.id * 10 + 2,
            cancelIntent,
            getPendingIntentFlags()
        )

        val appIntent = Intent(context, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
        }
        val appPending = PendingIntent.getActivity(
            context,
            task.id,
            appIntent,
            getPendingIntentFlags()
        )

        val builder = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle(task.filename)
            .setOngoing(true)
            .setAutoCancel(false)
            .setContentIntent(appPending)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .addAction(R.drawable.ic_pause, "Jeda", pausePending)
            .addAction(R.drawable.ic_close, "Batal", cancelPending)

        if (task.totalBytes > 0) {
            val progress = ((task.downloadedBytes * 100) / task.totalBytes).toInt().coerceIn(0, 100)
            task.progressPercent = progress
            builder.setProgress(100, progress, false)
            builder.setContentText("$progress% (${formatBytes(task.downloadedBytes)} / ${formatBytes(task.totalBytes)})")
        } else {
            task.progressPercent = -1
            builder.setProgress(0, 0, true)
            builder.setContentText(formatBytes(task.downloadedBytes))
        }

        try {
            notifManager.notify(task.id, builder.build())
        } catch (_: Exception) {}
    }

    private fun updatePausedNotification(context: Context, task: DownloadTask) {
        val notifManager = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager

        val resumeIntent = Intent(context, DownloadActionReceiver::class.java).apply {
            action = ACTION_DOWNLOAD_RESUME
            putExtra("EXTRA_DOWNLOAD_ID", task.id)
        }
        val resumePending = PendingIntent.getBroadcast(
            context,
            task.id * 10 + 1,
            resumeIntent,
            getPendingIntentFlags()
        )

        val cancelIntent = Intent(context, DownloadActionReceiver::class.java).apply {
            action = ACTION_DOWNLOAD_CANCEL
            putExtra("EXTRA_DOWNLOAD_ID", task.id)
        }
        val cancelPending = PendingIntent.getBroadcast(
            context,
            task.id * 10 + 2,
            cancelIntent,
            getPendingIntentFlags()
        )

        val builder = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle(task.filename)
            .setOngoing(false)
            .setAutoCancel(false)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .addAction(R.drawable.ic_play, "Lanjutkan", resumePending)
            .addAction(R.drawable.ic_close, "Batal", cancelPending)

        task.statusText = "Dijeda"
        if (task.totalBytes > 0) {
            val progress = ((task.downloadedBytes * 100) / task.totalBytes).toInt().coerceIn(0, 100)
            task.progressPercent = progress
            builder.setProgress(100, progress, false)
            builder.setContentText("Dijeda • $progress% (${formatBytes(task.downloadedBytes)} / ${formatBytes(task.totalBytes)})")
        } else {
            builder.setProgress(0, 0, false)
            builder.setContentText("Dijeda • ${formatBytes(task.downloadedBytes)}")
        }

        try {
            notifManager.notify(task.id, builder.build())
        } catch (_: Exception) {}
    }

    private fun publishCompletedDownload(
        context: Context,
        notifManager: NotificationManager,
        task: DownloadTask,
        tempFile: File
    ) {
        val totalBytes = tempFile.length()
        var finalUri: Uri? = null
        var finalFilePath = ""

        val prefs = ProfileManager.getProfilePrefs(context)
        val customTreeUriStr = prefs.getString("pref_custom_download_tree_uri", null)

        // 1. Try Custom Folder chosen by User (SAF DocumentFile)
        if (!customTreeUriStr.isNullOrEmpty()) {
            try {
                val treeUri = Uri.parse(customTreeUriStr)
                val targetDir = DocumentFile.fromTreeUri(context, treeUri)
                if (targetDir != null && targetDir.canWrite()) {
                    val destDoc = targetDir.createFile(task.mimeType, task.filename)
                    if (destDoc != null) {
                        context.contentResolver.openOutputStream(destDoc.uri)?.use { out ->
                            FileInputStream(tempFile).use { input ->
                                input.copyTo(out)
                            }
                            out.flush()
                        }
                        finalUri = destDoc.uri
                        finalFilePath = destDoc.uri.toString()
                        tempFile.delete()
                    }
                }
            } catch (e: Exception) {
                android.util.Log.w("DownloadManagerHelper", "Custom download folder write failed: ${e.message}")
            }
        }

        // 2. Try MediaStore on Android 10+ (API 29+)
        if (finalUri == null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            try {
                val resolver = context.contentResolver
                val contentValues = ContentValues().apply {
                    put(MediaStore.MediaColumns.DISPLAY_NAME, task.filename)
                    put(MediaStore.MediaColumns.MIME_TYPE, task.mimeType)
                    put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS)
                    put(MediaStore.MediaColumns.IS_PENDING, 1)
                }

                val uri = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, contentValues)
                if (uri != null) {
                    resolver.openOutputStream(uri)?.use { out ->
                        FileInputStream(tempFile).use { input ->
                            input.copyTo(out)
                        }
                        out.flush()
                    }
                    contentValues.clear()
                    contentValues.put(MediaStore.MediaColumns.IS_PENDING, 0)
                    resolver.update(uri, contentValues, null, null)
                    finalUri = uri
                    finalFilePath = uri.toString()
                    tempFile.delete()
                }
            } catch (e: Exception) {
                android.util.Log.w("DownloadManagerHelper", "MediaStore insert error: ${e.message}")
            }
        }

        // 3. Try Public Downloads directory (Android 5-9 with storage permission)
        if (finalUri == null) {
            val hasPerm = Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q ||
                    ContextCompat.checkSelfPermission(context, Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
            if (hasPerm) {
                try {
                    val dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS)
                    if (!dir.exists()) dir.mkdirs()
                    val targetFile = File(dir, task.filename)
                    tempFile.copyTo(targetFile, overwrite = true)
                    tempFile.delete()

                    MediaScannerConnection.scanFile(context, arrayOf(targetFile.absolutePath), arrayOf(task.mimeType), null)
                    finalUri = try {
                        FileProvider.getUriForFile(context, "${context.packageName}.fileprovider", targetFile)
                    } catch (_: Exception) {
                        Uri.fromFile(targetFile)
                    }
                    finalFilePath = targetFile.absolutePath
                } catch (e: Exception) {
                    android.util.Log.w("DownloadManagerHelper", "Public storage copy failed: ${e.message}")
                }
            }
        }

        // 4. Resilient App-Specific Downloads Fallback (Never requires WRITE_EXTERNAL_STORAGE on any Android version!)
        if (finalUri == null) {
            try {
                val appDlDir = context.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS) ?: context.filesDir
                if (!appDlDir.exists()) appDlDir.mkdirs()
                val targetFile = File(appDlDir, task.filename)
                tempFile.copyTo(targetFile, overwrite = true)
                tempFile.delete()

                finalUri = try {
                    FileProvider.getUriForFile(context, "${context.packageName}.fileprovider", targetFile)
                } catch (_: Exception) {
                    Uri.fromFile(targetFile)
                }
                finalFilePath = targetFile.absolutePath
            } catch (e: Exception) {
                android.util.Log.e("DownloadManagerHelper", "Fallback storage copy failed: ${e.message}", e)
                finalUri = try {
                    FileProvider.getUriForFile(context, "${context.packageName}.fileprovider", tempFile)
                } catch (_: Exception) {
                    Uri.fromFile(tempFile)
                }
                finalFilePath = tempFile.absolutePath
            }
        }

        try {
            DownloadHistoryManager.addDownload(
                context = context,
                filename = task.filename,
                filePath = finalFilePath,
                fileSize = totalBytes,
                mimeType = task.mimeType,
                url = task.url
            )
        } catch (e: Exception) {
            e.printStackTrace()
        }

        notifyDownloadComplete(context, notifManager, task.id, task.filename, task.mimeType, finalUri, totalBytes)
    }

    private fun notifyDownloadComplete(
        context: Context,
        notifManager: NotificationManager,
        notifId: Int,
        filename: String,
        mimeType: String,
        uri: Uri?,
        totalDownloaded: Long
    ) {
        val builder = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_download_done)
            .setContentTitle(filename)
            .setContentText("Unduhan selesai • ${formatBytes(totalDownloaded)}")
            .setProgress(0, 0, false)
            .setOngoing(false)
            .setAutoCancel(true)

        if (uri != null) {
            val openIntent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, mimeType)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            val pendingIntent = PendingIntent.getActivity(
                context,
                notifId,
                openIntent,
                getPendingIntentFlags()
            )
            builder.setContentIntent(pendingIntent)
        }

        try {
            notifManager.notify(notifId, builder.build())
        } catch (_: Exception) {}

        mainHandler.post {
            Toast.makeText(context, "Unduhan selesai: $filename", Toast.LENGTH_SHORT).show()
        }
    }

    private fun showFailedNotification(
        context: Context,
        notifManager: NotificationManager,
        task: DownloadTask,
        errorMsg: String
    ) {
        val notif = NotificationCompat.Builder(context, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_notify_error)
            .setContentTitle(task.filename)
            .setContentText("Unduhan gagal: $errorMsg")
            .setProgress(0, 0, false)
            .setOngoing(false)
            .setAutoCancel(true)
            .build()

        try {
            notifManager.notify(task.id, notif)
        } catch (_: Exception) {}

        mainHandler.post {
            Toast.makeText(context, "Gagal mengunduh ${task.filename}: $errorMsg", Toast.LENGTH_LONG).show()
        }
    }

    fun formatBytes(bytes: Long): String {
        if (bytes <= 0) return "0 B"
        val units = arrayOf("B", "KB", "MB", "GB", "TB")
        var digitGroups = (Math.log10(bytes.toDouble()) / Math.log10(1024.0)).toInt()
        if (digitGroups >= units.size) digitGroups = units.size - 1
        val df = DecimalFormat("#,##0.#")
        return "${df.format(bytes / Math.pow(1024.0, digitGroups.toDouble()))} ${units[digitGroups]}"
    }
}
