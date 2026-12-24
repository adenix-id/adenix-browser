package biz.adenix.browser

import android.content.Context
import android.content.SharedPreferences
import android.net.Uri
import android.os.Build
import android.util.Log
import android.webkit.CookieManager
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import okhttp3.Dns
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.MediaType.Companion.toMediaTypeOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.dnsoverhttps.DnsOverHttps
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.io.InputStream
import java.io.OutputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketAddress
import java.net.URL
import java.security.SecureRandom
import java.security.cert.X509Certificate
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit
import javax.net.SocketFactory
import javax.net.ssl.HostnameVerifier
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory
import javax.net.ssl.TrustManager
import javax.net.ssl.X509TrustManager

/**
 * Custom OutputStream that intercepts and splits the TLS ClientHello packet across two TCP segments.
 * This technique (used by GoodbyeDPI, PowerTunnel, and Zapret) prevents ISP Deep Packet Inspection (DPI)
 * firewalls (like XL Axiata, Telkomsel, Indihome) from detecting the Server Name Indication (SNI) in plaintext,
 * completely eliminating ERR_CONNECTION_RESET and ERR_CONNECTION_CLOSED without any VPN or proxy server.
 */
class DpiBypassOutputStream(
    private val delegate: OutputStream,
    private val socket: Socket
) : OutputStream() {
    private var hasSplitHandshake = false

    override fun write(b: Int) {
        delegate.write(b)
    }

    override fun write(b: ByteArray) {
        write(b, 0, b.size)
    }

    override fun write(b: ByteArray, off: Int, len: Int) {
        // Detect TLS ClientHello record:
        // Byte 0: 0x16 (Handshake record)
        // Byte 1: 0x03 (TLS major version 3)
        // Byte 5: 0x01 (HandshakeType: ClientHello)
        if (!hasSplitHandshake && len >= 6 &&
            b[off] == 0x16.toByte() &&
            b[off + 1] == 0x03.toByte() &&
            b[off + 5] == 0x01.toByte()
        ) {
            hasSplitHandshake = true
            try {
                // Ensure immediate transmission of independent TCP segments
                socket.tcpNoDelay = true

                // Split after 2 bytes [0x16, 0x03] so DPI sees neither full TLS record header nor SNI in packet 1
                val splitIndex = 2
                delegate.write(b, off, splitIndex)
                delegate.flush()

                // Brief pause ensures the Linux kernel pushes the first TCP segment independently
                try {
                    Thread.sleep(3)
                } catch (_: InterruptedException) {}

                // Send the rest of the ClientHello (containing the SNI extension)
                delegate.write(b, off + splitIndex, len - splitIndex)
                delegate.flush()
                Log.d("AntiBlockDPI", "Split TLS ClientHello (${len}B -> 2B + ${len - 2}B)")
                return
            } catch (e: Exception) {
                Log.w("AntiBlockDPI", "Handshake split fallback: ${e.message}")
            }
        }
        delegate.write(b, off, len)
    }

    override fun flush() = delegate.flush()
    override fun close() = delegate.close()
}

/**
 * Delegating Socket without its own SocketImpl FileDescriptor so Android Conscrypt uses
 * ConscryptEngineSocket (routing TLS handshakes through DpiBypassOutputStream instead of raw FD).
 */
class DpiBypassSocket(
    private val raw: Socket = Socket()
) : Socket(null as java.net.SocketImpl?) {
    private var wrappedOutputStream: DpiBypassOutputStream? = null

    override fun connect(endpoint: SocketAddress?) = raw.connect(endpoint)
    override fun connect(endpoint: SocketAddress?, timeout: Int) = raw.connect(endpoint, timeout)
    override fun bind(bindpoint: SocketAddress?) = raw.bind(bindpoint)
    override fun getInetAddress(): InetAddress? = raw.inetAddress
    override fun getLocalAddress(): InetAddress = raw.localAddress
    override fun getPort(): Int = raw.port
    override fun getLocalPort(): Int = raw.localPort
    override fun getRemoteSocketAddress(): SocketAddress? = raw.remoteSocketAddress
    override fun getLocalSocketAddress(): SocketAddress? = raw.localSocketAddress
    override fun getChannel(): java.nio.channels.SocketChannel? = raw.channel
    override fun getInputStream(): InputStream = raw.getInputStream()

    override fun getOutputStream(): OutputStream {
        val original = raw.getOutputStream()
        if (wrappedOutputStream == null) {
            wrappedOutputStream = DpiBypassOutputStream(original, raw)
        }
        return wrappedOutputStream!!
    }

    override fun setTcpNoDelay(on: Boolean) { raw.tcpNoDelay = on }
    override fun getTcpNoDelay(): Boolean = raw.tcpNoDelay
    override fun setSoLinger(on: Boolean, linger: Int) = raw.setSoLinger(on, linger)
    override fun getSoLinger(): Int = raw.soLinger
    override fun sendUrgentData(data: Int) = raw.sendUrgentData(data)
    override fun setOOBInline(on: Boolean) { raw.oobInline = on }
    override fun getOOBInline(): Boolean = raw.oobInline
    override fun setSoTimeout(timeout: Int) { raw.soTimeout = timeout }
    override fun getSoTimeout(): Int = raw.soTimeout
    override fun setSendBufferSize(size: Int) { raw.sendBufferSize = size }
    override fun getSendBufferSize(): Int = raw.sendBufferSize
    override fun setReceiveBufferSize(size: Int) { raw.receiveBufferSize = size }
    override fun getReceiveBufferSize(): Int = raw.receiveBufferSize
    override fun setKeepAlive(on: Boolean) { raw.keepAlive = on }
    override fun getKeepAlive(): Boolean = raw.keepAlive
    override fun setTrafficClass(tc: Int) { raw.trafficClass = tc }
    override fun getTrafficClass(): Int = raw.trafficClass
    override fun setReuseAddress(on: Boolean) { raw.reuseAddress = on }
    override fun getReuseAddress(): Boolean = raw.reuseAddress
    override fun close() = raw.close()
    override fun shutdownInput() = raw.shutdownInput()
    override fun shutdownOutput() = raw.shutdownOutput()
    override fun isConnected(): Boolean = raw.isConnected
    override fun isBound(): Boolean = raw.isBound
    override fun isClosed(): Boolean = raw.isClosed
    override fun isInputShutdown(): Boolean = raw.isInputShutdown
    override fun isOutputShutdown(): Boolean = raw.isOutputShutdown
    override fun setPerformancePreferences(connectionTime: Int, latency: Int, bandwidth: Int) =
        raw.setPerformancePreferences(connectionTime, latency, bandwidth)
}

/**
 * SocketFactory producing DpiBypassSockets for OkHttpClient.
 */
class DpiBypassSocketFactory : SocketFactory() {
    override fun createSocket(): Socket = DpiBypassSocket()
    override fun createSocket(host: String?, port: Int): Socket = DpiBypassSocket().apply {
        connect(InetSocketAddress(host, port))
    }
    override fun createSocket(host: String?, port: Int, localHost: InetAddress?, localPort: Int): Socket =
        DpiBypassSocket().apply {
            bind(InetSocketAddress(localHost, localPort))
            connect(InetSocketAddress(host, port))
        }
    override fun createSocket(host: InetAddress?, port: Int): Socket = DpiBypassSocket().apply {
        connect(InetSocketAddress(host, port))
    }
    override fun createSocket(address: InetAddress?, port: Int, localAddress: InetAddress?, localPort: Int): Socket =
        DpiBypassSocket().apply {
            bind(InetSocketAddress(localAddress, localPort))
            connect(InetSocketAddress(address, port))
        }
}

/**
 * SSLSocketFactory wrapper that enforces TLS 1.2+ support on older Android versions (Android 5.0 - 5.1).
 */
