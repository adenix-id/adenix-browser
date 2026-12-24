package biz.adenix.browser

import android.content.Context
import android.content.SharedPreferences
import android.net.Uri
import java.io.BufferedReader
import java.io.InputStreamReader
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong

object ShieldsEngine {
    private val blockedDomains = ConcurrentHashMap.newKeySet<String>()
    val blockedCount = AtomicInteger(0)
    val cumulativeBlocked = AtomicLong(0)
    var isEnabled: Boolean = true
        private set
    private var prefs: SharedPreferences? = null

    // High-confidence ad network and aggressive popunder keyword signatures
    private val adKeywords = listOf(
        "adsterra", "monetag", "propellerads", "onclickads", "onclickalgo", "onclickperformance",
        "onclkds", "onclickmax", "popads", "popcash", "popmyads", "popunder", "highcpm",
        "effectivecpm", "alwingulla", "exdynsrv", "exosrv", "hilltopads", "clickadu",
        "directrev", "trafficstars", "yelloads", "shorte.st", "linkvertise", "adtrue",
        "admaven", "yllix", "adxadserv", "juicyads", "exoclick", "adcash", "revenuehits",
        "infolinks", "bidvertiser", "doubleclick", "pagead2", "googlesyndication",
        "googleadservices", "adservice.google", "ragtagscanella", "invol.co", "accesstrade",
        "wpadmngr", "metricswpsh", "nawpush", "ntvpwpush", "tubecup", "capndr", "korlumo",
        "zog.link", "famulusgirshes", "infrapu.sh", "betweendigital", "gstcpx", "galaksion",
        "propu.sh", "bidgear", "richaudience", "adnxs", "appnexus", "criteo", "taboola",
        "outbrain", "mgid", "adskeeper", "rubiconproject", "pubmatic", "smartadserver",
        "adroll", "revcontent", "bet365", "1xbet", "parimatch", "melbet",
        "dafabet", "mobicow", "airpush", "leadbolt", "startapp", "appnext", "histats",
        "trafficjunky", "trafficfactory", "plugrush", "runative", "hdbtop",
        "dodgyfactoidprecut", "acclaimedbread", "chubbyexemplaryhardiness", "sangleygunsman",
        "creativecdn", "ad-delivery", "deliveryad", "stripchat", "chaturbate", "bongacams",
        "camsoda", "cam4", "livejasmin", "jerkmate", "hooligart", "coomeet", "fleshlight",
        "sbobet", "slot88", "judionline", "gacor", "pragmatic", "maxwin", "zeus88",
        "tsyndicate", "magsrv", "realsrv", "acscdn", "rtmark", "pushame", "notifpush",
        "adbro", "innity", "admixer", "sharethrough", "teads", "triplelift", "casalemedia",
        "indexexchange", "openx.net", "sovrn", "33across", "yieldmo", "gumgum", "kargo",
        "undertone", "connatix", "primis", "aniview", "vdo.ai", "ezoic", "mediavine",
        "freestar", "nitropay", "playwire", "setupad", "adpushup", "monetizemore",
        "doubleverify", "moatads", "integralads", "adform", "adsrvr", "demdex", "omtrdc",
        "krxd", "bluekai", "applovin", "adcolony", "inmobi", "ironsrc", "vungle",
        "unityads", "pangle", "mintegral", "chartboost", "tapjoy", "fyber", "strpst",
        "xlviirdr", "qureka", "gamezop", "atmequiz", "clickaider", "onclickmega",
        "ero-advertising", "adspyglass", "purpleads", "tzegilo", "lospollos",
        "whos.amung.us", "richinfo", "togel", "2mdn.net", "innovid.com",
        "serving-sys.com", "flashtalking", "tidaltv", "clovepavedditch",
        "bauval.org", "decafeligiblyhad", "morphify.net",
        "betteradsystem", "d2kk0o3fr7ed01", "t2m.io", "joiboy.ink", "zen188",
        "adsco.re", "rtmark.net",
        "sflink.ink", "100proa", "tempatsucii", "ombak789", "tajir.la",
        "kaya303", "lgopro", "lgomax", "holy789",
        "llvpn.com", "chestgoingpunch", "holahupa", "juicyads", "jads.co", "savetub.com",
        "asukabeh.my.id", "cdn.bmbg.web.id", "boodka.org", "uplcm.com", "asiafilm.org",
        "canelasipid.com", "zxclan.com", "hhmop.cloud", "m.teknolur.eu.org", "testing.brainlycom.eu.org",
        "tybacogytygogi", "chaseherbalpasty", "btbcampus.org"
    )

