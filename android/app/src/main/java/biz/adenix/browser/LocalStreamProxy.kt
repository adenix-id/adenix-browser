package biz.adenix.browser

import android.util.Log
import android.webkit.CookieManager
import okhttp3.Request
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

/**
 * Tiny loopback HTTP proxy (127.0.0.1) for referer-protected / ISP-blocked direct media streams.
 *
 * The native player (MediaPlayer / external player apps) connects to http://127.0.0.1:<port>/s/<token>,
 * and every request (including byte-range seeks) is forwarded through AntiBlockEngine's OkHttp client
 * (DoH DNS + DPI bypass) with the correct Referer / User-Agent injected.
 * Only used for explicitly registered streams, so other playback paths are untouched.
 */
object LocalStreamProxy {

    private data class Entry(val url: String, val referer: String, val userAgent: String, val createdAt: Long = System.currentTimeMillis())

    private val entries = ConcurrentHashMap<String, Entry>()
    private val connExecutor = Executors.newFixedThreadPool(8)
    @Volatile private var serverSocket: ServerSocket? = null
    @Volatile private var port: Int = 0

    private val client by lazy {
        AntiBlockEngine.getClient().newBuilder()
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(30, TimeUnit.SECONDS)
            .callTimeout(0, TimeUnit.MILLISECONDS)
            .followRedirects(true)
            .followSslRedirects(true)
            .build()
    }

    /** Returns a loopback URL that proxies [url] with [referer], or the original [url] if the proxy cannot start. */
    fun register(url: String, referer: String, userAgent: String?): String {
        return try {
            ensureStarted()
            if (port <= 0) return url
            if (entries.size > 32) {
                val oldest = entries.entries.sortedBy { it.value.createdAt }.take(entries.size - 24)
                oldest.forEach { entries.remove(it.key) }
            }
            val existing = entries.entries.firstOrNull { it.value.url == url && it.value.referer == referer }?.key
            val token = existing ?: UUID.randomUUID().toString().replace("-", "")
            entries[token] = Entry(
                url,
                referer,
                userAgent ?: AntiBlockEngine.defaultUserAgent
                    ?: "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36"
            )
            "http://127.0.0.1:$port/s/$token"
        } catch (e: Exception) {
            Log.w("LocalStreamProxy", "register failed: ${e.message}")
            url
        }
    }

    fun isProxyUrl(url: String?): Boolean = url?.startsWith("http://127.0.0.1:$port/s/") == true && port > 0

    @Synchronized
    private fun ensureStarted() {
        if (serverSocket?.isClosed == false) return
        val ss = ServerSocket(0, 16, InetAddress.getByName("127.0.0.1"))
        serverSocket = ss
        port = ss.localPort
        Thread({
            while (!ss.isClosed) {
                try {
                    val s = ss.accept()
                    connExecutor.execute { handle(s) }
                } catch (_: Exception) {
                    if (ss.isClosed) break
                }
            }
        }, "AdenixStreamProxy").apply { isDaemon = true }.start()
    }

    private fun readLine(inp: BufferedInputStream): String? {
        val sb = StringBuilder()
        while (true) {
            val c = inp.read()
            if (c == -1) return if (sb.isEmpty()) null else sb.toString()
            if (c == '\n'.code) return sb.toString().trimEnd('\r')
            sb.append(c.toChar())
            if (sb.length > 8192) return sb.toString()
        }
    }

    private fun handle(socket: Socket) {
        socket.use { s ->
            try {
                s.soTimeout = 30000
                val inp = BufferedInputStream(s.getInputStream())
                val out = BufferedOutputStream(s.getOutputStream(), 65536)
                val requestLine = readLine(inp) ?: return
                val parts = requestLine.split(" ")
                if (parts.size < 2) return
                val method = parts[0].uppercase()
                val path = parts[1]
                var range: String? = null
                while (true) {
                    val line = readLine(inp) ?: break
                    if (line.isEmpty()) break
                    val idx = line.indexOf(':')
                    if (idx > 0 && line.substring(0, idx).trim().equals("range", ignoreCase = true)) {
                        range = line.substring(idx + 1).trim()
                    }
                }

                val token = path.substringAfter("/s/", "").substringBefore("?").substringBefore("/")
                val entry = entries[token]
                if (entry == null) {
                    out.write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".toByteArray())
                    out.flush()
                    return
                }

                val reqBuilder = Request.Builder()
                    .url(entry.url)
                    .header("User-Agent", entry.userAgent)
                    .header("Accept", "*/*")
                    .header("Accept-Encoding", "identity")
                if (entry.referer.isNotBlank()) {
                    reqBuilder.header("Referer", entry.referer)
                    try {
                        val refUri = android.net.Uri.parse(entry.referer)
                        val refScheme = refUri.scheme
                        val refHost = refUri.host
                        if (!refScheme.isNullOrBlank() && !refHost.isNullOrBlank()) {
                            reqBuilder.header("Origin", "$refScheme://$refHost")
                        }
                    } catch (_: Exception) {}
                }
                try {
                    val cm = CookieManager.getInstance()
                    val cookieStr = cm.getCookie(entry.url) ?: cm.getCookie(entry.referer)
                    if (!cookieStr.isNullOrBlank()) reqBuilder.header("Cookie", cookieStr)
                } catch (_: Exception) {}
                if (!range.isNullOrBlank()) reqBuilder.header("Range", range)
                if (method == "HEAD") reqBuilder.head()

                client.newCall(reqBuilder.build()).execute().use { resp ->
                    val sb = StringBuilder()
                    val defaultMsg = when (resp.code) {
                        206 -> "Partial Content"
                        403 -> "Forbidden"
                        404 -> "Not Found"
                        else -> "OK"
                    }
                    val msg = resp.message.ifBlank { defaultMsg }
                    sb.append("HTTP/1.1 ${resp.code} $msg\r\n")
                    val passHeaders = listOf("Content-Length", "Content-Range", "Accept-Ranges", "Last-Modified", "ETag")
                    val rawCt = (resp.header("Content-Type") ?: "").trim()
                    val cleanPath = entry.url.substringBefore("?").substringBefore("#").lowercase()
                    val normCt = when {
                        cleanPath.endsWith(".m3u8") -> "application/vnd.apple.mpegurl"
                        cleanPath.endsWith(".mpd") -> "application/dash+xml"
                        cleanPath.endsWith(".mkv") -> "video/x-matroska"
                        cleanPath.endsWith(".webm") -> "video/webm"
                        cleanPath.endsWith(".ts") -> "video/mp2t"
                        rawCt.equals("video", ignoreCase = true) ||
                        rawCt.equals("application/octet-stream", ignoreCase = true) ||
                        rawCt.isBlank() -> "video/mp4"
                        else -> rawCt
                    }
                    sb.append("Content-Type: $normCt\r\n")
                    for (h in passHeaders) {
                        resp.header(h)?.let { v -> sb.append("$h: $v\r\n") }
                    }
                    if (resp.header("Accept-Ranges") == null && resp.code == 206) {
                        sb.append("Accept-Ranges: bytes\r\n")
                    }
                    sb.append("Connection: close\r\n\r\n")
                    out.write(sb.toString().toByteArray())
                    if (method != "HEAD") {
                        resp.body?.byteStream()?.use { body ->
                            val buf = ByteArray(65536)
                            while (true) {
                                val n = body.read(buf)
                                if (n == -1) break
                                out.write(buf, 0, n)
                            }
                        }
                    }
                    out.flush()
                }
            } catch (_: Exception) {
                // Player closed connection (seek / stop) — normal.
            }
        }
    }
}