class Tls12SocketFactory(private val delegate: SSLSocketFactory) : SSLSocketFactory() {
    private val tlsProtocols = arrayOf("TLSv1.3", "TLSv1.2", "TLSv1.1", "TLSv1")

    override fun getDefaultCipherSuites(): Array<String> = delegate.defaultCipherSuites
    override fun getSupportedCipherSuites(): Array<String> = delegate.supportedCipherSuites

    private fun enableTls(s: Socket): Socket {
        if (s is SSLSocket) {
            try {
                val supported = s.supportedProtocols
                val enabled = supported.filter { it in tlsProtocols }.toTypedArray()
                if (enabled.isNotEmpty()) {
                    s.enabledProtocols = enabled
                }
            } catch (_: Exception) {}
        }
        return s
    }

    override fun createSocket(): Socket = enableTls(delegate.createSocket())
    override fun createSocket(s: Socket, host: String, port: Int, autoClose: Boolean): Socket =
        enableTls(delegate.createSocket(s, host, port, autoClose))
    override fun createSocket(host: String, port: Int): Socket =
        enableTls(delegate.createSocket(host, port))
    override fun createSocket(host: String, port: Int, localHost: InetAddress, localPort: Int): Socket =
        enableTls(delegate.createSocket(host, port, localHost, localPort))
    override fun createSocket(host: InetAddress, port: Int): Socket =
        enableTls(delegate.createSocket(host, port))
    override fun createSocket(address: InetAddress, port: Int, localAddress: InetAddress, localPort: Int): Socket =
        enableTls(delegate.createSocket(address, port, localAddress, localPort))
}

/**
 * Autonomous Anti-Block & DPI Circumvention Engine.
 * Operates 100% locally on-device without external relays or VPN apps.
 */
object AntiBlockEngine {
    private const val PREFS_NAME = "adenix_antiblock"
    private const val KEY_ENABLED = "antiblock_enabled"
    private const val KEY_DOH_PROVIDER = "doh_provider"
    private const val KEY_CUSTOM_DNS_PRIMARY = "custom_dns_primary"
    private const val KEY_CUSTOM_DNS_SECONDARY = "custom_dns_secondary"
    private const val KEY_CUSTOM_DNS_DOH_URL = "custom_dns_doh_url"

    val blockedHosts = ConcurrentHashMap.newKeySet<String>()
    val mediaProxyHosts = ConcurrentHashMap.newKeySet<String>()

    fun markMediaProxyHost(urlOrHost: String?) {
        val raw = urlOrHost?.trim() ?: return
        if (raw.isBlank()) return
        val h = if (raw.contains("://")) {
            try { android.net.Uri.parse(raw).host?.lowercase()?.trim() ?: "" } catch (_: Exception) { "" }
        } else {
            raw.lowercase().trim()
        }
        if (h.isBlank() || isWhitelisted(h)) return
        if (mediaProxyHosts.size > 300) mediaProxyHosts.clear()
        mediaProxyHosts.add(h)
    }

    fun isMediaProxyHost(host: String?): Boolean {
        val h = host?.lowercase()?.trim() ?: return false
        return h.isNotBlank() && mediaProxyHosts.contains(h)
    }

    fun markHostBlocked(host: String?) {
        val h = host?.lowercase()?.trim() ?: return
        if (h.isBlank() || isWhitelisted(h)) return
        blockedHosts.add(h)
        if (h.startsWith("www.") && h.length > 4) {
            blockedHosts.add(h.removePrefix("www."))
        } else if (h.startsWith("m.") && h.length > 2) {
            blockedHosts.add(h.removePrefix("m."))
        }
    }

    fun isIspBlockpageUrl(rawUrl: String?): Boolean {
        val lower = rawUrl?.lowercase()?.trim() ?: return false
        return lower.contains("internetpositif") ||
            lower.contains("internet-positif") ||
            lower.contains("internetsehat") ||
            lower.contains("aduankonten") ||
            lower.contains("uzone.id") ||
            lower.contains("trustpositif") ||
            lower.contains("mercusuar.uzone.id") ||
            lower.contains("blockpage.xlaxiata.id") ||
            lower.contains("blockpage") ||
            lower.contains("internetbaik")
    }

    fun isBlockedHostOrParent(host: String?): Boolean {
        val h = host?.lowercase()?.trim() ?: return false
        if (h.isBlank() || isWhitelisted(h)) return false
        if (blockedHosts.contains(h)) return true
        val parts = h.split(".")
        if (parts.size > 2) {
            for (i in 1 until parts.size - 1) {
                val parent = parts.subList(i, parts.size).joinToString(".")
                if (blockedHosts.contains(parent)) return true
            }
        }
        return false
    }

    /**
     * Extracts the registrable brand label from a hostname (e.g. "avtub.app" and "www.avtub.net" -> "avtub").
     */
    fun extractBrandCore(host: String?): String {
        val h = host?.lowercase()?.trim()?.removePrefix("www.")?.removePrefix("m.") ?: return ""
        val parts = h.split(".").filter { it.isNotEmpty() }
        if (parts.size < 2) return ""
        val last = parts.last()
        val secondLast = parts[parts.size - 2]
        val twoPartTlds = setOf("co", "com", "net", "org", "go", "ac", "or", "web", "my", "sch")
        return if (parts.size >= 3 && last.length == 2 && secondLast in twoPartTlds) {
            parts[parts.size - 3]
        } else {
            secondLast
        }
    }

    fun isSameBrandHost(hostA: String?, hostB: String?): Boolean {
        val a = extractBrandCore(hostA)
        val b = extractBrandCore(hostB)
        return a.length >= 4 && a == b
    }

    var isEnabled: Boolean = false
        private set

    var currentProvider: DohProvider = DohProvider.CLOUDFLARE
        private set

    var customDnsPrimary: String = "1.1.1.1"
        private set

    var customDnsSecondary: String = "1.0.0.1"
        private set

    var customDnsDohUrl: String = "https://cloudflare-dns.com/dns-query"
        private set

    var defaultUserAgent: String? = null

    private lateinit var prefs: SharedPreferences
    private data class DnsCacheEntry(val ips: List<InetAddress>, val cachedAtMs: Long = System.currentTimeMillis())
    private val dnsCache = ConcurrentHashMap<String, DnsCacheEntry>()
    private const val DNS_CACHE_TTL_MS = 10 * 60 * 1000L
    private const val DNS_CACHE_MAX_SIZE = 400

    private val dnsProbeCache = ConcurrentHashMap<String, Pair<Boolean, Long>>()

    fun clearTransientCaches() {
        dnsCache.clear()
        dnsProbeCache.clear()
        if (blockedHosts.size > 500) {
            blockedHosts.clear()
        }
        if (mediaProxyHosts.size > 300) {
            mediaProxyHosts.clear()
        }
    }

    fun detectBlockedHostFast(host: String?): Boolean {
        val h = host?.lowercase()?.trim() ?: return false
        if (h.isBlank() || isWhitelisted(h)) return false
        if (h.matches(Regex("^\\d+\\.\\d+\\.\\d+\\.\\d+$")) || h.contains(":")) return false
        if (isBlockedHostOrParent(h)) return true

        val now = System.currentTimeMillis()
        dnsProbeCache[h]?.let { (cachedBlocked, ts) ->
            if (now - ts < 300_000L) return cachedBlocked
        }

        val sysIps = try {
            InetAddress.getAllByName(h).mapNotNull { it.hostAddress }
        } catch (_: Exception) {
            emptyList()
        }
        val sysSuspicious = sysIps.isEmpty() || sysIps.any { isIspSinkhole(it) }
        val detectedBlocked = if (sysSuspicious) {
            val dohIps = try { resolveViaDirectDoH(h) } catch (_: Exception) { null }
            if (!dohIps.isNullOrEmpty()) {
                markHostBlocked(h)
                true
            } else {
                false
            }
        } else {
            false
        }
        if (dnsProbeCache.size > DNS_CACHE_MAX_SIZE) {
            dnsProbeCache.clear()
        }
        dnsProbeCache[h] = detectedBlocked to now
        return detectedBlocked
    }