    fun setEnabled(enabled: Boolean) {
        isEnabled = enabled
        prefs?.edit()?.putBoolean("shields_enabled", enabled)?.apply()
    }

    fun init(context: Context) {
        prefs = context.getSharedPreferences(ProfileManager.getShieldsPrefsName(context), Context.MODE_PRIVATE)
        isEnabled = prefs?.getBoolean("shields_enabled", true) ?: true
        cumulativeBlocked.set(prefs?.getLong("cumulative_blocked", 1420L) ?: 1420L)

        Thread {
            try {
                context.assets.open("adblock_hosts.txt").use { inputStream ->
                    BufferedReader(InputStreamReader(inputStream)).use { reader ->
                        var line: String?
                        while (reader.readLine().also { line = it } != null) {
                            val trimmed = line?.trim() ?: continue
                            if (trimmed.isEmpty() || trimmed.startsWith("#") || trimmed.startsWith("!")) continue
                            
                            // Support hosts format: 0.0.0.0 domain.com or 127.0.0.1 domain.com
                            val parts = trimmed.split(Regex("\\s+"))
                            val domain = if (parts.size >= 2 && (parts[0] == "0.0.0.0" || parts[0] == "127.0.0.1")) {
                                parts[1].lowercase()
                            } else {
                                parts[0].lowercase()
                            }
                            if (domain.isNotEmpty()) {
                                blockedDomains.add(domain)
                            }
                        }
                    }
                }
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }.start()
    }

    fun onBlock() {
        blockedCount.incrementAndGet()
        val c = cumulativeBlocked.incrementAndGet()
        if (c % 5L == 0L) {
            prefs?.edit()?.putLong("cumulative_blocked", c)?.apply()
        }
    }

    fun getCumulativeBlocked(): Long = cumulativeBlocked.get()

    fun getBlockedFormatted(): String {
        val count = cumulativeBlocked.get()
        return when {
            count >= 1_000_000 -> String.format(Locale.US, "%.1fM", count / 1_000_000.0)
            count >= 1_000 -> String.format(Locale.US, "%.1fK", count / 1_000.0)
            else -> count.toString()
        }
    }

    fun getDataSavedFormatted(): String {
        val bytes = cumulativeBlocked.get() * 55 * 1024L
        return when {
            bytes >= 1_000_000_000 -> String.format(Locale.US, "%.2f GB", bytes / 1_000_000_000.0)
            bytes >= 1_000_000 -> String.format(Locale.US, "%.1f MB", bytes / 1_000_000.0)
            else -> String.format(Locale.US, "%.0f KB", bytes / 1024.0)
        }
    }

    fun getTimeSavedFormatted(): String {
        val seconds = (cumulativeBlocked.get() * 0.05).toLong()
        return when {
            seconds >= 3600 -> "${seconds / 3600}h"
            seconds >= 60 -> "${seconds / 60}m"
            else -> "${seconds}s"
        }
    }

    fun isAdOrTracker(url: String): Boolean {
        if (!isEnabled) return false
        val uri = try {
            Uri.parse(url)
        } catch (_: Exception) {
            return false
        }
        val host = uri.host?.lowercase() ?: return false
        val lowerUrl = url.lowercase()

        // Bypass critical authentication, security, captcha handshakes, and first-party identity endpoints
        val isGoogleAdOrTracker = host.contains("googleads") || host.contains("pagead") ||
                                  host.contains("adservice") || host.contains("analytics") ||
                                  host.contains("googletagmanager") || host.contains("fundingchoices") ||
                                  lowerUrl.contains("/pagead/") || lowerUrl.contains("/aclk") ||
                                  lowerUrl.contains("/ads/") || lowerUrl.contains("/pcs/activeview")
        val isAuthOrSecurity = host.endsWith(".x.com") || host == "x.com" ||
                              host.endsWith(".twitter.com") || host == "twitter.com" ||
                              host.endsWith("t.co") || host.endsWith("twimg.com") ||
                              host == "chatgpt.com" || host.endsWith(".chatgpt.com") ||
                              host == "chatgpt.site" || host.endsWith(".chatgpt.site") ||
                              host == "openai.com" || host.endsWith(".openai.com") ||
                              host == "oaistatic.com" || host.endsWith(".oaistatic.com") ||
                              host == "oaiusercontent.com" || host.endsWith(".oaiusercontent.com") ||
                              host == "challenges.cloudflare.com" || host.endsWith(".challenges.cloudflare.com") ||
                              host == "auth0.com" || host.endsWith(".auth0.com") ||
                              host == "stripe.com" || host.endsWith(".stripe.com") ||
                              host.contains("arkoselabs.com") || host.contains("funcaptcha.com") ||
                              host.contains("recaptcha.net") || host.contains("hcaptcha.com") ||
                              host == "accounts.google.com" || host.endsWith(".accounts.google.com") ||
                              host == "search.app.goo.gl" || host == "lens.google" || host.endsWith(".lens.google") ||
                              (host.endsWith("google.com") && !isGoogleAdOrTracker) ||
                              (host.endsWith("gstatic.com") && !isGoogleAdOrTracker) ||
                              (host.endsWith("googleapis.com") && !isGoogleAdOrTracker)
        if (isAuthOrSecurity && !host.contains("ads-twitter.com")) {
            return false
        }

        // 0. Explicit YouTube Ad Endpoints, Google Ads, and Video Ad Streams
        val isGoogleOwnedHost = host.contains("google.") || host.contains("gstatic.") || host.contains("googleapis.")
        if (host.contains("youtube.com") || host.contains("googlevideo.com") ||
            host.contains("doubleclick.net") || host.contains("googleadservices.com") ||
            host.contains("googlesyndication.com") || host.contains("adservice.google") ||
            host.contains("2mdn.net") || (isGoogleOwnedHost && isGoogleAdOrTracker)) {
            if (host.contains("googleadservices.com") || host.contains("doubleclick.net") ||
                host.contains("googlesyndication.com") || host.contains("googleads") ||
                host.contains("adservice.google") || host.contains("2mdn.net") ||
                host.contains("fundingchoices") || host.contains("pagead")) {
                onBlock()
                return true
            }
            if (lowerUrl.contains("/api/stats/ads") || lowerUrl.contains("/pagead/") ||
                lowerUrl.contains("/ptracking") || lowerUrl.contains("/youtubei/v1/player/ad_break") ||
                lowerUrl.contains("/get_midroll_info") || lowerUrl.contains("adformat=") ||
                lowerUrl.contains("&ad_type=") || lowerUrl.contains("&ad_cpn=") ||
                lowerUrl.contains("&oad=") || lowerUrl.contains("?oad=") ||
                lowerUrl.contains("/ad_data_204") ||
                lowerUrl.contains("/ad_status") || lowerUrl.contains("/api/stats/qoe?adformat=") ||
                lowerUrl.contains("/pcs/activeview") || lowerUrl.contains("/aclk") || host.contains("doubleclick")) {
                onBlock()
                return true
            }
            // Allow genuine YouTube / googlevideo playback and UI endpoints through without keyword/DGA false positives
            if (host.endsWith("googlevideo.com") || host.endsWith("youtube.com") || host.endsWith("ytimg.com")) {
                return false
            }
        }

        // 1. Keyword heuristic match on host
        for (kw in adKeywords) {
            if (host.contains(kw)) {
                onBlock()
                return true
            }
        }

        // 2. Direct host match in filter list
        if (blockedDomains.contains(host)) {
            onBlock()
            return true
        }

        // 3. Parent domain match (e.g. ads.example.com -> example.com)
        val parts = host.split(".")
        if (parts.size > 2) {
            for (i in 1 until parts.size - 1) {
                val parent = parts.subList(i, parts.size).joinToString(".")
                if (blockedDomains.contains(parent)) {
                    onBlock()
                    return true
                }
            }
        }

        // 4. Popunder / redirect path signatures
        if (lowerUrl.contains("/popunder") || lowerUrl.contains("/ads/serve") || lowerUrl.contains("ad_network=") ||
            lowerUrl.contains("/dev.bak.js") || lowerUrl.contains("/rck1p1rmq0zj04") || lowerUrl.contains("ragtagscanella") ||
            lowerUrl.contains("wpadmngr") || lowerUrl.contains("metricswpsh") || lowerUrl.contains("famulusgirshes") ||
            lowerUrl.contains("s.shopee.co.id") || lowerUrl.contains("spf.shopee.co.id") || lowerUrl.contains("shope.ee") || lowerUrl.contains("invol.co") ||
            lowerUrl.contains("accesstrade.co.id") || lowerUrl.contains("admanager.js") || lowerUrl.contains("admanager.m.js") ||
            lowerUrl.contains("/aclck") || lowerUrl.contains("openfpcdn.io") || lowerUrl.contains("fingerprintjs") ||
            lowerUrl.contains("/bn.js") || lowerUrl.contains("/on.js") || lowerUrl.contains("/api/v1/direct/") ||
            lowerUrl.contains("acclaimedbread") || lowerUrl.contains("dodgyfactoid") || lowerUrl.contains("hdbtop") ||
            lowerUrl.contains("chubbyexemplary") || lowerUrl.contains("sangleygunsman") || lowerUrl.contains("runative") ||
            lowerUrl.contains("betteradsystem") || lowerUrl.contains("fstar-rating.min.js") || lowerUrl.contains("gical.min.css") ||
            lowerUrl.contains("rebrand.ly/iklan") || lowerUrl.contains("llvpn.com/tag") || lowerUrl.contains("poweredby.jads.co") ||
            lowerUrl.contains("disable-devtool") || lowerUrl.contains("/p/pop/direct") || lowerUrl.contains("/sw-pngts.js") ||
            lowerUrl.contains("/lv/esnk/") || lowerUrl.contains("/sdk/v1/dd.p.js") ||
            lowerUrl.contains("/sdk/v1/video.instant.message") || lowerUrl.contains("video.instant.message.js")) {
            onBlock()
            return true
        }

        // 5. DGA (Domain Generation Algorithm) ad network detection
        // Matches e.g. 10-char-hex.10-char-hex.com or 32-hex MD5 script URLs (exclude legitimate services)
        if (!host.contains("youtube.com") && !host.contains("google.com") && !host.contains("ytimg.com") && !host.contains("googlevideo.com")) {
            if (dgaHostRegex.matches(host) || dgaScriptRegex.containsMatchIn(lowerUrl)) {
                onBlock()
                return true
            }
        }

        return false
    }

    private val dgaHostRegex = Regex("^[a-f0-9]{8,16}\\.[a-f0-9]{8,16}\\.[a-z]{2,4}$", RegexOption.IGNORE_CASE)
    private val dgaScriptRegex = Regex("/[a-f0-9]{32}\\.js", RegexOption.IGNORE_CASE)

    /**
     * Returns true when a navigation intent/app link belongs to Google itself (e.g. Google Lens camera button
     * on google.com redirecting via search.app.goo.gl or googleapp://lens).
     */
    fun isGoogleOfficialIntent(targetUrl: String, currentHost: String? = null): Boolean {
        val lower = targetUrl.lowercase()
        val cHost = (currentHost ?: "").lowercase()
        val hasAdOrEcommerce = lower.contains("shopee") || lower.contains("lazada") ||
            lower.contains("tokopedia") || lower.contains("flipkart") ||
            lower.contains("ad_network") || lower.contains("affiliate")
        if (hasAdOrEcommerce) return false

        val isFromGoogle = cHost == "google.com" || cHost.endsWith(".google.com") ||
            cHost.contains(".google.co.") || cHost == "search.app.goo.gl" || cHost == "goo.gl" ||
            cHost == "lens.google" || cHost.endsWith(".lens.google")
        if (!isFromGoogle) return false

        val hasForeignPackage = lower.contains("package=") &&
            !lower.contains("package=com.google.android.gms") &&
            !lower.contains("package=com.google.android.googlequicksearchbox") &&
            !lower.contains("package=com.google.ar.lens")
        if (hasForeignPackage) return false

        return lower.startsWith("googleapp://") ||
            lower.startsWith("google.lens://") ||
            lower.startsWith("intent://search.app.goo.gl/") ||
            lower.contains("package=com.google.android.gms") ||
            lower.contains("package=com.google.android.googlequicksearchbox") ||
            lower.contains("package=com.google.ar.lens")
    }

    /**
     * Checks if a navigation URL is an unsolicited affiliate, shopping redirect, or app hijack (e.g. Shopee, Lazada, Flipkart)
     * initiated from third-party streaming/web pages.
     */
    fun isAffiliateOrAppHijack(targetUrl: String, currentHost: String? = null): Boolean {
        if (!isEnabled) return false
        if (isGoogleOfficialIntent(targetUrl, currentHost)) return false
        val lower = targetUrl.lowercase()
        val cHost = (currentHost ?: "").lowercase()

        // 1. External App Intent / Market hijacking
        if (lower.startsWith("intent://") || lower.startsWith("market://")) {
            if (lower.contains("shopee") || lower.contains("lazada") || lower.contains("tokopedia") ||
                lower.contains("flipkart") || lower.contains("play.google.com") ||
                lower.contains("package=com.shopee") || lower.contains("package=com.lazada") ||
                lower.contains("package=com.tokopedia") || lower.contains("package=com.flipkart") ||
                lower.contains("ad_network") || lower.contains("affiliate")) {
                onBlock()
                return true
            }
        }

        // 2. Direct custom app schemes
        if (lower.startsWith("shopee://") || lower.startsWith("lazada://") || lower.startsWith("tokopedia://") || lower.startsWith("flipkart://")) {
            if (!cHost.contains("shopee") && !cHost.contains("lazada") && !cHost.contains("tokopedia") && !cHost.contains("flipkart")) {
                onBlock()
                return true
            }
        }

        // 3. E-commerce affiliate redirect URLs coming from streaming/video sites
        if (lower.contains("s.shopee.co.id") || lower.contains("spf.shopee.co.id") || lower.contains("shope.ee") ||
            lower.contains("invol.co") || lower.contains("accesstrade.co.id") ||
            lower.contains("s.click.aliexpress.com") || lower.contains("tokopedia.link") ||
            lower.contains("vt.tokopedia.com") || lower.contains("clovepavedditch") ||
            lower.contains("c.lazada.co.id") || lower.contains("flipkart.com") ||
            lower.contains("wpadmngr") || lower.contains("metricswpsh") || lower.contains("famulusgirshes")) {
            if (!cHost.contains("shopee") && !cHost.contains("lazada") && !cHost.contains("tokopedia") && !cHost.contains("aliexpress") && !cHost.contains("flipkart")) {
                onBlock()
                return true
            }
        }

        return false
    }
}