    val trustAllCerts = arrayOf<TrustManager>(
        object : X509TrustManager {
            override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) {}
            override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) {}
            override fun getAcceptedIssuers(): Array<X509Certificate> = arrayOf()
        }
    )

    val permissiveSslSocketFactory: SSLSocketFactory by lazy {
        val baseFactory = try {
            val sslContext = try {
                SSLContext.getInstance("TLSv1.3")
            } catch (_: Exception) {
                try {
                    SSLContext.getInstance("TLSv1.2")
                } catch (_: Exception) {
                    SSLContext.getInstance("TLS")
                }
            }
            sslContext.init(null, trustAllCerts, SecureRandom())
            sslContext.socketFactory
        } catch (_: Exception) {
            val sslContext = SSLContext.getInstance("TLS")
            sslContext.init(null, trustAllCerts, SecureRandom())
            sslContext.socketFactory
        }
        Tls12SocketFactory(baseFactory)
    }

    enum class DohProvider(
        val displayName: String,
        val url: String,
        val primaryIp: String,
        val secondaryIp: String
    ) {
        CLOUDFLARE(
            "Cloudflare (1.1.1.1, 1.0.0.1) - Default",
            "https://cloudflare-dns.com/dns-query",
            "1.1.1.1",
            "1.0.0.1"
        ),
        GOOGLE(
            "Google Public DNS (8.8.8.8, 8.8.4.4)",
            "https://dns.google/dns-query",
            "8.8.8.8",
            "8.8.4.4"
        ),
        ADGUARD(
            "AdGuard DNS Bebas Iklan (94.140.14.140)",
            "https://dns.adguard.com/dns-query",
            "94.140.14.140",
            "94.140.14.141"
        ),
        QUAD9(
            "Quad9 Secure (9.9.9.9)",
            "https://dns.quad9.net/dns-query",
            "9.9.9.9",
            "149.112.112.112"
        ),
        DNSSB(
            "DNS.SB High Speed (185.222.222.222)",
            "https://doh.dns.sb/dns-query",
            "185.222.222.222",
            "45.11.45.11"
        ),
        DNSWATCH(
            "DNS.Watch Uncensored (84.200.69.80)",
            "https://resolver2.dns.watch/dns-query",
            "84.200.69.80",
            "84.200.70.40"
        ),
        CANADIAN_SHIELD(
            "CIRA Canadian Shield (149.112.121.10)",
            "https://private.canadianshield.cira.ca/dns-query",
            "149.112.121.10",
            "149.112.122.10"
        ),
        CUSTOM(
            "DNS Kustom (Atur IP / DoH Sendiri)",
            "",
            "",
            ""
        )
    }

    fun getActivePrimaryIp(): String {
        return if (currentProvider == DohProvider.CUSTOM) {
            customDnsPrimary.ifBlank { "1.1.1.1" }
        } else {
            currentProvider.primaryIp
        }
    }

    fun getActiveSecondaryIp(): String {
        return if (currentProvider == DohProvider.CUSTOM) {
            customDnsSecondary.ifBlank { "1.0.0.1" }
        } else {
            currentProvider.secondaryIp
        }
    }

    fun getActiveDohUrl(): String {
        return if (currentProvider == DohProvider.CUSTOM) {
            if (customDnsDohUrl.isNotBlank()) {
                customDnsDohUrl
            } else if (customDnsPrimary.startsWith("8.8.")) {
                "https://dns.google/dns-query"
            } else if (customDnsPrimary.startsWith("94.140.")) {
                "https://dns.adguard.com/dns-query"
            } else if (customDnsPrimary.startsWith("9.9.")) {
                "https://dns.quad9.net/dns-query"
            } else {
                "https://cloudflare-dns.com/dns-query"
            }
        } else {
            currentProvider.url
        }
    }

    fun getActiveBootstrapIps(): List<InetAddress> {
        val list = mutableListOf<InetAddress>()
        try {
            val pri = getActivePrimaryIp()
            if (pri.isNotBlank()) list.add(InetAddress.getByName(pri))
        } catch (_: Exception) {}
        try {
            val sec = getActiveSecondaryIp()
            if (sec.isNotBlank()) list.add(InetAddress.getByName(sec))
        } catch (_: Exception) {}
        if (list.isEmpty()) {
            list.add(InetAddress.getByAddress(byteArrayOf(1, 1, 1, 1)))
        }
        return list
    }

    fun isIspSinkhole(ip: String): Boolean {
        if (ip.isBlank()) return true
        val clean = ip.trim()
        return clean == "127.0.0.1" || clean == "0.0.0.0" || clean == "::1" ||
                clean.startsWith("118.98.") || clean.startsWith("36.86.") ||
                clean.startsWith("180.252.") || clean.startsWith("180.250.") ||
                clean.startsWith("103.111.") || clean.startsWith("103.211.") ||
                clean.startsWith("103.10.") || clean.startsWith("103.3.65.") ||
                clean.startsWith("43.173.") || clean.startsWith("114.122.") ||
                clean.startsWith("202.169.") || clean.startsWith("202.134.") ||
                clean.startsWith("202.73.") ||
                clean.startsWith("112.215.") || clean.startsWith("10.242.")
    }

    // Direct JSON DoH fallback
    fun resolveViaDirectDoH(hostname: String): List<InetAddress>? {
        val endpoints = listOf(
            "https://1.1.1.1/dns-query?name=$hostname&type=A" to "cloudflare-dns.com",
            "https://1.0.0.1/dns-query?name=$hostname&type=A" to "cloudflare-dns.com",
            "https://8.8.8.8/resolve?name=$hostname&type=A" to "dns.google",
            "https://223.5.5.5/resolve?name=$hostname&type=A" to "dns.alidns.com"
        )

        for ((endpoint, hostHdr) in endpoints) {
            var conn: HttpsURLConnection? = null
            try {
                conn = URL(endpoint).openConnection() as HttpsURLConnection
                conn.connectTimeout = 1500
                conn.readTimeout = 1500
                conn.setRequestProperty("Accept", "application/dns-json")
                conn.setRequestProperty("Host", hostHdr)
                conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android)")
                conn.sslSocketFactory = permissiveSslSocketFactory
                conn.hostnameVerifier = HostnameVerifier { _, _ -> true }

                if (conn.responseCode == 200) {
                    val body = conn.inputStream.bufferedReader().use { it.readText() }
                    val json = JSONObject(body)
                    val answers = json.optJSONArray("Answer")
                    if (answers != null && answers.length() > 0) {
                        val ipList = mutableListOf<InetAddress>()
                        for (i in 0 until answers.length()) {
                            val ans = answers.getJSONObject(i)
                            val ipStr = ans.optString("data", "").trim()
                            if (ipStr.isNotEmpty() && !isIspSinkhole(ipStr)) {
                                try {
                                    ipList.add(InetAddress.getByName(ipStr))
                                } catch (_: Exception) {}
                            }
                        }
                        if (ipList.isNotEmpty()) {
                            return ipList
                        }
                    }
                }
            } catch (_: Exception) {
            } finally {
                try { conn?.disconnect() } catch (_: Exception) {}
            }
        }
        return null
    }

    private var primaryDoh: DnsOverHttps? = null
    private var fallbackCloudflareDoh: DnsOverHttps? = null
    private var fallbackGoogleDoh: DnsOverHttps? = null

    /**
     * Resilient multi-tier DNS resolver:
     * 1. Fast memory cache
     * 2. Active DoH provider
     * 3. Cloudflare DoH fallback
     * 4. Google DoH fallback
     * 5. Direct JSON DoH fallback
     * 6. Hardcoded fallback for DuckDuckGo
     * 7. System DNS (filtered for ISP sinkholes)
     */
    val resilientDns = object : Dns {
        override fun lookup(hostname: String): List<InetAddress> {
            val lowerHost = hostname.lowercase().trim()

            fun putDnsCache(key: String, ips: List<InetAddress>) {
                if (dnsCache.size > DNS_CACHE_MAX_SIZE) {
                    dnsCache.clear()
                }
                dnsCache[key] = DnsCacheEntry(ips)
            }

            // 0. Static DNS resolution for developer & update host (adenix.biz.id)
            if (lowerHost == "adenix.biz.id" || lowerHost.endsWith(".adenix.biz.id")) {
                val adenixIps = listOf(InetAddress.getByName("195.88.211.170"))
                putDnsCache(lowerHost, adenixIps)
                return adenixIps
            }

            // 0b. Fast verified Anycast resolution for DuckDuckGo
            if (lowerHost == "duckduckgo.com" || lowerHost.endsWith(".duckduckgo.com") ||
                lowerHost == "duck.com" || lowerHost.endsWith(".duck.com")) {
                val ddgIps = when (lowerHost) {
                    "external-content.duckduckgo.com", "icons.duckduckgo.com" ->
                        listOf(
                            InetAddress.getByName("20.43.160.189"),
                            InetAddress.getByName("40.114.177.156"),
                            InetAddress.getByName("20.43.161.105")
                        )
                    "links.duckduckgo.com" ->
                        listOf(
                            InetAddress.getByName("172.188.181.134"),
                            InetAddress.getByName("40.114.177.156")
                        )
                    else ->
                        listOf(
                            InetAddress.getByName("40.114.177.156"),
                            InetAddress.getByName("20.43.161.105"),
                            InetAddress.getByName("40.89.244.238"),
                            InetAddress.getByName("52.142.124.215")
                        )
                }
                putDnsCache(lowerHost, ddgIps)
                return ddgIps
            }

            // 1. Fast memory cache with TTL
            val cached = dnsCache[lowerHost]
            if (cached != null && cached.ips.isNotEmpty() && (System.currentTimeMillis() - cached.cachedAtMs) < DNS_CACHE_TTL_MS) {
                return cached.ips
            }

            // 2. Active Selected DoH Provider
            val primaryRes = try {
                primaryDoh?.lookup(hostname)
            } catch (_: Exception) { null }
            val cleanPrimary = primaryRes?.filter { !isIspSinkhole(it.hostAddress ?: "") }
            if (!cleanPrimary.isNullOrEmpty()) {
                putDnsCache(lowerHost, cleanPrimary)
                return cleanPrimary
            }

            // 3. Cloudflare DoH Fallback (1.1.1.1)
            val cfRes = try {
                fallbackCloudflareDoh?.lookup(hostname)
            } catch (_: Exception) { null }
            val cleanCf = cfRes?.filter { !isIspSinkhole(it.hostAddress ?: "") }
            if (!cleanCf.isNullOrEmpty()) {
                putDnsCache(lowerHost, cleanCf)
                return cleanCf
            }

            // 4. Google DoH Fallback (8.8.8.8)
            val googleRes = try {
                fallbackGoogleDoh?.lookup(hostname)
            } catch (_: Exception) { null }
            val cleanGoogle = googleRes?.filter { !isIspSinkhole(it.hostAddress ?: "") }
            if (!cleanGoogle.isNullOrEmpty()) {
                putDnsCache(lowerHost, cleanGoogle)
                return cleanGoogle
            }

            // 5. Direct JSON-over-HTTPS fallback
            val directList = resolveViaDirectDoH(hostname)
            if (!directList.isNullOrEmpty()) {
                putDnsCache(lowerHost, directList)
                return directList
            }

            // 6. System DNS as last resort (strictly filtering ISP sinkholes)
            val sysList = try {
                Dns.SYSTEM.lookup(hostname)
            } catch (_: Exception) { emptyList() }
            val cleanSysList = sysList.filter { !isIspSinkhole(it.hostAddress ?: "") }
            if (cleanSysList.isNotEmpty()) {
                putDnsCache(lowerHost, cleanSysList)
                return cleanSysList
            }

            throw java.net.UnknownHostException("DNS resolution failed for $hostname without ISP tampering")
        }
    }

    val supportedConnectionSpecs = listOf(
        okhttp3.ConnectionSpec.Builder(okhttp3.ConnectionSpec.MODERN_TLS)
            .allEnabledTlsVersions()
            .allEnabledCipherSuites()
            .build(),
        okhttp3.ConnectionSpec.Builder(okhttp3.ConnectionSpec.COMPATIBLE_TLS)
            .allEnabledTlsVersions()
            .allEnabledCipherSuites()
            .build(),
        okhttp3.ConnectionSpec.CLEARTEXT
    )

    private val webViewCookieJar = object : okhttp3.CookieJar {
        override fun saveFromResponse(url: okhttp3.HttpUrl, cookies: List<okhttp3.Cookie>) {
            try {
                val cm = CookieManager.getInstance()
                val urlStr = url.toString()
                for (c in cookies) {
                    cm.setCookie(urlStr, c.toString())
                }
                cm.flush()
            } catch (_: Exception) {}
        }

        override fun loadForRequest(url: okhttp3.HttpUrl): List<okhttp3.Cookie> {
            return try {
                val cm = CookieManager.getInstance()
                val raw = cm.getCookie(url.toString()) ?: return emptyList()
                raw.split(";").mapNotNull { part ->
                    val eq = part.indexOf('=')
                    if (eq <= 0) null
                    else {
                        val name = part.substring(0, eq).trim()
                        val value = part.substring(eq + 1).trim()
                        if (name.isEmpty()) null else okhttp3.Cookie.Builder()
                            .name(name)
                            .value(value)
                            .domain(url.host)
                            .build()
                    }
                }
            } catch (_: Exception) {
                emptyList()
            }
        }
    }

    private var okHttpClient: OkHttpClient = buildOkHttpClient(useDpiBypass = true)
    private var cleanDohOkHttpClient: OkHttpClient = buildOkHttpClient(useDpiBypass = false)

    private fun buildOkHttpClient(useDpiBypass: Boolean = true): OkHttpClient {
        val builder = OkHttpClient.Builder()
            .dns(resilientDns)
            .cookieJar(webViewCookieJar)
            .sslSocketFactory(permissiveSslSocketFactory, trustAllCerts[0] as X509TrustManager)
            .hostnameVerifier { _, _ -> true }
            .connectionSpecs(supportedConnectionSpecs)
            .connectTimeout(12, TimeUnit.SECONDS)
            .readTimeout(30, TimeUnit.SECONDS)
            .callTimeout(0, TimeUnit.MILLISECONDS)
            .followRedirects(true)
            .followSslRedirects(true)
        if (useDpiBypass) {
            builder.socketFactory(DpiBypassSocketFactory())
        }
        return builder.build()
    }

    fun init(context: Context) {
        prefs = context.getSharedPreferences(ProfileManager.getAntiBlockPrefsName(context), Context.MODE_PRIVATE)
        isEnabled = prefs.getBoolean(KEY_ENABLED, false)
        val providerName = prefs.getString(KEY_DOH_PROVIDER, DohProvider.CLOUDFLARE.name) ?: DohProvider.CLOUDFLARE.name
        currentProvider = try {
            DohProvider.valueOf(providerName)
        } catch (_: Exception) {
            DohProvider.CLOUDFLARE
        }
        customDnsPrimary = prefs.getString(KEY_CUSTOM_DNS_PRIMARY, "1.1.1.1") ?: "1.1.1.1"
        customDnsSecondary = prefs.getString(KEY_CUSTOM_DNS_SECONDARY, "1.0.0.1") ?: "1.0.0.1"
        customDnsDohUrl = prefs.getString(KEY_CUSTOM_DNS_DOH_URL, "https://cloudflare-dns.com/dns-query") ?: "https://cloudflare-dns.com/dns-query"

        // Pre-seed known nationwide ISP-blocked privacy/media hosts so they bypass DNS sinkholes immediately
        listOf("duckduckgo.com", "duck.com", "reddit.com", "redd.it", "vimeo.com").forEach { markHostBlocked(it) }

        // Build synchronously so the engine is 100% ready for the first request
        rebuildClient()
    }

    fun setEnabled(enabled: Boolean) {
        isEnabled = enabled
        if (::prefs.isInitialized) {
            prefs.edit().putBoolean(KEY_ENABLED, enabled).apply()
        }
    }

    fun setProvider(provider: DohProvider) {
        currentProvider = provider
        if (::prefs.isInitialized) {
            prefs.edit().putString(KEY_DOH_PROVIDER, provider.name).apply()
        }
        dnsCache.clear()
        rebuildClient()
    }

    fun setCustomDns(primary: String, secondary: String, dohUrl: String) {
        customDnsPrimary = primary.trim().ifEmpty { "1.1.1.1" }
        customDnsSecondary = secondary.trim().ifEmpty { "1.0.0.1" }
        customDnsDohUrl = dohUrl.trim().ifEmpty { "https://cloudflare-dns.com/dns-query" }
        if (::prefs.isInitialized) {
            prefs.edit()
                .putString(KEY_CUSTOM_DNS_PRIMARY, customDnsPrimary)
                .putString(KEY_CUSTOM_DNS_SECONDARY, customDnsSecondary)
                .putString(KEY_CUSTOM_DNS_DOH_URL, customDnsDohUrl)
                .apply()
        }
        dnsCache.clear()
        rebuildClient()
    }

    fun getClient(): OkHttpClient {
        return okHttpClient
    }

    private fun rebuildClient() {
        try {
            val bootstrapClient = OkHttpClient.Builder()
                .socketFactory(DpiBypassSocketFactory())
                .sslSocketFactory(permissiveSslSocketFactory, trustAllCerts[0] as X509TrustManager)
                .hostnameVerifier { _, _ -> true }
                .connectTimeout(2500, TimeUnit.MILLISECONDS)
                .readTimeout(2500, TimeUnit.MILLISECONDS)
                .build()

            val dohUrlStr = getActiveDohUrl()
            val bootstrapIps = getActiveBootstrapIps()

            primaryDoh = if (dohUrlStr.isNotBlank() && (dohUrlStr.startsWith("http://") || dohUrlStr.startsWith("https://"))) {
                try {
                    DnsOverHttps.Builder()
                        .client(bootstrapClient)
                        .url(dohUrlStr.toHttpUrl())
                        .bootstrapDnsHosts(bootstrapIps)
                        .includeIPv6(false)
                        .build()
                } catch (e: Exception) {
                    null
                }
            } else null

            fallbackCloudflareDoh = try {
                DnsOverHttps.Builder()
                    .client(bootstrapClient)
                    .url("https://cloudflare-dns.com/dns-query".toHttpUrl())
                    .bootstrapDnsHosts(
                        InetAddress.getByName("1.1.1.1"),
                        InetAddress.getByName("1.0.0.1")
                    )
                    .includeIPv6(false)
                    .build()
            } catch (_: Exception) { null }

            fallbackGoogleDoh = try {
                DnsOverHttps.Builder()
                    .client(bootstrapClient)
                    .url("https://dns.google/dns-query".toHttpUrl())
                    .bootstrapDnsHosts(
                        InetAddress.getByName("8.8.8.8"),
                        InetAddress.getByName("8.8.4.4")
                    )
                    .includeIPv6(false)
                    .build()
            } catch (_: Exception) { null }

            okHttpClient = buildOkHttpClient(useDpiBypass = true)
            cleanDohOkHttpClient = buildOkHttpClient(useDpiBypass = false)
        } catch (e: Exception) {
            Log.e("AntiBlockEngine", "rebuildClient failed: ${e.message}", e)
        }
    }

    fun isWhitelisted(host: String?): Boolean {
        if (host == null) return false
        val h = host.lowercase()
        if (h == "localhost" || h == "127.0.0.1" || h == "::1" ||
            h.startsWith("192.168.") || h.startsWith("10.") ||
            h.endsWith(".local")) {
            return true
        }
        return h == "google.com" || h.endsWith(".google.com") ||
                h == "google.co.id" || h.endsWith(".google.co.id") ||
                h.contains(".google.") || h.startsWith("google.") ||
                h == "search.app.goo.gl" || h == "goo.gl" || h == "lens.google" || h.endsWith(".lens.google") ||
                h.endsWith(".gstatic.com") ||
                h.endsWith(".googleapis.com") ||
                h.endsWith(".googleusercontent.com") ||
                h == "recaptcha.net" || h.endsWith(".recaptcha.net") ||
                h == "youtube.com" || h.endsWith(".youtube.com") ||
                h == "youtu.be" || h.endsWith(".youtu.be") ||
                h.endsWith(".ytimg.com") || h.endsWith(".googlevideo.com") ||
                h.endsWith(".gvt1.com") ||
                h == "x.com" || h.endsWith(".x.com") ||
                h == "twitter.com" || h.endsWith(".twitter.com") ||
                h.endsWith(".twimg.com") || h == "t.co" ||
                h == "chatgpt.com" || h.endsWith(".chatgpt.com") ||
                h == "chatgpt.site" || h.endsWith(".chatgpt.site") ||
                h == "openai.com" || h.endsWith(".openai.com") ||
                h == "oaistatic.com" || h.endsWith(".oaistatic.com") ||
                h == "oaiusercontent.com" || h.endsWith(".oaiusercontent.com") ||
                h == "claude.ai" || h.endsWith(".claude.ai") ||
                h == "anthropic.com" || h.endsWith(".anthropic.com") ||
                h == "deepseek.com" || h.endsWith(".deepseek.com") ||
                h == "challenges.cloudflare.com" || h.endsWith(".challenges.cloudflare.com") ||
                h == "cloudflare.com" || h.endsWith(".cloudflare.com") || h.endsWith(".cloudflareinsights.com") ||
                h == "arkoselabs.com" || h.endsWith(".arkoselabs.com") ||
                h == "funcaptcha.com" || h.endsWith(".funcaptcha.com") ||
                h == "hcaptcha.com" || h.endsWith(".hcaptcha.com") ||
                h == "auth0.com" || h.endsWith(".auth0.com") ||
                h == "stripe.com" || h.endsWith(".stripe.com") ||
                h == "paypal.com" || h.endsWith(".paypal.com") ||
                h == "live.com" || h.endsWith(".live.com") ||
                h == "microsoftonline.com" || h.endsWith(".microsoftonline.com") ||
                h == "appleid.apple.com" ||
                h.endsWith(".github.com") || h.endsWith(".githubusercontent.com") ||
                h.endsWith(".whatsapp.com") || h.endsWith(".whatsapp.net") ||
                h.endsWith(".facebook.com") || h.endsWith(".instagram.com") ||
                h.endsWith(".fbcdn.net") ||
                h.endsWith(".detik.com") || h.endsWith(".kompas.com") ||
                h.endsWith(".tokopedia.com") || h.endsWith(".shopee.co.id") ||
                h == "adenix.biz.id" || h.endsWith(".adenix.biz.id") ||
                h == "mega.nz" || h.endsWith(".mega.nz") ||
                h == "mega.co.nz" || h.endsWith(".mega.co.nz") ||
                h == "mega.io" || h.endsWith(".mega.io")
    }

    /**
     * Creates a WebResourceResponse safe across ALL Android versions (API 21 through API 35).
     */
    fun createSafeWebResourceResponse(
        mimeType: String,
        charset: String?,
        statusCode: Int,
        reasonPhrase: String,
        headers: Map<String, String>?,
        data: InputStream
    ): WebResourceResponse {
        val safeMime = if (mimeType.isBlank()) "text/html" else mimeType.trim()
        val safeCharset = charset?.trim()?.ifEmpty { null }
        val safeReason = if (reasonPhrase.isBlank()) {
            if (statusCode == 206) "Partial Content" else "OK"
        } else {
            reasonPhrase.replace("\r", "").replace("\n", "").trim()
        }
        val safeStatus = if (statusCode in 100..599) statusCode else 200

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            try {
                val cleanHeaders = mutableMapOf<String, String>()
                headers?.forEach { (k, v) ->
                    if (!k.isNullOrBlank() && !v.isNullOrBlank()) {
                        cleanHeaders[k.trim()] = v.trim().replace("\r", "").replace("\n", "")
                    }
                }
                return WebResourceResponse(
                    safeMime,
                    safeCharset,
                    safeStatus,
                    safeReason,
                    cleanHeaders,
                    data
                )
            } catch (_: Throwable) {
                return WebResourceResponse(safeMime, safeCharset, data)
            }
        }
        return WebResourceResponse(safeMime, safeCharset, data)
    }

    data class RawHttpResult(
        val status: Int,
        val statusText: String,
        val headers: Map<String, String>,
        val bodyBytes: ByteArray,
        val finalUrl: String
    )

    private fun isPrivateOrLoopbackHost(host: String): Boolean {
        val h = host.trim().lowercase().removePrefix("[").removeSuffix("]")
        if (h.isEmpty() || h == "localhost" || h.endsWith(".localhost") || h.endsWith(".local") || h.endsWith(".internal")) {
            return true
        }
        if (h == "::1" || h == "::" || h.startsWith("fe80:") || h.startsWith("fc") || h.startsWith("fd") || h.startsWith("::ffff:127.") || h.startsWith("::ffff:10.") || h.startsWith("::ffff:192.168.")) {
            return true
        }
        if (h.all { it.isDigit() }) return true
        val parts = h.split('.')
        if (parts.size == 4 && parts.all { p -> p.toIntOrNull()?.let { it in 0..255 } == true }) {
            val a = parts[0].toInt()
            val b = parts[1].toInt()
            if (a == 0 || a == 10 || a == 127) return true
            if (a == 169 && b == 254) return true
            if (a == 172 && b in 16..31) return true
            if (a == 192 && b == 168) return true
        }
        return false
    }

    /**
     * Returns true when a non-GET XHR/fetch (such as WordPress admin-ajax.php POST for player tabs)
     * should be tunneled through AntiBlockEngine DoH/DPI bypass instead of native Chromium networking.
     * Uses cached probe results unless [allowNetworkProbe] is true (for background IO / error fallback).
     */
    fun shouldProxyNonGetRequest(url: String?, pageHost: String?, allowNetworkProbe: Boolean = false): Boolean {
        val raw = url?.trim() ?: return false
        if (!raw.startsWith("http://") && !raw.startsWith("https://")) return false
        if (ShieldsEngine.isAdOrTracker(raw)) return false
        val reqHost = try { Uri.parse(raw).host?.lowercase()?.trimEnd('.') } catch (_: Exception) { null } ?: return false
        if (reqHost.isEmpty() || isPrivateOrLoopbackHost(reqHost) || isWhitelisted(reqHost)) return false
        if (isBlockedHostOrParent(reqHost) || isMediaProxyHost(reqHost)) return true
        val cur = pageHost?.lowercase()?.trimEnd('.')
        val inBlockedContext = !cur.isNullOrEmpty() && isBlockedHostOrParent(cur)
        if (inBlockedContext && (reqHost == cur || reqHost.endsWith(".$cur") || cur.endsWith(".$reqHost"))) {
            return true
        }
        if (!isEnabled && !inBlockedContext) return false
        val now = System.currentTimeMillis()
        dnsProbeCache[reqHost]?.let { (cachedBlocked, ts) ->
            if (now - ts < 300_000L) return cachedBlocked
        }
        return allowNetworkProbe && detectBlockedHostFast(reqHost)
    }

    private fun attachCookiesAndHeaders(
        reqBuilder: Request.Builder,
        url: String,
        host: String,
        requestHeaders: Map<String, String>?,
        skipHeaders: Set<String>
    ) {
        requestHeaders?.forEach { (k, v) ->
            val lower = k.lowercase()
            if (lower !in skipHeaders) {
                try {
                    val cleanVal = v.replace("\r", "").replace("\n", "")
                    reqBuilder.addHeader(k.trim(), cleanVal)
                } catch (_: Exception) {}
            }
        }
        try {
            val cookieManager = CookieManager.getInstance()
            val cookieParts = LinkedHashMap<String, String>()
            fun collectCookies(target: String) {
                val raw = cookieManager.getCookie(target) ?: return
                for (pair in raw.split(";")) {
                    val eq = pair.indexOf('=')
                    if (eq > 0) {
                        val ck = pair.substring(0, eq).trim()
                        val cv = pair.substring(eq + 1).trim()
                        if (ck.isNotEmpty() && !cookieParts.containsKey(ck)) cookieParts[ck] = cv
                    }
                }
            }
            collectCookies(url)
            val lowerHost = host.lowercase()
            if (lowerHost.endsWith(".gofile.io")) {
                collectCookies("https://gofile.io/")
            }
            if (cookieParts.isNotEmpty()) {
                reqBuilder.header("Cookie", cookieParts.entries.joinToString("; ") { "${it.key}=${it.value}" })
            }
        } catch (_: Exception) {}

        if (reqBuilder.build().header("User-Agent") == null && !defaultUserAgent.isNullOrEmpty()) {
            reqBuilder.header("User-Agent", defaultUserAgent!!)
        }
    }

    private fun executeWithDpiFallback(req: Request, host: String): Pair<okhttp3.Call, okhttp3.Response>? {
        for (attempt in 1..2) {
            try {
                val activeClient = if (attempt == 1) okHttpClient else cleanDohOkHttpClient
                val call = activeClient.newCall(req)
                val resp = call.execute()
                return call to resp
            } catch (e: Exception) {
                if (attempt == 1) {
                    dnsCache.remove(host.lowercase())
                } else {
                    Log.w("AntiBlockEngine", "Fetch failed for ${req.url}: ${e.message}")
                    return null
                }
            }
        }
        return null
    }

    /**
     * Executes an HTTP request (including POST/PUT/PATCH/DELETE payloads) via AntiBlockEngine DoH/DPI bypass
     * and returns buffered headers + body bytes for JS XHR/fetch bridging.
     */
    fun executeRawHttpRequest(
        url: String,
        method: String,
        requestHeaders: Map<String, String>?,
        bodyStr: String?,
        isBodyBase64: Boolean = false
    ): RawHttpResult? {
        try {
            val cleanMethod = method.trim().uppercase()
            if (cleanMethod !in setOf("POST", "PUT", "PATCH", "DELETE", "OPTIONS", "HEAD", "GET")) return null
            if (!url.startsWith("http://") && !url.startsWith("https://")) return null
            if (ShieldsEngine.isAdOrTracker(url)) return null

            val parsedUri = try { Uri.parse(url) } catch (_: Exception) { null } ?: return null
            val host = parsedUri.host?.lowercase()?.trimEnd('.') ?: return null
            if (isPrivateOrLoopbackHost(host) || isWhitelisted(host)) return null

            val reqBuilder = Request.Builder().url(url)
            val skipHeaders = setOf("accept-encoding", "cookie", "host", "content-length", "if-none-match", "if-modified-since")
            attachCookiesAndHeaders(reqBuilder, url, host, requestHeaders, skipHeaders)

            val contentTypeHdr = requestHeaders?.entries
                ?.firstOrNull { it.key.equals("content-type", ignoreCase = true) }?.value
                ?.replace("\r", "")?.replace("\n", "")?.trim()
            val needsBody = cleanMethod == "POST" || cleanMethod == "PUT" || cleanMethod == "PATCH" || !bodyStr.isNullOrEmpty()
            val reqBody = if (needsBody) {
                val payloadBytes = if (bodyStr == null) {
                    ByteArray(0)
                } else if (isBodyBase64) {
                    android.util.Base64.decode(bodyStr, android.util.Base64.DEFAULT)
                } else {
                    bodyStr.toByteArray(Charsets.UTF_8)
                }
                val fallbackType = if (cleanMethod == "POST" && contentTypeHdr.isNullOrBlank()) {
                    "application/x-www-form-urlencoded; charset=UTF-8"
                } else {
                    contentTypeHdr
                }
                payloadBytes.toRequestBody(fallbackType?.toMediaTypeOrNull())
            } else {
                null
            }
            reqBuilder.method(cleanMethod, reqBody)

            val executed = executeWithDpiFallback(reqBuilder.build(), host) ?: return null
            val resp = executed.second
            resp.use { r ->
                val finalReqUrl = r.request.url.toString()
                if (isIspBlockpageUrl(finalReqUrl.lowercase())) {
                    dnsCache.remove(host)
                    return null
                }
                val finalHost = r.request.url.host
                if (!finalHost.equals(host, ignoreCase = true) && isBlockedHostOrParent(host)) {
                    markHostBlocked(finalHost)
                }
                try {
                    val cookieManager = CookieManager.getInstance()
                    for (sc in r.headers("Set-Cookie")) {
                        cookieManager.setCookie(finalReqUrl, sc)
                    }
                    cookieManager.flush()
                } catch (_: Exception) {}

                val respHeaders = LinkedHashMap<String, String>()
                for (i in 0 until r.headers.size) {
                    val hName = r.headers.name(i)
                    val hVal = r.headers.value(i)
                    val lower = hName.lowercase()
                    if (lower != "set-cookie" && lower != "content-encoding" && lower != "transfer-encoding") {
                        respHeaders[hName] = hVal
                    }
                }

                val maxBytes = 8 * 1024 * 1024
                val bytes = r.body?.byteStream()?.use { inp ->
                    val out = java.io.ByteArrayOutputStream()
                    val buf = ByteArray(16384)
                    var total = 0
                    while (true) {
                        val read = inp.read(buf)
                        if (read <= 0) break
                        val allowed = minOf(read, maxBytes - total)
                        if (allowed > 0) {
                            out.write(buf, 0, allowed)
                            total += allowed
                        }
                        if (total >= maxBytes) break
                    }
                    out.toByteArray()
                } ?: ByteArray(0)

                return RawHttpResult(
                    status = r.code,
                    statusText = r.message.ifBlank { "OK" },
                    headers = respHeaders,
                    bodyBytes = bytes,
                    finalUrl = finalReqUrl
                )
            }
        } catch (e: Exception) {
            Log.w("AntiBlockEngine", "executeRawHttpRequest exception for $url: ${e.message}")
            return null
        }
    }

    fun fetchSecurely(request: WebResourceRequest): WebResourceResponse? {
        return fetchSecurely(
            url = request.url?.toString() ?: return null,
            method = request.method ?: "GET",
            requestHeaders = request.requestHeaders,
            isForMainFrame = request.isForMainFrame
        )
    }

    fun fetchSecurely(
        url: String,
        method: String = "GET",
        requestHeaders: Map<String, String>? = null,
        isForMainFrame: Boolean = true,
        forceBypass: Boolean = false
    ): WebResourceResponse? {
        try {
            // Only intercept GET requests
            if (!method.equals("GET", ignoreCase = true)) {
                return null
            }

            if (!url.startsWith("http://") && !url.startsWith("https://")) return null

            val parsedUri = try { Uri.parse(url) } catch (_: Exception) { null } ?: return null
            val host = parsedUri.host ?: return null
            if (isWhitelisted(host)) return null

            val bypassBlocked = isBlockedHostOrParent(host)
            if (!isEnabled && !bypassBlocked && !forceBypass) return null

            val reqBuilder = Request.Builder().url(url)

            // Forward request headers safely without invalid control chars or conditional cache validators (304 breaks synthetic responses)
            val skipHeaders = setOf("accept-encoding", "cookie", "host", "if-none-match", "if-modified-since")
            attachCookiesAndHeaders(reqBuilder, url, host, requestHeaders, skipHeaders)

            // Execute request with DPI-bypass first, falling back to clean DoH client if server rejects fragmented ClientHello
            val executed = executeWithDpiFallback(reqBuilder.build(), host) ?: return null
            val activeCall: okhttp3.Call? = executed.first
            val resp = executed.second
            val finalReqUrl = resp.request.url.toString()
            val finalUrl = finalReqUrl.lowercase()

            // Never feed unfollowed 3xx redirects (e.g. Location: intent://...) as empty 302 bodies to WebView
            if (resp.code in 300..399) {
                resp.close()
                return null
            }

            // If ISP redirected us to an Internet Positif sinkhole or blockpage:
            if (isIspBlockpageUrl(finalUrl)) {
                resp.close()
                dnsCache.remove(host.lowercase())
                return null
            }

            // If a main-frame request redirected across hosts (e.g. avtub.app -> www.avtub.net),
            // bounce WebView cleanly to the final URL so address bar, origin, and cookies match.
            val finalHost = resp.request.url.host
            if (isForMainFrame && !finalHost.equals(host, ignoreCase = true)) {
                if (bypassBlocked) {
                    markHostBlocked(finalHost)
                }
                try { CookieManager.getInstance().flush() } catch (_: Exception) {}
                resp.close()
                val escapedUrl = finalReqUrl.replace("\"", "&quot;")
                val jsUrl = JSONObject.quote(finalReqUrl)
                val bounceHtml = "<!doctype html><html><head><meta http-equiv=\"refresh\" content=\"0;url=$escapedUrl\"></head><body><script>window.location.replace($jsUrl);</script></body></html>"
                return createSafeWebResourceResponse(
                    "text/html",
                    "utf-8",
                    200,
                    "OK",
                    null,
                    ByteArrayInputStream(bounceHtml.toByteArray(Charsets.UTF_8))
                )
            }

            if (resp.code == 204 || resp.code == 205 || resp.code == 304) {
                resp.close()
                return createSafeWebResourceResponse(
                    "text/plain",
                    "utf-8",
                    204,
                    "No Content",
                    mapOf("Access-Control-Allow-Origin" to "*"),
                    ByteArrayInputStream(ByteArray(0))
                )
            }

            val body = resp.body
            if (body == null) {
                resp.close()
                return null
            }

            val contentType = resp.header("Content-Type") ?: "text/html"
            val rawMime = contentType.split(";").first().trim().ifEmpty { "text/html" }
            val cleanLowerUrl = url.lowercase().substringBefore("?").substringBefore("#")
            val mimeType = when {
                cleanLowerUrl.endsWith(".m3u8") -> "application/vnd.apple.mpegurl"
                cleanLowerUrl.endsWith(".mpd") -> "application/dash+xml"
                rawMime.equals("video", ignoreCase = true) -> "video/mp4"
                else -> rawMime
            }
            val charset = if (contentType.contains("charset=", ignoreCase = true)) {
                contentType.substringAfter("charset=").substringBefore(";").trim().replace("\"", "").ifEmpty { "utf-8" }
            } else {
                "utf-8"
            }

            // Check if this response is actually a downloadable file
            val isAsset = DownloadManagerHelper.isWebAsset(url, null, mimeType)
            if (!isAsset) {
                val contentDisposition = resp.header("Content-Disposition")
                val isAttachment = contentDisposition?.contains("attachment", ignoreCase = true) == true
                val cleanUrl = url.substringBefore("?").substringBefore("#").lowercase()
                val urlExt = cleanUrl.substringAfterLast(".", "")

                val downloadExtensions = setOf(
                    "apk", "xapk", "apks", "zip", "rar", "7z", "tar", "gz", "bz2", "xz",
                    "bin", "iso", "img", "exe", "dmg", "msi",
                    "pdf", "docx", "xlsx", "pptx", "torrent"
                )
                val archiveMimeTypes = setOf(
                    "application/vnd.android.package-archive",
                    "application/zip", "application/x-zip", "application/x-zip-compressed",
                    "application/x-rar", "application/x-rar-compressed",
                    "application/x-7z-compressed",
                    "application/x-tar", "application/x-gzip", "application/x-bzip2"
                )

                val cdFilename = contentDisposition?.substringAfter("filename=", "")
                    ?.substringBefore(";")
                    ?.replace("\"", "")?.trim()?.lowercase() ?: ""
                val cdExt = cdFilename.substringAfterLast(".", "")
                val isCdAsset = cdExt in DownloadManagerHelper.webAssetExtensions

                val mediaExtensions = setOf(
                    "mp4", "mkv", "webm", "mov", "avi", "flv", "m4v", "ts", "m4s", "m3u8", "mpd",
                    "mp3", "aac", "ogg", "opus", "wav", "flac"
                )
                val isRangeOrPartial = resp.code == 206 ||
                    requestHeaders?.keys?.any { it.equals("range", ignoreCase = true) } == true
                val isVideoMime = mimeType.startsWith("video/") || mimeType.startsWith("audio/") || mimeType.contains("mpegurl")
                val isSubresourceMedia = !isForMainFrame && (cdExt in mediaExtensions || urlExt in mediaExtensions)
                val shouldDownload = !isCdAsset && !isVideoMime && !isRangeOrPartial && !isSubresourceMedia && (
                    (isAttachment && (cdExt in downloadExtensions || cdFilename.isNotEmpty())) ||
                    (isForMainFrame && (urlExt in downloadExtensions || mimeType in archiveMimeTypes)) ||
                    (mimeType == "application/vnd.android.package-archive")
                )

                if (shouldDownload) {
                    MainActivity.activeInstance?.let { act ->
                        val referer = requestHeaders?.get("Referer") ?: act.getActiveTabUrl()
                        val cdFn = resolveFallbackFilename(url, contentDisposition, mimeType)
                        act.runOnUiThread {
                            act.confirmAndDownloadFromWeb(
                                url = url,
                                userAgent = requestHeaders?.get("User-Agent") ?: defaultUserAgent,
                                contentDisposition = contentDisposition,
                                mimeType = mimeType,
                                referer = referer,
                                displayFilename = cdFn
                            )
                        }
                    }
                    resp.close()
                    return WebResourceResponse("text/plain", "utf-8", ByteArrayInputStream(ByteArray(0)))
                }
            }

            // Sync Set-Cookie back to CookieManager (avoid blocking disk flush on hot IO threads)
            try {
                val cookieManager = CookieManager.getInstance()
                val setCookies = resp.headers("Set-Cookie")
                for (sc in setCookies) {
                    cookieManager.setCookie(finalReqUrl, sc)
                }
            } catch (_: Exception) {}

            val isMediaOrPlaylistMime = mimeType.equals("video", ignoreCase = true) ||
                mimeType.startsWith("video/") || mimeType.startsWith("audio/") ||
                mimeType.contains("mpegurl") || mimeType.contains("dash+xml") ||
                mimeType == "application/octet-stream" ||
                cleanLowerUrl.endsWith(".m3u8") || cleanLowerUrl.endsWith(".mpd") ||
                cleanLowerUrl.endsWith(".ts") || cleanLowerUrl.endsWith(".m4s") ||
                cleanLowerUrl.endsWith(".mp4") || cleanLowerUrl.endsWith(".mkv") ||
                cleanLowerUrl.contains("overfetch.video") ||
                resp.code == 206
            val hasContentEncoding = !resp.header("Content-Encoding").isNullOrBlank()
            val responseHeaders = mutableMapOf<String, String>()
            for (i in 0 until resp.headers.size) {
                val name = resp.headers.name(i)
                val value = resp.headers.value(i)
                val lower = name.lowercase()
                if (lower != "content-encoding" &&
                    (!hasContentEncoding || lower != "content-length") &&
                    lower != "transfer-encoding" && lower != "connection" &&
                    lower != "content-security-policy" && lower != "content-security-policy-report-only" &&
                    lower != "x-frame-options" && lower != "strict-transport-security" &&
                    lower != "alt-svc" &&
                    (!isMediaOrPlaylistMime || (lower != "cache-control" && lower != "pragma" && lower != "x-content-type-options")) &&
                    !name.isNullOrBlank() && !value.isNullOrBlank()) {
                    responseHeaders[name] = value
                }
            }
            if (isMediaOrPlaylistMime && resp.headers("Set-Cookie").isEmpty()) {
                responseHeaders["Cache-Control"] = "public, max-age=300"
            }
            if ((resp.code == 206 || isMediaOrPlaylistMime) &&
                !responseHeaders.keys.any { it.equals("accept-ranges", true) }
            ) {
                responseHeaders["Accept-Ranges"] = "bytes"
            }
            val hasOriginHeader = requestHeaders?.keys?.any { it.equals("origin", true) } == true
            if (isMediaOrPlaylistMime || (!isForMainFrame && hasOriginHeader)) {
                if (!responseHeaders.keys.any { it.equals("access-control-allow-origin", true) }) {
                    val reqOrigin = requestHeaders?.entries?.firstOrNull { it.key.equals("origin", true) }?.value
                    if (!reqOrigin.isNullOrBlank()) {
                        responseHeaders["Access-Control-Allow-Origin"] = reqOrigin
                        responseHeaders["Access-Control-Allow-Credentials"] = "true"
                    } else {
                        responseHeaders["Access-Control-Allow-Origin"] = "*"
                    }
                }
                if (!responseHeaders.keys.any { it.equals("access-control-expose-headers", true) }) {
                    responseHeaders["Access-Control-Expose-Headers"] = "Content-Length, Content-Range"
                }
            }

            val callToCancel = activeCall
            val stream = object : java.io.FilterInputStream(java.io.BufferedInputStream(body.byteStream(), 65536)) {
                override fun close() {
                    try {
                        callToCancel?.cancel()
                    } catch (_: Exception) {}
                    try {
                        super.close()
                    } finally {
                        try { resp.close() } catch (_: Exception) {}
                    }
                }
            }

            val isBinaryMedia = isMediaOrPlaylistMime &&
                !mimeType.contains("mpegurl", ignoreCase = true) &&
                !mimeType.contains("dash+xml", ignoreCase = true)
            val responseEncoding = if (isBinaryMedia) null else charset
            val reasonPhrase = resp.message.ifBlank { if (resp.code == 206) "Partial Content" else "OK" }

            return createSafeWebResourceResponse(
                mimeType,
                responseEncoding,
                resp.code,
                reasonPhrase,
                responseHeaders,
                stream
            )
        } catch (e: Exception) {
            Log.w("AntiBlockEngine", "fetchSecurely exception for $url: ${e.message}")
            return null
        }
    }

    private fun resolveFallbackFilename(url: String, cd: String?, mime: String?): String {
        return DownloadManagerHelper.resolveFilename(url, cd, mime)
    }
}
