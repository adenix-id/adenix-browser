package biz.adenix.browser

import android.app.PictureInPictureParams
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.net.Uri
import android.net.http.SslError
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Rational
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import androidx.annotation.OptIn
import androidx.core.view.GestureDetectorCompat
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.MimeTypes
import androidx.media3.common.PlaybackException
import androidx.media3.common.PlaybackParameters
import androidx.media3.common.Player
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.okhttp.OkHttpDataSource
import androidx.media3.exoplayer.DefaultLoadControl
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.SeekParameters
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory
import androidx.media3.ui.AspectRatioFrameLayout
import androidx.media3.ui.PlayerView
import android.webkit.CookieManager
import android.webkit.RenderProcessGoneDetail
import android.webkit.SslErrorHandler
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.ProgressBar
import android.widget.SeekBar
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.webkit.WebSettingsCompat
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import okhttp3.OkHttpClient
import okhttp3.Request
import java.util.concurrent.TimeUnit
import org.json.JSONObject
import java.util.Locale

class VideoPlayerActivity : AppCompatActivity() {

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleHelper.applyLocale(newBase))
    }

    companion object {
        const val EXTRA_VIDEO_URL = "extra_video_url"
        const val EXTRA_TITLE = "extra_title"
        const val EXTRA_PAGE_URL = "extra_page_url"
        const val EXTRA_IS_PRIVATE = "extra_is_private"
        const val EXTRA_REFERER = "extra_referer"
        const val EXTRA_USER_AGENT = "extra_user_agent"
        const val EXTRA_COOKIE_HEADER = "extra_cookie_header"

        fun start(
            context: Context,
            videoUrl: String,
            title: String? = null,
            pageUrl: String? = null,
            isPrivate: Boolean = false,
            referer: String? = null,
            userAgent: String? = null,
            cookieHeader: String? = null
        ) {
            val intent = Intent(context, VideoPlayerActivity::class.java).apply {
                putExtra(EXTRA_VIDEO_URL, videoUrl)
                putExtra(EXTRA_TITLE, title)
                putExtra(EXTRA_PAGE_URL, pageUrl)
                putExtra(EXTRA_IS_PRIVATE, isPrivate)
                if (!referer.isNullOrBlank()) putExtra(EXTRA_REFERER, referer)
                if (!userAgent.isNullOrBlank()) putExtra(EXTRA_USER_AGENT, userAgent)
                if (!cookieHeader.isNullOrBlank()) putExtra(EXTRA_COOKIE_HEADER, cookieHeader)
            }
            context.startActivity(intent)
        }
    }

    private lateinit var playerRoot: FrameLayout
    private lateinit var playerView: PlayerView
    private lateinit var fallbackWebView: WebView
    private lateinit var bufferingProgress: ProgressBar
    private lateinit var controlsOverlay: FrameLayout
    private lateinit var btnBack: ImageView
    private lateinit var tvVideoTitle: TextView
    private lateinit var btnLock: ImageView
    private lateinit var btnPip: ImageView
    private lateinit var btnRotateScreen: ImageView
    private lateinit var btnDownload: ImageView
    private lateinit var btnRewind10: ImageView
    private lateinit var btnPlayPause: ImageView
    private lateinit var btnForward10: ImageView
    private lateinit var tvCurrentTime: TextView
    private lateinit var seekBar: SeekBar
    private lateinit var tvDuration: TextView
    private lateinit var btnSpeed: TextView
    private lateinit var btnAspectRatio: TextView
    private lateinit var btnUnlock: ImageView

    private var videoUrl: String = ""
    private var videoTitle: String = ""
    private var pageUrl: String? = null
    private var isPrivateSession: Boolean = false
    private var intentReferer: String? = null
    private var intentUserAgent: String? = null
    private var intentCookieHeader: String? = null

    private var exoPlayer: ExoPlayer? = null
    private var isUsingFallbackWeb: Boolean = false
    private var isUserSeeking: Boolean = false
    private var isLocked: Boolean = false
    private var speedIndex: Int = 1 // 0=0.75, 1=1.0, 2=1.25, 3=1.5, 4=2.0
    private val speeds = floatArrayOf(0.75f, 1.0f, 1.25f, 1.5f, 2.0f)
    private val speedLabels = arrayOf("⚡ 0.75x", "⚡ 1.0x", "⚡ 1.25x", "⚡ 1.5x", "⚡ 2.0x")
    @Volatile
    private var isWebModalActive: Boolean = false
    @Volatile
    private var capturedStreamUrl: String? = null
    @Volatile
    private var autoPromotedFromWeb: Boolean = false
    private val failedDirectUrls = java.util.Collections.synchronizedSet(HashSet<String>())
    private var aspectMode: Int = 0 // 0=FIT, 1=FILL, 2=16:9
    private var isBridgeAdded: Boolean = false

    private var gestureDetector: GestureDetectorCompat? = null
    private var resumePositionMs: Long = 0L
    private var hasAutoResumed: Boolean = false
    private var hasAttemptedReResolve: Boolean = false
    private var hasAttemptedHtml5ReResolve: Boolean = false
    private var hasTriedCleanWebFallback: Boolean = false
    private var initialInputUrl: String = ""
    private var lastSavedTimeMs: Long = 0L
    private var currentPlayPositionMs: Long = 0L
    private var currentDurationMs: Long = 0L

    private fun getCleanUserAgent(): String {
        val explicit = intentUserAgent?.takeIf { it.isNotBlank() }
        val base = explicit ?: AntiBlockEngine.defaultUserAgent ?: try {
            WebSettings.getDefaultUserAgent(this)
        } catch (_: Exception) {
            "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Mobile Safari/537.36"
        }
        var cleaned = base.replace("; wv", "").replace(Regex("Version/[0-9.]+\\s+"), "")
        val mChrome = Regex("Chrome/(\\d+)").find(cleaned)
        val major = mChrome?.groupValues?.getOrNull(1)?.toIntOrNull() ?: 126
        if (major < 124) {
            cleaned = cleaned.replace(Regex("Chrome/[0-9.]+"), "Chrome/126.0.0.0")
        }
        return cleaned
    }

    private val httpClient: OkHttpClient
        get() = AntiBlockEngine.getClient().newBuilder()
            .connectTimeout(12, TimeUnit.SECONDS)
            .readTimeout(20, TimeUnit.SECONDS)
            .build()

    inner class AdenixPlayerBridge {
        @android.webkit.JavascriptInterface
        fun getResumePosition(): Double {
            return if (resumePositionMs > 0) resumePositionMs / 1000.0 else 0.0
        }

        @android.webkit.JavascriptInterface
        fun onHtml5Error() {
            runOnUiThread {
                if (isFinishing || isDestroyed) return@runOnUiThread
                val fallbackTarget = initialInputUrl.ifBlank { pageUrl ?: videoUrl }
                if (!hasAttemptedHtml5ReResolve && !pageUrl.isNullOrBlank()) {
                    hasAttemptedHtml5ReResolve = true
                    bufferingProgress.visibility = View.VISIBLE
                    VideoResolverHelper.resolvePlayableAsync(pageUrl!!, pageUrl, getCleanUserAgent()) { freshUrl, _, isDirect ->
                        if (!isFinishing && freshUrl.isNotBlank() && freshUrl != videoUrl && isDirect) {
                            videoUrl = freshUrl
                            startDirectPlayback(freshUrl)
                        } else if (!isFinishing && !hasTriedCleanWebFallback) {
                            hasTriedCleanWebFallback = true
                            if (fallbackTarget.startsWith("http://") || fallbackTarget.startsWith("https://")) {
                                playViaCleanWeb(fallbackTarget)
                            }
                        }
                    }
                    return@runOnUiThread
                }
                if (!hasTriedCleanWebFallback) {
                    val isHubPage = fallbackTarget.contains("gofile.io/d/", ignoreCase = true) ||
                        ((fallbackTarget.contains("provider-removed.", ignoreCase = true) || fallbackTarget.contains("animesail", ignoreCase = true)) &&
                            !fallbackTarget.contains("/utils/player/"))
                    if (isHubPage && VideoResolverHelper.isDirectMediaStream(videoUrl)) {
                        bufferingProgress.visibility = View.GONE
                        Toast.makeText(this@VideoPlayerActivity, "⚠️ Pemutar tidak dapat memutar stream ini. Coba resolusi/server lain.", Toast.LENGTH_LONG).show()
                        return@runOnUiThread
                    }
                    hasTriedCleanWebFallback = true
                    if (fallbackTarget.startsWith("http://") || fallbackTarget.startsWith("https://")) {
                        playViaCleanWeb(fallbackTarget)
                    }
                }
            }
        }

        @android.webkit.JavascriptInterface
        fun onWebModalVisible(visible: Boolean) {
            runOnUiThread {
                if (isWebModalActive == visible) return@runOnUiThread
                isWebModalActive = visible
                if (visible) {
                    hideControlsHandler.removeCallbacks(hideControlsRunnable)
                    controlsOverlay.visibility = View.GONE
                    bufferingProgress.visibility = View.GONE
                } else {
                    scheduleControlsHide()
                }
            }
        }

        @android.webkit.JavascriptInterface
        fun onPlaybackState(currentTime: Double, duration: Double, isPlaying: Boolean) {
            runOnUiThread {
                if (isUserSeeking) return@runOnUiThread
                val curMs = if (currentTime.isFinite() && !currentTime.isNaN() && currentTime > 0) (currentTime * 1000).toLong() else 0L
                val durMs = if (duration.isFinite() && !duration.isNaN() && duration > 0 && duration < 86400) (duration * 1000).toLong() else 0L

                currentPlayPositionMs = curMs
                if (durMs > 0) currentDurationMs = durMs

                tvCurrentTime.text = formatTime(curMs)
                if (currentDurationMs > 0) {
                    tvDuration.text = formatTime(currentDurationMs)
                    val progress = ((curMs.toFloat() / currentDurationMs.toFloat()) * 1000).toInt().coerceIn(0, 1000)
                    seekBar.progress = progress
                }
                btnPlayPause.setImageResource(if (isPlaying) R.drawable.ic_pause else R.drawable.ic_play)
                if (curMs > 0 || isPlaying) bufferingProgress.visibility = View.GONE

                // Cloudstream-style auto-resume on first playback detected
                if (resumePositionMs > 3000 && !hasAutoResumed) {
                    if (curMs >= (resumePositionMs - 4000) && curMs <= (resumePositionMs + 4000)) {
                        hasAutoResumed = true
                        Toast.makeText(this@VideoPlayerActivity, "▶️ Melanjutkan dari ${formatTime(resumePositionMs)}", Toast.LENGTH_SHORT).show()
                        resumePositionMs = 0L
                    } else {
                        val seekSec = resumePositionMs / 1000.0
                        fallbackWebView.evaluateJavascript(
                            """
                            (function() {
                                try { if (typeof jwplayer === 'function' && jwplayer().seek) jwplayer().seek($seekSec); } catch(_) {}
                                try {
                                    var v = document.querySelector('video');
                                    if (v && (v.readyState >= 1 || (v.duration && isFinite(v.duration)))) {
                                        v.currentTime = $seekSec;
                                    }
                                } catch(_) {}
                                try {
                                    var ifrs = document.querySelectorAll('iframe');
                                    for (var i = 0; i < ifrs.length; i++) {
                                        if (ifrs[i].contentWindow) {
                                            ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'seek', pos: $seekSec }, '*');
                                            ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: 'seekTo', args: [$seekSec, true] }), '*');
                                        }
                                    }
                                } catch(_) {}
                            })();
                            """.trimIndent(),
                            null
                        )
                    }
                }

                // Periodic watch history saving every 4 seconds (skip in private/incognito sessions)
                val now = System.currentTimeMillis()
                if (!isPrivateSession && curMs > 0 && now - lastSavedTimeMs >= 4000) {
                    lastSavedTimeMs = now
                    VideoHistoryManager.saveProgress(
                        this@VideoPlayerActivity,
                        pageUrl,
                        videoTitle,
                        videoUrl,
                        curMs,
                        currentDurationMs
                    )
                }
            }
        }
    }

    private val progressHandler = Handler(Looper.getMainLooper())
    private val hideControlsHandler = Handler(Looper.getMainLooper())

    private val progressRunnable = object : Runnable {
        override fun run() {
            updateProgress()
            progressHandler.postDelayed(this, 500)
        }
    }

    private val hideControlsRunnable = Runnable {
        if (!isFinishing && !isLocked) {
            controlsOverlay.visibility = View.GONE
            hideSystemBars()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_video_player)

        videoUrl = intent.getStringExtra(EXTRA_VIDEO_URL) ?: ""
        var rawTitle = intent.getStringExtra(EXTRA_TITLE) ?: "Adenix Clean Player"
        pageUrl = intent.getStringExtra(EXTRA_PAGE_URL)
        isPrivateSession = intent.getBooleanExtra(EXTRA_IS_PRIVATE, false)
        intentReferer = intent.getStringExtra(EXTRA_REFERER)
        intentUserAgent = intent.getStringExtra(EXTRA_USER_AGENT)
        intentCookieHeader = intent.getStringExtra(EXTRA_COOKIE_HEADER)

        initialInputUrl = videoUrl

        // Clean file extension from title if present
        rawTitle = rawTitle.replace(Regex("\\.(mp4|webm|m3u8|ts)$", RegexOption.IGNORE_CASE), "").trim()
        videoTitle = if (rawTitle.isNotBlank()) rawTitle else "Adenix Clean Player"

        if (videoUrl.isBlank()) {
            Toast.makeText(this, "URL Video tidak valid", Toast.LENGTH_SHORT).show()
            finish()
            return
        }

        // Keep device screen awake during video playback
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        bindViews()
        setupListeners()
        setupGestureDetector()
        hideSystemBars()
        initVideoPlayback()
    }

    private fun bindViews() {
        playerRoot = findViewById(R.id.playerRoot)
        playerView = findViewById(R.id.playerView)
        fallbackWebView = findViewById(R.id.fallbackWebView)
        bufferingProgress = findViewById(R.id.bufferingProgress)
        controlsOverlay = findViewById(R.id.controlsOverlay)
        btnBack = findViewById(R.id.btnBack)
        tvVideoTitle = findViewById(R.id.tvVideoTitle)
        btnLock = findViewById(R.id.btnLock)
        btnPip = findViewById(R.id.btnPip)
        btnRotateScreen = findViewById(R.id.btnRotateScreen)
        btnDownload = findViewById(R.id.btnDownload)
        btnRewind10 = findViewById(R.id.btnRewind10)
        btnPlayPause = findViewById(R.id.btnPlayPause)
        btnForward10 = findViewById(R.id.btnForward10)
        tvCurrentTime = findViewById(R.id.tvCurrentTime)
        seekBar = findViewById(R.id.seekBar)
        tvDuration = findViewById(R.id.tvDuration)
        btnSpeed = findViewById(R.id.btnSpeed)
        btnAspectRatio = findViewById(R.id.btnAspectRatio)
        btnUnlock = findViewById(R.id.btnUnlock)

        tvVideoTitle.text = videoTitle
        btnSpeed.text = speedLabels[speedIndex]
    }

    private fun setupListeners() {
        playerRoot.setOnClickListener {
            if (isLocked) {
                btnUnlock.visibility = View.VISIBLE
                hideControlsHandler.removeCallbacks(hideUnlockRunnable)
                hideControlsHandler.postDelayed(hideUnlockRunnable, 3000)
                return@setOnClickListener
            }
            toggleControls()
        }

        controlsOverlay.setOnClickListener {
            if (isLocked) {
                btnUnlock.visibility = View.VISIBLE
                hideControlsHandler.removeCallbacks(hideUnlockRunnable)
                hideControlsHandler.postDelayed(hideUnlockRunnable, 3000)
                return@setOnClickListener
            }
            toggleControls()
        }

        btnBack.setOnClickListener { finish() }

        btnPlayPause.setOnClickListener {
            if (isUsingFallbackWeb) {
                fallbackWebView.evaluateJavascript(
                    """
                    (function() {
                        // 0. Iframe / YouTube / Embedded Video postMessage API
                        var ifrs = document.querySelectorAll('iframe');
                        if ((window._ytDur && window._ytDur > 0) || ifrs.length > 0) {
                            var nextPlaying = !window._ytPlaying;
                            var cmd = nextPlaying ? 'play' : 'pause';
                            var ytCmd = nextPlaying ? 'playVideo' : 'pauseVideo';
                            for (var i = 0; i < ifrs.length; i++) {
                                if (ifrs[i].contentWindow) {
                                    try {
                                        ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: cmd }, '*');
                                        ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: ytCmd, args: [] }), '*');
                                    } catch(_) {}
                                }
                            }
                            window._ytPlaying = nextPlaying;
                            if (window._ytDur && window._ytDur > 0) {
                                return nextPlaying ? 'playing' : 'paused';
                            }
                        }

                        // 1. JWPlayer API
                        try {
                            if (typeof jwplayer === 'function') {
                                var jw = jwplayer();
                                if (jw && typeof jw.play === 'function') {
                                    var state = jw.getState();
                                    if (state === 'playing') {
                                        jw.pause();
                                        return 'paused';
                                    } else {
                                        jw.setControls(false);
                                        jw.play();
                                        return 'playing';
                                    }
                                }
                            }
                        } catch(_) {}

                        // 2. VideoJS API
                        try {
                            if (typeof videojs === 'function' && videojs.getAllPlayers) {
                                var players = videojs.getAllPlayers();
                                if (players && players.length > 0) {
                                    var p = players[0];
                                    p.controls(false);
                                    if (p.paused()) { p.play(); return 'playing'; }
                                    else { p.pause(); return 'paused'; }
                                }
                            }
                        } catch(_) {}

                        // 3. HTML5 Video element
                        var v = document.querySelector('video');
                        if (v) {
                            v.controls = false;
                            if (v.paused) {
                                v.play().catch(function(){});
                                return 'playing';
                            } else {
                                v.pause();
                                return 'paused';
                            }
                        }

                        // 4. Web Play Buttons click
                        var playBtns = document.querySelectorAll(
                            '.play-video-button, .viewer-video-play-button, .v-btn.play, #play, .jw-display-icon-container, .vjs-big-play-button, .ppVepb, main[jsaction*="click"], .ytp-large-play-button, .ytp-play-button, button.play, .play-button, .mg-player-play'
                        );
                        for (var i = 0; i < playBtns.length; i++) {
                            playBtns[i].click();
                            return 'playing';
                        }

                        // 5. Check iframes
                        var ifr = document.getElementById('ytPlayer') || document.querySelector('iframe');
                        if (ifr && ifr.contentWindow) {
                            try {
                                ifr.contentWindow.postMessage('{"event":"command","func":"playVideo","args":""}', '*');
                                return 'toggled';
                            } catch(_) {}
                        }
                        return 'none';
                    })();
                    """.trimIndent()
                ) { res ->
                    if (res?.contains("paused") == true) {
                        btnPlayPause.setImageResource(R.drawable.ic_play)
                    } else if (res?.contains("playing") == true || res?.contains("toggled") == true) {
                        btnPlayPause.setImageResource(R.drawable.ic_pause)
                    }
                }
            } else {
                val p = exoPlayer
                if (p != null) {
                    if (p.isPlaying) {
                        p.pause()
                        btnPlayPause.setImageResource(R.drawable.ic_play)
                        hideControlsHandler.removeCallbacks(hideControlsRunnable)
                    } else {
                        p.play()
                        btnPlayPause.setImageResource(R.drawable.ic_pause)
                        scheduleControlsHide()
                    }
                }
            }
        }

        btnRewind10.setOnClickListener {
            if (isUsingFallbackWeb) {
                val targetSec = ((currentPlayPositionMs - 10000).coerceAtLeast(0) / 1000.0)
                currentPlayPositionMs = (targetSec * 1000).toLong()
                tvCurrentTime.text = formatTime(currentPlayPositionMs)
                if (currentDurationMs > 0) {
                    seekBar.progress = ((currentPlayPositionMs.toFloat() / currentDurationMs.toFloat()) * 1000).toInt().coerceIn(0, 1000)
                }
                fallbackWebView.evaluateJavascript(
                    """
                    (function() {
                        var targetSec = $targetSec;
                        window._ytCur = targetSec;
                        var ifrs = document.querySelectorAll('iframe');
                        for (var i = 0; i < ifrs.length; i++) {
                            if (ifrs[i].contentWindow) {
                                try {
                                    ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'seek', pos: targetSec }, '*');
                                    ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'rewind', delta: 10 }, '*');
                                    ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: 'seekTo', args: [targetSec, true] }), '*');
                                } catch(_) {}
                            }
                        }
                        try {
                            if (typeof jwplayer === 'function') {
                                var jw = jwplayer();
                                if (jw && typeof jw.seek === 'function') { jw.seek(targetSec); return; }
                            }
                        } catch(_) {}
                        try {
                            var v = document.querySelector('video') || document.getElementById('videoPlayer');
                            if (v) v.currentTime = targetSec;
                        } catch(_) {}
                    })();
                    """.trimIndent(),
                    null
                )
            } else {
                exoPlayer?.let { p ->
                    p.seekTo((p.currentPosition - 10000L).coerceAtLeast(0L))
                    updateProgress()
                }
            }
            scheduleControlsHide()
        }

        btnForward10.setOnClickListener {
            if (isUsingFallbackWeb) {
                val targetSec = if (currentDurationMs > 0) {
                    ((currentPlayPositionMs + 10000).coerceAtMost(currentDurationMs) / 1000.0)
                } else {
                    ((currentPlayPositionMs + 10000) / 1000.0)
                }
                currentPlayPositionMs = (targetSec * 1000).toLong()
                tvCurrentTime.text = formatTime(currentPlayPositionMs)
                if (currentDurationMs > 0) {
                    seekBar.progress = ((currentPlayPositionMs.toFloat() / currentDurationMs.toFloat()) * 1000).toInt().coerceIn(0, 1000)
                }
                fallbackWebView.evaluateJavascript(
                    """
                    (function() {
                        var targetSec = $targetSec;
                        window._ytCur = targetSec;
                        var ifrs = document.querySelectorAll('iframe');
                        for (var i = 0; i < ifrs.length; i++) {
                            if (ifrs[i].contentWindow) {
                                try {
                                    ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'seek', pos: targetSec }, '*');
                                    ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'forward', delta: 10 }, '*');
                                    ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: 'seekTo', args: [targetSec, true] }), '*');
                                } catch(_) {}
                            }
                        }
                        try {
                            if (typeof jwplayer === 'function') {
                                var jw = jwplayer();
                                if (jw && typeof jw.seek === 'function') { jw.seek(targetSec); return; }
                            }
                        } catch(_) {}
                        try {
                            var v = document.querySelector('video') || document.getElementById('videoPlayer');
                            if (v) v.currentTime = targetSec;
                        } catch(_) {}
                    })();
                    """.trimIndent(),
                    null
                )
            } else {
                exoPlayer?.let { p ->
                    val dur = p.duration.takeIf { it != C.TIME_UNSET && it > 0 } ?: 0L
                    val next = p.currentPosition + 10000L
                    p.seekTo(if (dur > 0L) next.coerceAtMost(dur) else next)
                    updateProgress()
                }
            }
            scheduleControlsHide()
        }

        seekBar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar?, progress: Int, fromUser: Boolean) {
                if (fromUser) {
                    if (isUsingFallbackWeb) {
                        val dur = currentDurationMs
                        if (dur > 0) {
                            tvCurrentTime.text = formatTime((progress.toFloat() / 1000f * dur).toLong())
                        }
                    } else {
                        val dur = exoPlayer?.duration?.takeIf { it != C.TIME_UNSET && it > 0 } ?: currentDurationMs
                        if (dur > 0) {
                            val newPos = (progress.toFloat() / 1000f * dur).toLong()
                            tvCurrentTime.text = formatTime(newPos)
                        }
                    }
                }
            }

            override fun onStartTrackingTouch(sb: SeekBar?) {
                isUserSeeking = true
                hideControlsHandler.removeCallbacks(hideControlsRunnable)
            }

            override fun onStopTrackingTouch(sb: SeekBar?) {
                isUserSeeking = false
                val frac = (sb?.progress ?: 0).toFloat() / 1000f
                if (isUsingFallbackWeb) {
                    val targetSec = if (currentDurationMs > 0) (frac * (currentDurationMs / 1000.0)) else 0.0
                    currentPlayPositionMs = (targetSec * 1000).toLong()
                    tvCurrentTime.text = formatTime(currentPlayPositionMs)
                    fallbackWebView.evaluateJavascript(
                        """
                        (function() {
                            var targetSec = $targetSec;
                            window._ytCur = targetSec;
                            var ifrs = document.querySelectorAll('iframe');
                            for (var i = 0; i < ifrs.length; i++) {
                                if (ifrs[i].contentWindow) {
                                    try {
                                        ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'seek', pos: targetSec }, '*');
                                        ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: 'seekTo', args: [targetSec, true] }), '*');
                                    } catch(_) {}
                                }
                            }
                            try {
                                if (typeof jwplayer === 'function') {
                                    var jw = jwplayer();
                                    if (jw && typeof jw.seek === 'function') { jw.seek(targetSec); return; }
                                }
                            } catch(_) {}
                            try {
                                var v = document.querySelector('video') || document.getElementById('videoPlayer');
                                if (v) v.currentTime = targetSec;
                            } catch(_) {}
                        })();
                        """.trimIndent(),
                        null
                    )
                } else {
                    exoPlayer?.let { p ->
                        val dur = p.duration.takeIf { it != C.TIME_UNSET && it > 0 } ?: currentDurationMs
                        if (dur > 0 && sb != null) {
                            p.seekTo((frac * dur).toLong())
                        }
                    }
                }
                scheduleControlsHide()
            }
        })

        btnSpeed.setOnClickListener {
            speedIndex = (speedIndex + 1) % speeds.size
            val newSpeed = speeds[speedIndex]
            btnSpeed.text = speedLabels[speedIndex]
            if (isUsingFallbackWeb) {
                fallbackWebView.evaluateJavascript(
                    """
                    (function() {
                        var ifrs = document.querySelectorAll('iframe');
                        for (var i = 0; i < ifrs.length; i++) {
                            if (ifrs[i].contentWindow) {
                                try {
                                    ifrs[i].contentWindow.postMessage({ action: 'ADENIX_COMMAND', cmd: 'speed', rate: $newSpeed }, '*');
                                    ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: 'setPlaybackRate', args: [$newSpeed] }), '*');
                                } catch(_) {}
                            }
                        }
                        try {
                            if (typeof jwplayer === 'function') {
                                var jw = jwplayer();
                                if (jw && typeof jw.setPlaybackRate === 'function') {
                                    jw.setPlaybackRate($newSpeed);
                                }
                            }
                        } catch(_) {}
                        try {
                            var videos = document.querySelectorAll('video');
                            for (var i = 0; i < videos.length; i++) {
                                videos[i].playbackRate = $newSpeed;
                            }
                        } catch(_) {}
                    })();
                    """.trimIndent(),
                    null
                )
            } else {
                try {
                    exoPlayer?.playbackParameters = PlaybackParameters(newSpeed)
                } catch (_: Exception) {}
            }
            scheduleControlsHide()
        }

        btnAspectRatio.setOnClickListener {
            aspectMode = (aspectMode + 1) % 3
            applyAspectRatio()
            scheduleControlsHide()
        }

        btnLock.setOnClickListener {
            isLocked = true
            controlsOverlay.visibility = View.GONE
            btnUnlock.visibility = View.VISIBLE
            hideControlsHandler.removeCallbacks(hideUnlockRunnable)
            hideControlsHandler.postDelayed(hideUnlockRunnable, 3000)
            Toast.makeText(this, "🔒 Layar dikunci", Toast.LENGTH_SHORT).show()
        }

        btnUnlock.setOnClickListener {
            isLocked = false
            btnUnlock.visibility = View.GONE
            controlsOverlay.visibility = View.VISIBLE
            scheduleControlsHide()
            Toast.makeText(this, "🔓 Layar dibuka", Toast.LENGTH_SHORT).show()
        }

        btnPip.setOnClickListener { enterPipMode() }

        btnRotateScreen.setOnClickListener {
            val isLandscape = resources.configuration.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE
            requestedOrientation = if (isLandscape) {
                android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
            } else {
                android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            }
            val msg = if (isLandscape) "📱 Mode Potret" else "🔄 Mode Lanskap"
            Toast.makeText(this, msg, Toast.LENGTH_SHORT).show()
            scheduleControlsHide()
        }

        btnDownload.setOnClickListener {
            val ua = try { WebSettings.getDefaultUserAgent(this) } catch (_: Exception) { AntiBlockEngine.defaultUserAgent }
            val captured = capturedStreamUrl
            if (!captured.isNullOrBlank() && captured.startsWith("http")) {
                val effRef = VideoResolverHelper.getEffectiveReferer(captured, pageUrl ?: videoUrl)
                DownloadManagerHelper.download(this, captured, ua, null, null, effRef)
                return@setOnClickListener
            }
            if (VideoResolverHelper.isDirectMediaStream(videoUrl) && !hasTriedCleanWebFallback) {
                val lowerDirect = videoUrl.lowercase()
                if (lowerDirect.contains("googlevideo.com") || lowerDirect.contains("provider.example") || lowerDirect.contains("cdn.provider-removed.com")) {
                    val effRef = VideoResolverHelper.getEffectiveReferer(videoUrl, pageUrl)
                    DownloadManagerHelper.download(this, videoUrl, ua, null, null, effRef)
                    return@setOnClickListener
                }
            }
            if (isUsingFallbackWeb) {
                fallbackWebView.evaluateJavascript(
                    "(function(){ var v=document.querySelector('video'); var s=v?(v.currentSrc||v.src):''; if(s&&!s.startsWith('blob:')) return new URL(s, window.location.href).href; var f=document.querySelector('iframe[src]'); return f?f.src:''; })()"
                ) { rawSrc ->
                    val domSrc = rawSrc?.trim()?.trim('"')?.takeIf { it.isNotBlank() && it != "null" }
                    val candidate = VideoResolverHelper.resolveAbsoluteUrl(domSrc ?: videoUrl, pageUrl ?: videoUrl)
                    Toast.makeText(this, "Memeriksa sumber unduhan...", Toast.LENGTH_SHORT).show()
                    VideoResolverHelper.resolvePlayableAsync(candidate, pageUrl ?: candidate, ua) { resolved, ref, isDirect ->
                        if (isDirect) {
                            DownloadManagerHelper.download(this, resolved, ua, null, null, ref)
                        } else {
                            val fb = capturedStreamUrl
                            if (!fb.isNullOrBlank() && fb.startsWith("http")) {
                                DownloadManagerHelper.download(this, fb, ua, null, null, ref)
                            } else {
                                Toast.makeText(this, "Stream video langsung belum siap, putar video sejenak lalu coba unduh lagi.", Toast.LENGTH_LONG).show()
                            }
                        }
                    }
                }
            } else {
                Toast.makeText(this, "Memeriksa sumber unduhan...", Toast.LENGTH_SHORT).show()
                VideoResolverHelper.resolvePlayableAsync(videoUrl, pageUrl, ua) { resolved, ref, isDirect ->
                    if (isDirect) {
                        DownloadManagerHelper.download(this, resolved, ua, null, null, ref)
                    } else {
                        Toast.makeText(this, "Stream video langsung tidak ditemukan di halaman ini.", Toast.LENGTH_LONG).show()
                    }
                }
            }
        }
    }

    private val hideUnlockRunnable = Runnable {
        if (!isFinishing && isLocked) {
            btnUnlock.visibility = View.GONE
        }
    }

    private fun setupGestureDetector() {
        gestureDetector = GestureDetectorCompat(this, object : GestureDetector.SimpleOnGestureListener() {
            override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
                if (isLocked) {
                    btnUnlock.visibility = View.VISIBLE
                    hideControlsHandler.removeCallbacks(hideUnlockRunnable)
                    hideControlsHandler.postDelayed(hideUnlockRunnable, 3000)
                    return true
                }
                toggleControls()
                return true
            }

            override fun onDoubleTap(e: MotionEvent): Boolean {
                if (isLocked) return false
                val width = playerRoot.width
                if (width > 0) {
                    if (e.x < width / 2) {
                        btnRewind10.performClick()
                        Toast.makeText(this@VideoPlayerActivity, "⏪ -10 detik", Toast.LENGTH_SHORT).show()
                    } else {
                        btnForward10.performClick()
                        Toast.makeText(this@VideoPlayerActivity, "⏩ +10 detik", Toast.LENGTH_SHORT).show()
                    }
                }
                return true
            }
        })
    }

    override fun dispatchTouchEvent(ev: MotionEvent): Boolean {
        if (isLocked) {
            if (ev.action == MotionEvent.ACTION_DOWN) {
                btnUnlock.visibility = View.VISIBLE
                hideControlsHandler.removeCallbacks(hideUnlockRunnable)
                hideControlsHandler.postDelayed(hideUnlockRunnable, 3000)
            }
            return true
        }

        if (isUsingFallbackWeb) {
            // Allow interactive touches directly into in-page resume/choice dialogs (e.g. "Lanjutkan Menonton?")
            if (isWebModalActive) {
                return super.dispatchTouchEvent(ev)
            }
            // Otherwise, isolate touches from the underlying WebView
            // so native web controls (Blogger, YouTube, Mega, JWPlayer) NEVER show up!
            if (controlsOverlay.visibility == View.VISIBLE) {
                if (ev.action == MotionEvent.ACTION_DOWN) {
                    scheduleControlsHide()
                }
                gestureDetector?.onTouchEvent(ev)
                // Dispatch only to overlay controls (buttons, seekbar)
                controlsOverlay.dispatchTouchEvent(ev)
                return true
            } else {
                gestureDetector?.onTouchEvent(ev)
                return true
            }
        }

        if (controlsOverlay.visibility == View.VISIBLE) {
            if (ev.action == MotionEvent.ACTION_DOWN) {
                scheduleControlsHide()
            }
            gestureDetector?.onTouchEvent(ev)
            return super.dispatchTouchEvent(ev)
        } else {
            // When controls are hidden: DO NOT let web player (Blogger, Mega, etc.) get touches!
            // Directly handle through gestureDetector (single tap brings back controls, double tap seeks)
            gestureDetector?.onTouchEvent(ev)
            return true
        }
    }

    private fun extractYouTubeId(url: String): String? {
        val patterns = listOf(
            Regex("(?:watch\\?v=|embed/|v/|youtu\\.be/)([a-zA-Z0-9_-]{11})"),
            Regex("^[a-zA-Z0-9_-]{11}$")
        )
        for (p in patterns) {
            val m = p.find(url)
            if (m != null) return m.groupValues[1]
        }
        return null
    }

    private fun initVideoPlayback() {
        bufferingProgress.visibility = View.VISIBLE

        if (!isPrivateSession) {
            // Immediately record watch history entry so it appears in history from second 0
            VideoHistoryManager.saveInitialEntry(this, pageUrl, videoTitle, videoUrl)

            // Check watch history progress for Cloudstream-style resume
            val savedProgress = VideoHistoryManager.getProgress(this, pageUrl) ?: VideoHistoryManager.getProgress(this, videoUrl)
            if (savedProgress != null && savedProgress.positionMs > 3000 && !savedProgress.isFinished) {
                resumePositionMs = savedProgress.positionMs
            }
        }

        val ytId = if (!pageUrl.isNullOrBlank()) extractYouTubeId(pageUrl!!) else extractYouTubeId(videoUrl)
        if (ytId != null) {
            playYouTube(ytId)
            return
        }

        if (VideoResolverHelper.isEmbedPlayerUrl(videoUrl)) {
            playViaCleanWeb(videoUrl)
            return
        }

        // Asynchronously verify direct streams (catching HTML pages with .mp4 URLs) and resolve complex hosts/embeds
        bufferingProgress.visibility = View.VISIBLE
        val defaultUa = try { WebSettings.getDefaultUserAgent(this) } catch (_: Exception) { null }
        VideoResolverHelper.resolvePlayableAsync(videoUrl, pageUrl, defaultUa) { resolvedUrl, _, isDirectMedia ->
            if (!isFinishing) {
                if (isDirectMedia) {
                    videoUrl = resolvedUrl
                    startDirectPlayback(resolvedUrl)
                } else {
                    playViaCleanWeb(resolvedUrl)
                }
            }
        }
    }

    private fun releaseExoPlayer() {
        try {
            exoPlayer?.let { p ->
                val pos = p.currentPosition
                if (pos > 0) currentPlayPositionMs = pos
                p.stop()
                p.release()
            }
        } catch (_: Exception) {}
        exoPlayer = null
    }

    @OptIn(UnstableApi::class)
    private fun startDirectPlayback(streamUrl: String) {
        val cleanStreamUrl = VideoResolverHelper.stripMediaFragment(streamUrl)
        videoUrl = cleanStreamUrl
        val effectiveReferer = when {
            VideoResolverHelper.isNoRefererStream(cleanStreamUrl) -> ""
            VideoResolverHelper.isRefererProtectedCdnStream(cleanStreamUrl) ->
                VideoResolverHelper.getEffectiveReferer(cleanStreamUrl, pageUrl)
            else -> intentReferer?.takeIf { it.isNotBlank() }
                ?: VideoResolverHelper.getEffectiveReferer(cleanStreamUrl, pageUrl)
        }
        val cleanUa = getCleanUserAgent()

        isUsingFallbackWeb = false
        releaseExoPlayer()
        if (playerView.parent == null) {
            playerRoot.addView(playerView, 0)
        }
        playerView.visibility = View.VISIBLE
        fallbackWebView.visibility = View.GONE
        bufferingProgress.visibility = View.VISIBLE

        val mergedStaticCookies = try {
            val cm = CookieManager.getInstance()
            val merged = LinkedHashMap<String, String>()
            fun collectRaw(raw: String?) {
                if (raw.isNullOrBlank()) return
                for (pair in raw.split(";")) {
                    val eq = pair.indexOf('=')
                    if (eq > 0) {
                        val k = pair.substring(0, eq).trim()
                        val v = pair.substring(eq + 1).trim()
                        if (k.isNotEmpty() && !merged.containsKey(k)) merged[k] = v
                    }
                }
            }
            collectRaw(intentCookieHeader)
            collectRaw(cm.getCookie(cleanStreamUrl))
            collectRaw(cm.getCookie(effectiveReferer))
            pageUrl?.let { collectRaw(cm.getCookie(it)) }
            if (cleanStreamUrl.contains("gofile.io", ignoreCase = true)) {
                collectRaw(cm.getCookie("https://gofile.io/"))
            }
            if (merged.isEmpty()) null else merged.entries.joinToString("; ") { "${it.key}=${it.value}" }
        } catch (_: Exception) {
            intentCookieHeader
        }

        // Custom OkHttp client backed by AntiBlockEngine (DoH + DPI bypass + TLS 1.3)
        // that preserves User-Agent, Referer, and Cookies across HLS playlists, segments, and redirects.
        val playerOkHttp = AntiBlockEngine.getClient().newBuilder()
            .cookieJar(okhttp3.CookieJar.NO_COOKIES)
            .connectionPool(okhttp3.ConnectionPool(8, 2, TimeUnit.MINUTES))
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(30, TimeUnit.SECONDS)
            .callTimeout(0, TimeUnit.MILLISECONDS)
            .followRedirects(true)
            .followSslRedirects(true)
            .addInterceptor { chain ->
                val orig = chain.request()
                val reqUrlStr = orig.url.toString()
                val reqLower = reqUrlStr.lowercase()
                val b = orig.newBuilder()
                    .header("User-Agent", cleanUa)
                    .header("Accept", "*/*")
                if (!VideoResolverHelper.isNoRefererStream(reqUrlStr)) {
                    val reqRef = VideoResolverHelper.getEffectiveReferer(reqUrlStr, effectiveReferer)
                        .ifBlank { effectiveReferer }
                    if (reqRef.isNotBlank() && orig.header("Referer") == null) {
                        b.header("Referer", reqRef)
                    }
                    if (reqUrlStr.contains("provider.example", ignoreCase = true) && orig.header("Origin") == null) {
                        b.header("Origin", "https://media-host.example/")
                    } else if (reqRef.isNotBlank() && orig.header("Origin") == null &&
                        (reqLower.contains(".m3u8") || reqLower.contains(".mpd") || reqLower.contains(".ts") || reqLower.contains(".key"))
                    ) {
                        try {
                            val rUri = Uri.parse(reqRef)
                            if (!rUri.scheme.isNullOrBlank() && !rUri.host.isNullOrBlank()) {
                                b.header("Origin", "${rUri.scheme}://${rUri.host}")
                            }
                        } catch (_: Exception) {}
                    }
                }
                val dynCookie = try {
                    val cm = CookieManager.getInstance()
                    cm.getCookie(reqUrlStr) ?: mergedStaticCookies
                } catch (_: Exception) {
                    mergedStaticCookies
                }
                if (!dynCookie.isNullOrBlank() && orig.header("Cookie") == null) {
                    b.header("Cookie", dynCookie)
                }
                chain.proceed(b.build())
            }
            .build()

        val dataSourceFactory = OkHttpDataSource.Factory(playerOkHttp)
            .setUserAgent(cleanUa)

        val renderersFactory = DefaultRenderersFactory(this)
            .setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_PREFER)
            .setEnableDecoderFallback(true)

        // Low-latency seek & fast initial playback buffer profile (prevents multi-second rebuffer stalls on seek)
        val loadControl = DefaultLoadControl.Builder()
            .setBufferDurationsMs(
                15_000, // minBufferMs
                50_000, // maxBufferMs
                1_000,  // bufferForPlaybackMs
                1_500   // bufferForPlaybackAfterRebufferMs
            )
            .setBackBuffer(15_000, true)
            .setPrioritizeTimeOverSizeThresholds(true)
            .build()

        val player = ExoPlayer.Builder(this, renderersFactory)
            .setLoadControl(loadControl)
            .setMediaSourceFactory(DefaultMediaSourceFactory(dataSourceFactory))
            .build()
        player.setSeekParameters(SeekParameters.CLOSEST_SYNC)
        exoPlayer = player
        playerView.player = player
        applyAspectRatio()

        val lowerClean = cleanStreamUrl.substringBefore("?").substringBefore("#").lowercase()
        val mimeHint = when {
            lowerClean.endsWith(".m3u8") || cleanStreamUrl.contains(".m3u8", ignoreCase = true) -> MimeTypes.APPLICATION_M3U8
            lowerClean.endsWith(".mpd") || cleanStreamUrl.contains(".mpd", ignoreCase = true) -> MimeTypes.APPLICATION_MPD
            lowerClean.endsWith(".ism") || lowerClean.contains(".ism/") -> MimeTypes.APPLICATION_SS
            else -> null
        }
        val mediaItemBuilder = MediaItem.Builder().setUri(cleanStreamUrl)
        if (mimeHint != null) {
            mediaItemBuilder.setMimeType(mimeHint)
        }

        player.addListener(object : Player.Listener {
            override fun onPlaybackStateChanged(playbackState: Int) {
                when (playbackState) {
                    Player.STATE_BUFFERING -> {
                        bufferingProgress.visibility = View.VISIBLE
                    }
                    Player.STATE_READY -> {
                        bufferingProgress.visibility = View.GONE
                        val dur = player.duration
                        if (dur != C.TIME_UNSET && dur > 0) {
                            currentDurationMs = dur
                            tvDuration.text = formatTime(dur)
                        }
                        if (resumePositionMs > 3000) {
                            val targetPos = if (dur > 0) resumePositionMs.coerceAtMost(dur - 1000) else resumePositionMs
                            if (targetPos > 0) {
                                player.seekTo(targetPos)
                                Toast.makeText(this@VideoPlayerActivity, "▶️ Melanjutkan dari ${formatTime(resumePositionMs)}", Toast.LENGTH_SHORT).show()
                            }
                            resumePositionMs = 0L
                        }
                        if (speedIndex != 1) {
                            try {
                                player.playbackParameters = PlaybackParameters(speeds[speedIndex])
                            } catch (_: Exception) {}
                        }
                        progressHandler.removeCallbacks(progressRunnable)
                        progressHandler.post(progressRunnable)
                        scheduleControlsHide()
                    }
                    Player.STATE_ENDED -> {
                        bufferingProgress.visibility = View.GONE
                        btnPlayPause.setImageResource(R.drawable.ic_play)
                        controlsOverlay.visibility = View.VISIBLE
                        hideControlsHandler.removeCallbacks(hideControlsRunnable)
                    }
                }
            }

            override fun onIsPlayingChanged(isPlaying: Boolean) {
                btnPlayPause.setImageResource(if (isPlaying) R.drawable.ic_pause else R.drawable.ic_play)
                if (isPlaying) {
                    bufferingProgress.visibility = View.GONE
                    scheduleControlsHide()
                }
            }

            override fun onPlayerError(error: PlaybackException) {
                android.util.Log.w("VideoPlayer", "ExoPlayer error=${error.errorCodeName}: ${error.message}")
                if (videoUrl.isNotBlank()) {
                    failedDirectUrls.add(videoUrl)
                }
                if (!pageUrl.isNullOrBlank() && !hasAttemptedReResolve) {
                    hasAttemptedReResolve = true
                    bufferingProgress.visibility = View.VISIBLE
                    val currentIsDirect = VideoResolverHelper.isDirectMediaStream(videoUrl)
                    val pageIsHub = pageUrl!!.contains("gofile.io/d/", ignoreCase = true) ||
                        ((pageUrl!!.contains("provider-removed.", ignoreCase = true) || pageUrl!!.contains("animesail", ignoreCase = true)) &&
                            !pageUrl!!.contains("/utils/player/"))
                    if (currentIsDirect && pageIsHub) {
                        releaseExoPlayer()
                        playerView.visibility = View.GONE
                        playViaHtml5Fallback(effectiveReferer)
                        return
                    }
                    VideoResolverHelper.resolvePlayableAsync(pageUrl!!, pageUrl, cleanUa) { freshUrl, _, freshIsDirect ->
                        if (!isFinishing && freshUrl.isNotBlank() && freshUrl != videoUrl &&
                            (freshIsDirect || !pageIsHub)) {
                            videoUrl = freshUrl
                            runOnUiThread {
                                if (freshIsDirect) {
                                    startDirectPlayback(freshUrl)
                                } else {
                                    playViaCleanWeb(freshUrl)
                                }
                            }
                            return@resolvePlayableAsync
                        }
                        runOnUiThread {
                            releaseExoPlayer()
                            playerView.visibility = View.GONE
                            playViaHtml5Fallback(effectiveReferer)
                        }
                    }
                    return
                }

                // Native Media3 failed -> Seamlessly fallback to Chromium HTML5 player
                releaseExoPlayer()
                playerView.visibility = View.GONE
                playViaHtml5Fallback(effectiveReferer)
            }
        })

        player.setMediaItem(mediaItemBuilder.build())
        player.playWhenReady = true
        player.prepare()
    }

    private fun playViaHtml5Fallback(referer: String) {
        val cleanVideo = VideoResolverHelper.stripMediaFragment(videoUrl)
        videoUrl = cleanVideo
        val jsQuotedSrc = JSONObject.quote(cleanVideo)
        val resumeSec = if (resumePositionMs > 3000) (resumePositionMs / 1000.0) else 0.0
        val html = """
            <!DOCTYPE html>
            <html>
            <head>
                <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
                <style>
                    html, body { margin:0; padding:0; width:100%; height:100%; background:#000; overflow:hidden; }
                    video { position:absolute; top:0; left:0; width:100%; height:100%; object-fit:contain; border:none; background:#000; }
                </style>
                <script src="https://cdn.jsdelivr.net/npm/hls.js@latest"></script>
            </head>
            <body>
                <video id="v" autoplay playsinline webkit-playsinline></video>
                <script>
                    var v = document.getElementById('v');
                    var src = $jsQuotedSrc;
                    var resumeSec = $resumeSec;
                    var hasResumed = false;

                    function doResume() {
                        if (resumeSec > 0 && !hasResumed) {
                            try {
                                if (v.duration && isFinite(v.duration) && v.duration > 0) {
                                    v.currentTime = resumeSec;
                                    hasResumed = true;
                                } else if (v.readyState >= 1) {
                                    v.currentTime = resumeSec;
                                    hasResumed = true;
                                }
                            } catch(_) {}
                        }
                    }

                    function sync() {
                        if (window.AdenixBridge && window.AdenixBridge.onPlaybackState) {
                            var cur = (isFinite(v.currentTime) && !isNaN(v.currentTime)) ? v.currentTime : 0;
                            var dur = (isFinite(v.duration) && !isNaN(v.duration) && v.duration > 0) ? v.duration : (window._hlsDur || 0);
                            window.AdenixBridge.onPlaybackState(cur, dur, !v.paused);
                        }
                    }
                    v.addEventListener('timeupdate', sync);
                    v.addEventListener('play', sync);
                    v.addEventListener('pause', sync);
                    v.addEventListener('loadedmetadata', function() { doResume(); sync(); });
                    v.addEventListener('durationchange', sync);
                    v.addEventListener('canplay', function() { doResume(); sync(); });

                    function tryPlay() {
                        v.play().catch(function() {
                            try {
                                v.muted = true;
                                v.play().catch(function() {});
                            } catch(_) {}
                        });
                    }

                    var html5ErrTriggered = false;
                    function notifyHtml5Error() {
                        if (html5ErrTriggered) return;
                        html5ErrTriggered = true;
                        if (window.AdenixBridge && window.AdenixBridge.onHtml5Error) {
                            window.AdenixBridge.onHtml5Error();
                        }
                    }

                    v.addEventListener('error', notifyHtml5Error);

                    if (src.indexOf('.m3u8') !== -1 && window.Hls && Hls.isSupported()) {
                        var hls = new Hls({ enableWorker: true, lowLatencyMode: false });
                        window._hlsInstance = hls;
                        var hlsRetries = 0;
                        hls.loadSource(src);
                        hls.attachMedia(v);
                        hls.on(Hls.Events.MANIFEST_PARSED, function() {
                            doResume();
                            tryPlay();
                        });
                        hls.on(Hls.Events.LEVEL_LOADED, function(event, data) {
                            if (data && data.details && isFinite(data.details.totalduration) && data.details.totalduration > 0) {
                                window._hlsDur = data.details.totalduration;
                                doResume();
                                sync();
                            }
                        });
                        hls.on(Hls.Events.ERROR, function(event, data) {
                            if (!data || !data.fatal) return;
                            if (hlsRetries < 2) {
                                hlsRetries++;
                                if (data.type === Hls.ErrorTypes.NETWORK_ERROR) {
                                    hls.startLoad();
                                    return;
                                } else if (data.type === Hls.ErrorTypes.MEDIA_ERROR) {
                                    hls.recoverMediaError();
                                    return;
                                }
                            }
                            try { hls.destroy(); } catch(_) {}
                            v.src = src;
                            tryPlay();
                        });
                    } else {
                        v.src = src;
                        tryPlay();
                    }
                </script>
            </body>
            </html>
        """.trimIndent()

        isUsingFallbackWeb = true
        releaseExoPlayer()
        if (playerView.parent != null) {
            playerRoot.removeView(playerView)
        }
        if (cleanVideo.startsWith("http://") || cleanVideo.startsWith("https://")) {
            AntiBlockEngine.markMediaProxyHost(cleanVideo)
            if (referer.isNotBlank()) {
                VideoResolverHelper.registerStreamReferer(cleanVideo, referer)
            }
        }
        fallbackWebView.visibility = View.VISIBLE

        setupFallbackWebView()
        fallbackWebView.loadDataWithBaseURL(referer, html, "text/html", "UTF-8", null)
        progressHandler.removeCallbacks(progressRunnable)
        progressHandler.post(progressRunnable)
        scheduleControlsHide()
    }

    private fun playYouTube(ytId: String) {
        isUsingFallbackWeb = true
        releaseExoPlayer()
        if (playerView.parent != null) {
            playerRoot.removeView(playerView)
        }
        fallbackWebView.visibility = View.VISIBLE

        setupFallbackWebView()
        val html = """
            <!DOCTYPE html>
            <html>
            <head>
                <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
                <style>
                    * { margin:0; padding:0; box-sizing:border-box; background:#000; overflow:hidden; }
                    html, body { width:100%; height:100%; }
                    iframe { position:absolute; top:0; left:0; width:100%; height:100%; border:none; }
                </style>
            </head>
            <body>
                <iframe id="ytPlayer"
                    src="https://www.youtube-nocookie.com/embed/$ytId?autoplay=1&enablejsapi=1&playsinline=1&rel=0&modestbranding=1&iv_load_policy=3"
                    allow="autoplay; encrypted-media; picture-in-picture; fullscreen"
                    allowfullscreen>
                </iframe>
            </body>
            </html>
        """.trimIndent()
        fallbackWebView.loadDataWithBaseURL("https://www.youtube.com", html, "text/html", "UTF-8", null)
        progressHandler.removeCallbacks(progressRunnable)
        progressHandler.post(progressRunnable)
        scheduleControlsHide()
    }

    private fun playViaCleanWeb(targetUrl: String) {
        isUsingFallbackWeb = true
        releaseExoPlayer()
        if (playerView.parent != null) {
            playerRoot.removeView(playerView)
        }
        fallbackWebView.visibility = View.VISIBLE

        setupFallbackWebView()
        val headers = HashMap<String, String>()
        headers["User-Agent"] = getCleanUserAgent()
        val effectiveRef = intentReferer?.takeIf { it.isNotBlank() }
            ?: VideoResolverHelper.getEffectiveReferer(targetUrl, pageUrl)
        if (effectiveRef.isNotBlank()) headers["Referer"] = effectiveRef
        fallbackWebView.loadUrl(targetUrl, headers)
        progressHandler.removeCallbacks(progressRunnable)
        progressHandler.post(progressRunnable)
        scheduleControlsHide()
    }

    private fun setupFallbackWebView() {
        if (!isBridgeAdded) {
            fallbackWebView.addJavascriptInterface(AdenixPlayerBridge(), "AdenixBridge")
            isBridgeAdded = true
        }

        fallbackWebView.setBackgroundColor(android.graphics.Color.BLACK)
        fallbackWebView.setLayerType(View.LAYER_TYPE_HARDWARE, null)

        val s = fallbackWebView.settings
        s.javaScriptEnabled = true
        s.domStorageEnabled = true
        s.databaseEnabled = true
        s.mediaPlaybackRequiresUserGesture = false
        s.allowFileAccess = true
        s.allowContentAccess = true
        s.setSupportMultipleWindows(false)
        s.javaScriptCanOpenWindowsAutomatically = false
        s.mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW
        s.useWideViewPort = true
        s.loadWithOverviewMode = true

        try {
            CookieManager.getInstance().setAcceptThirdPartyCookies(fallbackWebView, true)
        } catch (_: Exception) {}

        try {
            if (WebViewFeature.isFeatureSupported(WebViewFeature.REQUESTED_WITH_HEADER_ALLOW_LIST)) {
                WebSettingsCompat.setRequestedWithHeaderOriginAllowList(s, emptySet())
            }
        } catch (_: Exception) {}

        s.userAgentString = getCleanUserAgent()

        try {
            if (ShieldsEngine.isEnabled && WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)) {
                WebViewCompat.addDocumentStartJavaScript(
                    fallbackWebView,
                    MainActivity.buildUniversalShieldsDocStartScript(allowNewTabDefault = false, isPlayerFallback = true),
                    setOf("*")
                )
            }
        } catch (_: Throwable) {}

        fallbackWebView.webChromeClient = object : WebChromeClient() {
            override fun onProgressChanged(view: WebView?, newProgress: Int) {
                if (newProgress >= 80) {
                    bufferingProgress.visibility = View.GONE
                }
            }

            override fun onCreateWindow(view: WebView?, isDialog: Boolean, isUserGesture: Boolean, resultMsg: android.os.Message?): Boolean {
                ShieldsEngine.onBlock()
                return false
            }
        }

        fallbackWebView.webViewClient = object : WebViewClient() {
            private fun shouldBlockPlayerNav(rawUrl: String, isMainFrame: Boolean = true): Boolean {
                val lower = rawUrl.lowercase()
                if (!rawUrl.startsWith("http://") && !rawUrl.startsWith("https://")) {
                    return true
                }
                val currentHost = try { Uri.parse(pageUrl ?: videoUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                if (ShieldsEngine.isAdOrTracker(rawUrl) || ShieldsEngine.isAffiliateOrAppHijack(rawUrl, currentHost)) {
                    return true
                }
                if (lower.contains("provider-removed") || lower.contains("pragmaticplay") || lower.contains("slot88") ||
                    lower.contains("gacor") || lower.contains("provider-removed") || lower.contains("provider-removed") ||
                    lower.contains("popads") || lower.contains("popcash") ||
                    lower.contains("adsterra") || lower.contains("onclickmega") || lower.contains("propeller") ||
                    lower.contains("ad-delivery") || lower.contains("doubleclick") || lower.contains("syndication") ||
                    lower.contains("togel") || lower.contains("maxwin") || lower.contains("judionline") ||
                    lower.contains("ragtagscanella") || lower.contains("famulusgirshes") ||
                    lower.contains("wpadmngr") || lower.contains("/static/admanager") ||
                    lower.contains("disable-devtool") || lower.contains("/p/pop/direct") ||
                    lower.contains("/sw-pngts.js") || lower.contains("provider-removed") || lower.contains("cdn.provider.example")
                ) {
                    return true
                }
                // For embedded player subframes (<iframe>), any non-ad embed CDN/host is permitted so any website plays.
                if (!isMainFrame) {
                    return false
                }
                // Inside Clean Player main frame, block unexpected redirects to unrelated non-video external sites
                val targetHost = try { Uri.parse(rawUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val playerHost = try { Uri.parse(videoUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val allowedEmbedOrCdnHosts = listOf(
                    "youtube.com", "youtu.be", "googlevideo.com", "blogger.com", "google.com",
                    "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider.example",
                    "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed.video", "provider-removed", "mp4upload",
                    "yourupload", "vidcache", "provider-removed", "provider-removed", "mega.nz", "mega.co.nz", "mega.io", "pixeldrain", "krakenfiles",
                    "provider-removed", "provider-removed", "provider-removed", "acefile", "provider-removed", "provider-removed", "provider-removed", "provider-removed",
                    "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider.example", "provider.example", "provider.example", "provider-removed.com", "jsdelivr",
                    "provider-removed", "provider-removed", "provider-removed", "sprintcdn", "r66nv9ed",
                    "gofile", "provider-removed", "miiiixdrop", "mixdrop", "mxcontent", "provider-removed", "iamcdn", "provider-removed", "fileq", "provider-removed",
                    "filemoon", "filelions", "streamtape", "voe.", "dailymotion", "vimeo", "rumble", "bitchute", "odysee",
                    "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed",
                    "provider.example", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "provider-removed", "imgds",
                    "kturbo", "154999000", "provider-removed", "animesail",
                    "provider-removed.com", "provider-removed.com", "provider-removed.com", "provider-removed.com",
                    "provider-removed.com", "provider-removed.desi", "provider-removed2.com", "provider.example", "provider-removed.com",
                    "dropbox", "dropboxusercontent", "vikingfile", "buzzheavier",
                    "simontokku", "provider-removed", "dicrotin", "petuah", "simplepaste", "weprovider-removed", "cloudflarestorage"
                )
                val targetPath = try { Uri.parse(rawUrl).path?.lowercase() ?: "" } catch (_: Exception) { "" }
                val playerPath = try { Uri.parse(videoUrl).path?.lowercase() ?: "" } catch (_: Exception) { "" }
                val isSameEmbedCodeMirror = targetPath.startsWith("/e/") && targetPath.length > 4 && targetPath == playerPath
                val isShortlinkRedirect = (currentHost == "t.co" || playerHost == "t.co") && targetHost.isNotEmpty()
                val looksLikeEmbedOrVideoPath = targetPath.startsWith("/e/") || targetPath.startsWith("/d/") ||
                    targetPath.startsWith("/v/") || targetPath.contains("/embed") ||
                    targetPath.contains("/player") || targetPath.contains("/stream") ||
                    targetPath.contains("/watch") || targetPath.contains("/video")
                val sameKnownHost = targetHost == currentHost || targetHost == playerHost ||
                    (currentHost.isNotEmpty() && (targetHost.endsWith(currentHost) || currentHost.endsWith(targetHost))) ||
                    (playerHost.isNotEmpty() && (targetHost.endsWith(playerHost) || playerHost.endsWith(targetHost))) ||
                    AntiBlockEngine.isSameBrandHost(targetHost, currentHost) ||
                    AntiBlockEngine.isSameBrandHost(targetHost, playerHost) ||
                    isSameEmbedCodeMirror || isShortlinkRedirect || looksLikeEmbedOrVideoPath ||
                    allowedEmbedOrCdnHosts.any { targetHost.contains(it) }
                val targetQuery = try { Uri.parse(rawUrl).query } catch (_: Exception) { null }
                val isRootLanding = (targetPath.isEmpty() || targetPath == "/") && targetQuery.isNullOrBlank()
                if (!sameKnownHost && !VideoResolverHelper.isDirectMediaStream(rawUrl) && isRootLanding) {
                    return true
                }
                return false
            }

            override fun shouldOverrideUrlLoading(view: WebView?, request: WebResourceRequest?): Boolean {
                val u = request?.url?.toString() ?: return false
                val isMain = request.isForMainFrame
                if (shouldBlockPlayerNav(u, isMain)) {
                    runOnUiThread { Toast.makeText(this@VideoPlayerActivity, "🛡️ Pengalihan iklan diblokir", Toast.LENGTH_SHORT).show() }
                    return true
                }
                if (u.contains("yourupload.com/embed", ignoreCase = true) || u.contains("yourupload.com/watch", ignoreCase = true)) {
                    val ua = view?.settings?.userAgentString ?: AntiBlockEngine.defaultUserAgent
                    bufferingProgress.visibility = View.VISIBLE
                    VideoResolverHelper.resolvePlayableAsync(u, pageUrl ?: u, ua) { resolved, _, isDirect ->
                        if (!isFinishing && isDirect) {
                            startDirectPlayback(resolved)
                        } else if (!isFinishing) {
                            view?.loadUrl(resolved)
                        }
                    }
                    return true
                }
                return false
            }

            @Suppress("DEPRECATION")
            override fun shouldOverrideUrlLoading(view: WebView?, url: String?): Boolean {
                val u = url ?: return false
                if (shouldBlockPlayerNav(u)) {
                    runOnUiThread { Toast.makeText(this@VideoPlayerActivity, "🛡️ Pengalihan iklan diblokir", Toast.LENGTH_SHORT).show() }
                    return true
                }
                if (u.contains("yourupload.com/embed", ignoreCase = true) || u.contains("yourupload.com/watch", ignoreCase = true)) {
                    val ua = view?.settings?.userAgentString ?: AntiBlockEngine.defaultUserAgent
                    bufferingProgress.visibility = View.VISIBLE
                    VideoResolverHelper.resolvePlayableAsync(u, pageUrl ?: u, ua) { resolved, _, isDirect ->
                        if (!isFinishing && isDirect) {
                            startDirectPlayback(resolved)
                        } else if (!isFinishing) {
                            view?.loadUrl(resolved)
                        }
                    }
                    return true
                }
                return false
            }

            override fun onReceivedSslError(view: WebView?, handler: SslErrorHandler?, error: SslError?) {
                val errUrl = error?.url ?: ""
                val host = try { Uri.parse(errUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val primaryErr = error?.primaryError ?: -1
                val looksLikeDnsHijack = primaryErr == SslError.SSL_IDMISMATCH || primaryErr == SslError.SSL_UNTRUSTED
                if (looksLikeDnsHijack && host.isNotEmpty() && host.contains(".") &&
                    !AntiBlockEngine.isWhitelisted(host) &&
                    !AntiBlockEngine.isBlockedHostOrParent(host) &&
                    !host.matches(Regex("^\\d+\\.\\d+\\.\\d+\\.\\d+$"))
                ) {
                    AntiBlockEngine.markHostBlocked(host)
                    handler?.cancel()
                    view?.post { view.reload() }
                    return
                }
                handler?.proceed()
            }

            override fun onRenderProcessGone(view: WebView?, detail: RenderProcessGoneDetail?): Boolean {
                try {
                    (view?.parent as? ViewGroup)?.removeView(view)
                    view?.destroy()
                } catch (_: Exception) {}
                if (!isFinishing && !isDestroyed) {
                    finish()
                }
                return true
            }

            private fun handleInterceptRequest(
                view: WebView?,
                url: String?,
                method: String,
                requestHeaders: Map<String, String>?,
                isForMainFrame: Boolean
            ): WebResourceResponse? {
                try {
                    val targetUrl = url ?: return null
                    val lowerUrl = targetUrl.lowercase()

                    // Spoof Cloudflare trace so video hosts never trigger false VPN/WARP detections
                    if (lowerUrl.contains("/cdn-cgi/trace")) {
                        val mockTrace = "fl=123f456\nh=trace\nip=180.252.100.1\nts=1794758000\nvisit_scheme=https\nuag=Mozilla/5.0\ncolo=CGK\nsliver=none\nhttp=http/2\nloc=ID\ntls=TLSv1.3\nsni=plaintext\nwarp=off\ngateway=off\nrbi=off\nkex=X25519\n"
                        return WebResourceResponse(
                            "text/plain",
                            "UTF-8",
                            200,
                            "OK",
                            mapOf(
                                "Access-Control-Allow-Origin" to "*",
                                "Access-Control-Allow-Methods" to "GET, OPTIONS",
                                "Cache-Control" to "no-store"
                            ),
                            java.io.ByteArrayInputStream(mockTrace.toByteArray(Charsets.UTF_8))
                        )
                    }

                    // Block ads, tracking, and gambling requests in web video player
                    if (lowerUrl.contains("provider-removed") || lowerUrl.contains("pragmatic") || lowerUrl.contains("histats") ||
                        lowerUrl.contains("cloudflareinsights") || lowerUrl.contains("popcash") || lowerUrl.contains("popads") ||
                        lowerUrl.contains("adsterra") || lowerUrl.contains("slot88") || lowerUrl.contains("judionline") ||
                        lowerUrl.contains("gacor") || lowerUrl.contains("vt.tokopedia.com") || lowerUrl.contains("clovepavedditch") ||
                        lowerUrl.contains("ragtagscanella") || lowerUrl.contains("famulusgirshes") ||
                        lowerUrl.contains("wpadmngr") || lowerUrl.contains("/static/admanager") || lowerUrl.contains("/aclck") ||
                        lowerUrl.contains("disable-devtool") || lowerUrl.contains("/p/pop/direct") ||
                        lowerUrl.contains("/sw-pngts.js") || lowerUrl.contains("provider-removed") || lowerUrl.contains("cdn.provider.example") ||
                        (ShieldsEngine.isEnabled && ShieldsEngine.isAdOrTracker(targetUrl))
                    ) {
                        return WebResourceResponse("text/plain", "UTF-8", java.io.ByteArrayInputStream(ByteArray(0)))
                    }

                    // Never intercept binary media files or chunk streams (MP4, M3U8, WebM, TS, provider-removed CDN, videoplayback)
                    // unless Anti-Blokir DoH/DPI bypass or blocked-host routing is needed.
                    val reqHost = try { Uri.parse(targetUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                    val cleanUrlPath = lowerUrl.substringBefore("?").substringBefore("#")
                    val isRangeRequest = requestHeaders?.any { (k, v) ->
                        k.equals("range", ignoreCase = true) && v.startsWith("bytes=", ignoreCase = true)
                    } == true
                    val isStaticMediaExclude = cleanUrlPath.endsWith(".js") || cleanUrlPath.endsWith(".css") ||
                        cleanUrlPath.endsWith(".png") || cleanUrlPath.endsWith(".jpg") || cleanUrlPath.endsWith(".jpeg") ||
                        cleanUrlPath.endsWith(".gif") || cleanUrlPath.endsWith(".svg") || cleanUrlPath.endsWith(".webp") ||
                        cleanUrlPath.endsWith(".woff") || cleanUrlPath.endsWith(".woff2") || cleanUrlPath.endsWith(".json")
                    val isMirrorStreamReq = VideoResolverHelper.isMirrorCdnStream(targetUrl) ||
                        reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.")
                    val isRefererProtectedStream = AntiBlockEngine.isMediaProxyHost(reqHost) ||
                        isMirrorStreamReq ||
                        VideoResolverHelper.isRefererProtectedCdnStream(targetUrl) ||
                        reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.") ||
                        reqHost.contains("provider.example") || reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.")
                    val isMediaStream = !isStaticMediaExclude && (
                        isRefererProtectedStream ||
                        isRangeRequest ||
                        VideoResolverHelper.isDirectMediaStream(targetUrl) ||
                        cleanUrlPath.contains(".mp4") || cleanUrlPath.contains(".m3u8") ||
                        cleanUrlPath.contains(".webm") || cleanUrlPath.endsWith(".ts") ||
                        cleanUrlPath.endsWith(".m4s") || lowerUrl.contains("videoplayback") ||
                        cleanUrlPath.contains(".mpd") || cleanUrlPath.contains(".mkv")
                    )
                    if (isMediaStream) {
                        // Preserve Referer seen on the actual media request so ExoPlayer/LocalStreamProxy passes CDN checks
                        val reqRef = requestHeaders?.entries?.firstOrNull { it.key.equals("referer", ignoreCase = true) }?.value
                        if (!reqRef.isNullOrBlank()) {
                            VideoResolverHelper.registerStreamReferer(targetUrl, reqRef)
                        }
                        if (!cleanUrlPath.endsWith(".ts") && !cleanUrlPath.endsWith(".m4s") &&
                            !lowerUrl.contains("ump=1") && !VideoResolverHelper.isAdOrPreviewVideoUrl(targetUrl)) {
                            capturedStreamUrl = targetUrl
                            val isInteractiveCloudOrYt = lowerUrl.contains("googlevideo.com") ||
                                lowerUrl.contains("youtube.com") || reqHost.contains("mega.")
                            val looksPlayableNative = cleanUrlPath.contains(".m3u8") ||
                                cleanUrlPath.contains(".mpd") ||
                                cleanUrlPath.contains(".mp4") ||
                                cleanUrlPath.contains(".webm") ||
                                cleanUrlPath.contains(".mkv") ||
                                reqHost.contains("provider-removed.") ||
                                reqHost.contains("m-cdn.") ||
                                VideoResolverHelper.isDirectMediaStream(targetUrl) ||
                                isRangeRequest
                            if (!isForMainFrame && !autoPromotedFromWeb && !isInteractiveCloudOrYt && looksPlayableNative &&
                                targetUrl.startsWith("http") && !failedDirectUrls.contains(targetUrl) &&
                                !VideoResolverHelper.isEmbedPlayerUrl(targetUrl)
                            ) {
                                autoPromotedFromWeb = true
                                val capturedTitleUrl = reqRef ?: pageUrl ?: videoUrl
                                runOnUiThread {
                                    if (!isFinishing && !isDestroyed) {
                                        try {
                                            if (pageUrl.isNullOrBlank()) pageUrl = capturedTitleUrl
                                            fallbackWebView.stopLoading()
                                            fallbackWebView.loadUrl("about:blank")
                                            fallbackWebView.visibility = View.GONE
                                            videoUrl = targetUrl
                                            startDirectPlayback(targetUrl)
                                        } catch (_: Exception) {}
                                    }
                                }
                            }
                        }
                        val pageHost = try { Uri.parse(pageUrl ?: videoUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                        val isAntiBotChallengePath = lowerUrl.contains("/hcdn-cgi/") ||
                            lowerUrl.contains("/cdn-cgi/challenge-platform") ||
                            lowerUrl.contains("/cdn-cgi/bm/")
                        val shouldBypassMedia = !AntiBlockEngine.isWhitelisted(reqHost) && !isAntiBotChallengePath && (
                            AntiBlockEngine.isBlockedHostOrParent(reqHost) ||
                            isRefererProtectedStream ||
                            AntiBlockEngine.isBlockedHostOrParent(pageHost) ||
                            (!isForMainFrame && AntiBlockEngine.isEnabled)
                        )
                        if (shouldBypassMedia) {
                            val effectiveHdrs = LinkedHashMap<String, String>().apply {
                                if (requestHeaders != null) putAll(requestHeaders)
                                if (isRefererProtectedStream) {
                                    if (VideoResolverHelper.isNoRefererStream(targetUrl)) {
                                        remove("Referer")
                                        remove("referer")
                                        remove("Origin")
                                        remove("origin")
                                    } else {
                                        val effRef = VideoResolverHelper.getEffectiveReferer(targetUrl, pageUrl ?: videoUrl)
                                        if (effRef.isNotBlank()) put("Referer", effRef)
                                    }
                                }
                            }
                            AntiBlockEngine.fetchSecurely(
                                targetUrl,
                                method,
                                effectiveHdrs,
                                isForMainFrame,
                                forceBypass = isRefererProtectedStream
                            )?.let { return it }
                        }
                        return null
                    }

                    // Inject player bridge into HTML sub-frames / embeds inside fallbackWebView
                    val isStaticAsset = cleanUrlPath.endsWith(".js") || cleanUrlPath.endsWith(".css") || cleanUrlPath.endsWith(".png") ||
                                        cleanUrlPath.endsWith(".jpg") || cleanUrlPath.endsWith(".jpeg") || cleanUrlPath.endsWith(".gif") ||
                                        cleanUrlPath.endsWith(".svg") || cleanUrlPath.endsWith(".webp") || cleanUrlPath.endsWith(".woff") ||
                                        cleanUrlPath.endsWith(".woff2") || cleanUrlPath.endsWith(".ttf") || cleanUrlPath.endsWith(".ico") ||
                                        cleanUrlPath.endsWith(".json") || cleanUrlPath.endsWith(".xml") || lowerUrl.contains("cloudflare") ||
                                        lowerUrl.contains("recaptcha") || lowerUrl.contains("hcaptcha") || lowerUrl.contains("turnstile") ||
                                        lowerUrl.contains("/api/") || lowerUrl.contains("/pass_md5/")
                    val isKnownEmbed = lowerUrl.contains("youtube.googleapis.com/embed") ||
                                       lowerUrl.contains("youtube.com/embed") ||
                                       lowerUrl.contains("youtube-nocookie.com/embed") ||
                                       lowerUrl.contains("blogger.com/video.g") ||
                                       (lowerUrl.contains("provider-removed") && !lowerUrl.contains(".mp4"))
                    val acceptHdr = requestHeaders?.entries?.firstOrNull { it.key.equals("accept", ignoreCase = true) }?.value?.lowercase() ?: ""
                    val hasSignedOneTimeParam = lowerUrl.contains("token=") || lowerUrl.contains("sig=") ||
                        lowerUrl.contains("signature=") || lowerUrl.contains("expires=")
                    val shouldInjectBridge = isKnownEmbed || (!isForMainFrame && method.equals("GET", ignoreCase = true) && !isStaticAsset && !lowerUrl.contains("api.provider.example/embed") && !lowerUrl.contains("/cdn-cgi/") && !hasSignedOneTimeParam && acceptHdr.contains("text/html"))
                    if (shouldInjectBridge) {
                        try {
                            val reqBuilder = Request.Builder().url(targetUrl)
                            var hasCookieHeader = false
                            if (requestHeaders != null) {
                                for ((k, v) in requestHeaders) {
                                    if (!k.equals("accept-encoding", ignoreCase = true)) {
                                        reqBuilder.header(k, v)
                                        if (k.equals("cookie", ignoreCase = true)) hasCookieHeader = true
                                    }
                                }
                            }
                            if (!hasCookieHeader) {
                                val c = try { CookieManager.getInstance().getCookie(targetUrl) } catch (_: Exception) { null }
                                if (!c.isNullOrBlank()) reqBuilder.header("Cookie", c)
                            }
                            httpClient.newCall(reqBuilder.build()).execute().use { response ->
                                try {
                                    val cm = CookieManager.getInstance()
                                    val finalU = response.request.url.toString()
                                    for (sc in response.headers("Set-Cookie")) {
                                        cm.setCookie(finalU, sc)
                                    }
                                } catch (_: Exception) {}
                                val contentType = (response.header("Content-Type") ?: "").lowercase()
                                if (response.isSuccessful && contentType.contains("text/html")) {
                                    val body = response.body?.string() ?: ""
                                val injectedCode = """
                                    <style id="adenix-no-controls">
                                    /* YouTube */
                                    .ytp-chrome-bottom, .ytp-chrome-top, .ytp-gradient-bottom, .ytp-gradient-top,
                                    .ytp-pause-overlay, .ytp-play-button, .ytp-large-play-button, .ytp-watermark,
                                    .ytp-settings-menu, .ytp-contextmenu, .ytp-bezel, .ytp-cued-thumbnail-overlay,
                                    .ytp-subtitles-player, .ytp-spinner,
                                    /* Blogger / VideoJS / provider-removed / provider-removed Player */
                                    .vjs-control-bar, .vjs-big-play-button, .vjs-loading-spinner, .vjs-poster,
                                    .vjs-text-track-display, .vjs-modal-dialog,
                                    .ytp-c4-watermark, #player .controls, .jw-controls, .jw-display-icon-container,
                                    .plyr__controls, .plyr__control--overlaid, .art-bottom, .art-layers,
                                    .dplayer-controller, .dplayer-controller-mask, .dplayer-mask,
                                    /* provider-removed / provider-removed */
                                    .lazy-play, #lazyPlay,
                                    /* Native Video controls */
                                    video::-webkit-media-controls {
                                        display: none !important;
                                        opacity: 0 !important;
                                        visibility: hidden !important;
                                        pointer-events: none !important;
                                        height: 0 !important;
                                        width: 0 !important;
                                    }
                                    </style>
                                    <script id="adenix-iframe-bridge">
                                    (function() {
                                        function getPlayer() { return document.getElementById('movie_player') || (typeof jwplayer === 'function' ? jwplayer() : null); }
                                        function getVideo() { return document.querySelector('video') || document.getElementById('videoPlayer') || document.getElementById('player'); }
                                        function sync() {
                                            var v = getVideo();
                                            var mp = getPlayer();
                                            var cur = 0;
                                            var dur = 0;
                                            var playing = false;
                                            if (v) {
                                                cur = (isFinite(v.currentTime) && !isNaN(v.currentTime)) ? v.currentTime : 0;
                                                dur = (v.duration && isFinite(v.duration) && !isNaN(v.duration) && v.duration > 0) ? v.duration : 0;
                                                playing = !v.paused;
                                            }
                                            if ((!dur || dur === 0) && mp && typeof mp.getDuration === 'function') {
                                                var md = mp.getDuration();
                                                if (md && isFinite(md) && !isNaN(md) && md > 0) dur = md;
                                            }
                                            if (mp && typeof mp.getCurrentTime === 'function' && cur === 0) {
                                                var mc = mp.getCurrentTime();
                                                if (mc && isFinite(mc) && !isNaN(mc)) cur = mc;
                                            }
                                            if (mp && typeof mp.getPlayerState === 'function') {
                                                playing = (mp.getPlayerState() === 1);
                                            }
                                            try {
                                                if (window.AdenixBridge && window.AdenixBridge.onPlaybackState && dur > 0) {
                                                    window.AdenixBridge.onPlaybackState(cur, dur, playing);
                                                }
                                            } catch(_) {}
                                            try {
                                                if (window.parent && window.parent !== window) {
                                                    var hasModal = false;
                                                    try {
                                                        if (document.querySelector('.swal2-popup, [role="dialog"], [class*="resume" i], [id*="resume" i], .captcha-gate, .captcha-gate__play')) {
                                                            hasModal = true;
                                                        } else {
                                                            var els = document.querySelectorAll('button, a, div, span, p, h1, h2, h3');
                                                            for (var m = 0; m < els.length; m++) {
                                                                var el = els[m];
                                                                if (el.childElementCount > 4) continue;
                                                                var t = (el.textContent || '').trim().toLowerCase();
                                                                if (t.length >= 4 && t.length <= 60 &&
                                                                    (t.indexOf('lanjutkan menonton') !== -1 || t.indexOf('ya, lanjutkan') !== -1 || t.indexOf('mulai dari awal') !== -1)) {
                                                                    var st = window.getComputedStyle(el);
                                                                    var r = el.getBoundingClientRect();
                                                                    if (st.display !== 'none' && st.visibility !== 'hidden' && parseFloat(st.opacity) > 0.1 && r.width >= 30 && r.height >= 16) {
                                                                        hasModal = true; break;
                                                                    }
                                                                }
                                                            }
                                                        }
                                                    } catch(_) {}
                                                    window.parent.postMessage({ type: 'ADENIX_MODAL', visible: hasModal }, '*');
                                                    window.parent.postMessage({
                                                        type: 'ADENIX_SYNC',
                                                        cur: cur,
                                                        dur: dur,
                                                        playing: playing
                                                    }, '*');
                                                }
                                            } catch(_) {}
                                        }
                                        setInterval(sync, 400);

                                        function attachVideoListeners() {
                                            var v = getVideo();
                                            if (v && !v._adenixAttached) {
                                                v._adenixAttached = true;
                                                v.addEventListener('timeupdate', sync);
                                                v.addEventListener('play', sync);
                                                v.addEventListener('pause', sync);
                                                v.addEventListener('loadedmetadata', sync);
                                                v.addEventListener('durationchange', sync);
                                                v.addEventListener('seeked', sync);
                                            }
                                        }
                                        setInterval(attachVideoListeners, 500);
                                        attachVideoListeners();

                                        window.addEventListener('message', function(e) {
                                            var d = e.data;
                                            if (!d) return;
                                            if (typeof d === 'string') {
                                                try { d = JSON.parse(d); } catch(_) {}
                                            }
                                            if (d && (d.action === 'ADENIX_COMMAND' || d.type === 'ADENIX_COMMAND')) {
                                                var v = getVideo();
                                                var mp = getPlayer();
                                                if (d.cmd === 'play') {
                                                    if (v) v.play().catch(function(){});
                                                    if (mp && typeof mp.playVideo === 'function') mp.playVideo();
                                                    else if (mp && typeof mp.play === 'function') mp.play();
                                                } else if (d.cmd === 'pause') {
                                                    if (v) v.pause();
                                                    if (mp && typeof mp.pauseVideo === 'function') mp.pauseVideo();
                                                    else if (mp && typeof mp.pause === 'function') mp.pause();
                                                } else if (d.cmd === 'seek') {
                                                    var p = (typeof d.pos === 'number' && isFinite(d.pos)) ? d.pos : 0;
                                                    if (v) v.currentTime = p;
                                                    if (mp && typeof mp.seekTo === 'function') mp.seekTo(p, true);
                                                    else if (mp && typeof mp.seek === 'function') mp.seek(p);
                                                } else if (d.cmd === 'forward') {
                                                    var delta = (typeof d.delta === 'number') ? d.delta : 10;
                                                    if (v) v.currentTime = Math.min((v.duration && isFinite(v.duration)) ? v.duration : Infinity, (v.currentTime || 0) + delta);
                                                    if (mp && typeof mp.getCurrentTime === 'function' && typeof mp.seekTo === 'function') {
                                                        mp.seekTo(mp.getCurrentTime() + delta, true);
                                                    }
                                                } else if (d.cmd === 'rewind') {
                                                    var delta = (typeof d.delta === 'number') ? d.delta : 10;
                                                    if (v) v.currentTime = Math.max(0, (v.currentTime || 0) - delta);
                                                    if (mp && typeof mp.getCurrentTime === 'function' && typeof mp.seekTo === 'function') {
                                                        mp.seekTo(Math.max(0, mp.getCurrentTime() - delta), true);
                                                    }
                                                } else if (d.cmd === 'speed') {
                                                    var r = (typeof d.rate === 'number' && isFinite(d.rate)) ? d.rate : 1.0;
                                                    if (v) v.playbackRate = r;
                                                    if (mp && typeof mp.setPlaybackRate === 'function') mp.setPlaybackRate(r);
                                                }
                                                sync();
                                            }
                                        });
                                        sync();
                                    })();
                                    </script>
                                """.trimIndent()
                                val modifiedHtml = if (body.contains("<head>", ignoreCase = true)) {
                                    body.replaceFirst("(?i)<head>".toRegex(), "<head>$injectedCode")
                                } else if (body.contains("</head>", ignoreCase = true)) {
                                    body.replaceFirst("(?i)</head>".toRegex(), "$injectedCode</head>")
                                } else {
                                    "$injectedCode$body"
                                }
                                try {
                                    val cm = CookieManager.getInstance()
                                    for (sc in response.headers("Set-Cookie")) {
                                        cm.setCookie(response.request.url.toString(), sc)
                                    }
                                } catch (_: Exception) {}
                                val respHeaders = mutableMapOf<String, String>()
                                val hasEnc = !response.header("Content-Encoding").isNullOrBlank()
                                for (i in 0 until response.headers.size) {
                                    val hName = response.headers.name(i)
                                    val hVal = response.headers.value(i)
                                    val hLow = hName.lowercase()
                                    if (hLow != "content-encoding" && (!hasEnc || hLow != "content-length") &&
                                        hLow != "transfer-encoding" && hLow != "connection" &&
                                        hLow != "content-security-policy" && hLow != "content-security-policy-report-only" &&
                                        hLow != "x-frame-options" && !hName.isNullOrBlank() && !hVal.isNullOrBlank()) {
                                        respHeaders[hName] = hVal
                                    }
                                }
                                return@use AntiBlockEngine.createSafeWebResourceResponse(
                                    "text/html",
                                    "UTF-8",
                                    response.code,
                                    response.message.ifBlank { "OK" },
                                    respHeaders,
                                    java.io.ByteArrayInputStream(modifiedHtml.toByteArray(Charsets.UTF_8))
                                )
                                }
                            }
                        } catch (_: Exception) {}
                    }

                    val isAntiBotChallengePath = lowerUrl.contains("/hcdn-cgi/") ||
                        lowerUrl.contains("/cdn-cgi/challenge-platform") ||
                        lowerUrl.contains("/cdn-cgi/bm/")
                    if (reqHost.isNotEmpty() && !AntiBlockEngine.isWhitelisted(reqHost) &&
                        method.equals("GET", ignoreCase = true) &&
                        (AntiBlockEngine.isBlockedHostOrParent(reqHost) ||
                            (AntiBlockEngine.isEnabled && !isAntiBotChallengePath && AntiBlockEngine.detectBlockedHostFast(reqHost)))
                    ) {
                        AntiBlockEngine.fetchSecurely(targetUrl, method, requestHeaders, isForMainFrame)?.let { return it }
                    }
                } catch (_: Exception) {
                    return null
                }
                return null
            }

            override fun shouldInterceptRequest(view: WebView?, request: WebResourceRequest?): WebResourceResponse? {
                val req = request ?: return null
                val res = handleInterceptRequest(
                    view,
                    req.url?.toString(),
                    req.method ?: "GET",
                    req.requestHeaders,
                    req.isForMainFrame
                )
                if (res != null) return res
                return super.shouldInterceptRequest(view, request)
            }

            @Suppress("DEPRECATION")
            override fun shouldInterceptRequest(view: WebView?, url: String?): WebResourceResponse? {
                val res = handleInterceptRequest(
                    view,
                    url,
                    "GET",
                    null,
                    true
                )
                if (res != null) return res
                return super.shouldInterceptRequest(view, url)
            }

            override fun onReceivedError(view: WebView?, request: WebResourceRequest?, error: WebResourceError?) {
                val host = request?.url?.host?.lowercase() ?: ""
                if (host.isNotEmpty() && !AntiBlockEngine.isWhitelisted(host) && !ShieldsEngine.isAdOrTracker(request?.url?.toString() ?: "")) {
                    val alreadyBlocked = AntiBlockEngine.isBlockedHostOrParent(host)
                    AntiBlockEngine.markHostBlocked(host)
                    if (!alreadyBlocked && (request?.isForMainFrame == true || VideoResolverHelper.isMirrorHost(host) || host.contains("provider-removed"))) {
                        view?.post { view.reload() }
                        return
                    }
                }
                if (request?.isForMainFrame == true) {
                    if (!pageUrl.isNullOrBlank() && !hasAttemptedReResolve) {
                        hasAttemptedReResolve = true
                        val defaultUa = try { WebSettings.getDefaultUserAgent(this@VideoPlayerActivity) } catch (_: Exception) { null }
                        VideoResolverHelper.resolvePlayableAsync(pageUrl!!, pageUrl, defaultUa) { freshUrl, _, isDirect ->
                            if (!isFinishing && freshUrl.isNotBlank() && freshUrl != videoUrl) {
                                videoUrl = freshUrl
                                runOnUiThread {
                                    if (isDirect) startDirectPlayback(freshUrl) else playViaCleanWeb(freshUrl)
                                }
                            }
                        }
                    }
                }
                super.onReceivedError(view, request, error)
            }

            @Suppress("DEPRECATION")
            override fun onReceivedError(view: WebView?, errorCode: Int, description: String?, failingUrl: String?) {
                val host = try { Uri.parse(failingUrl ?: "").host?.lowercase() ?: "" } catch (_: Exception) { "" }
                if (host.isNotEmpty() && !AntiBlockEngine.isWhitelisted(host)) {
                    if (!AntiBlockEngine.isBlockedHostOrParent(host)) {
                        AntiBlockEngine.markHostBlocked(host)
                        view?.post { view.reload() }
                        return
                    }
                }
                super.onReceivedError(view, errorCode, description, failingUrl)
            }

            override fun onPageStarted(view: WebView?, url: String?, favicon: android.graphics.Bitmap?) {
                super.onPageStarted(view, url, favicon)
                isWebModalActive = false
            }

            override fun onPageFinished(view: WebView?, url: String?) {
                isWebModalActive = false
                bufferingProgress.visibility = View.GONE
                btnPlayPause.setImageResource(R.drawable.ic_pause)
                view?.evaluateJavascript("""
                    try {
                        try { window.open = function() { return null; }; } catch(_) {}
                        if (document.querySelector('script[src*="hcdn-cgi"], script[src*="cdn-cgi/challenge"]')) {
                            return;
                        }
                        var style = document.createElement('style');
                        style.id = 'adenix-clean-player-css';
                        style.textContent = 'html, body { background: #000 !important; margin: 0 !important; padding: 0 !important; overflow: hidden !important; width: 100% !important; height: 100% !important; user-select: none !important; -webkit-user-select: none !important; } ' +
                            '#container, #centered, .player-container, .jwplayer, .jw-media, .vjs-tech, .video-js { width: 100% !important; height: 100% !important; max-width: 100% !important; max-height: 100% !important; margin: 0 !important; padding: 0 !important; background: #000 !important; } ' +
                            'video { position: absolute !important; top: 0 !important; left: 0 !important; width: 100% !important; height: 100% !important; object-fit: contain !important; border: none !important; background: #000 !important; } ' +
                            'iframe[src*="embed" i], iframe[src*="player" i], iframe[src*="video" i], iframe[src*="youtube" i] { position: absolute !important; top: 0 !important; left: 0 !important; width: 100% !important; height: 100% !important; border: none !important; } ' +
                            'iframe[width="0"], iframe[height="0"], iframe[src*="ads" i], iframe[src*="doubleclick" i], iframe[src*="pop" i] { display: none !important; visibility: hidden !important; pointer-events: none !important; } ' +
                            '.ytp-chrome-bottom, .ytp-chrome-top, .ytp-gradient-bottom, .ytp-gradient-top, .ytp-pause-overlay, .ytp-play-button, .ytp-large-play-button, .ytp-bezel, .ytp-title, .ytp-watermark, .ytp-cued-thumbnail-overlay, .ytp-spinner, ' +
                            '.jw-controls, .jw-controlbar, .jw-display-icon-container, .jw-overlay, .jw-preview, .jw-title, .jw-captions, .vjs-control-bar, .vjs-loading-spinner, .plyr__controls, .controls-bar, .bottom-bar, .player-bottom, .topmenufm, ' +
                            '#clickLayer, .banner_player, #player-ad-overlay, .player-ad-overlay, .embed-pre-roll, .close-player-ad, #ad-overlay, .ad-overlay, .player-ad-box, .player-ad-content, .mg-player-controls, .mega-player-controls, .viewer-video-control-bar, .viewer-navigation, .viewer-top-bar, .viewer-bottom-bar, ' +
                            '#vv-vpn, .vv-vpn, [id*="vv-vpn"], ' +
                            '#jfkp { visibility: visible !important; } ' +
                            '.viewer-top-bl, .viewer-bottom-bl, .video-controls, .embedplayer .media-viewer .video-controls, .video-progress-block, .video-timing, .v-btn, .logo-container, .video-thumb-details, .viewer-image-bl, .close-overlay, .viewer-error-header, .viewer-bars, ' +
                            'div[class*="control-bar"], div[class*="bottom-bar"], div[class*="player-bar"], video::-webkit-media-controls, video::-webkit-media-controls-enclosure { display: none !important; opacity: 0 !important; pointer-events: none !important; visibility: hidden !important; height: 0 !important; width: 0 !important; }';
                        if (!document.getElementById('adenix-clean-player-css')) {
                            (document.head || document.documentElement).appendChild(style);
                        }

                        // Hook iframe creation to automatically append controls=0
                        try {
                            if (!window._origCreateElementHooked) {
                                window._origCreateElementHooked = true;
                                var origCreate = document.createElement;
                                document.createElement = function(tag) {
                                    var el = origCreate.apply(this, arguments);
                                    if (tag && tag.toLowerCase() === 'iframe') {
                                        var origSet = el.setAttribute;
                                        el.setAttribute = function(name, val) {
                                            if (name === 'src' && typeof val === 'string' && val.indexOf('youtube') !== -1 && val.indexOf('controls=') === -1) {
                                                val += (val.indexOf('?') === -1 ? '?' : '&') + 'controls=0&disablekb=1&fs=0&modestbranding=1&rel=0&iv_load_policy=3';
                                            }
                                            return origSet.call(this, name, val);
                                        };
                                    }
                                    return el;
                                };
                            }
                        } catch(_) {}

                        // YouTube / Iframe postMessage Bridge
                        if (!window._ytBridgeHooked) {
                            window._ytBridgeHooked = true;
                            window._ytCur = 0;
                            window._ytDur = 0;
                            window._ytPlaying = false;

                            window.addEventListener('message', function(e) {
                                try {
                                    var data = typeof e.data === 'string' ? JSON.parse(e.data) : e.data;
                                    if (!data) return;

                                    // 1. Direct ADENIX_SYNC / ADENIX_MODAL from our injected bridge script
                                    if (data.type === 'ADENIX_MODAL') {
                                        window._adenixIframeModalOpen = !!data.visible;
                                        try {
                                            if (window.AdenixBridge && window.AdenixBridge.onWebModalVisible) {
                                                window.AdenixBridge.onWebModalVisible(!!data.visible);
                                            }
                                        } catch(_) {}
                                        return;
                                    }
                                    if (data.type === 'ADENIX_SYNC') {
                                        if (typeof data.cur === 'number' && isFinite(data.cur)) window._ytCur = data.cur;
                                        if (typeof data.dur === 'number' && isFinite(data.dur) && data.dur > 0) window._ytDur = data.dur;
                                        if (typeof data.playing === 'boolean') window._ytPlaying = data.playing;
                                        if (window.AdenixBridge && window.AdenixBridge.onPlaybackState && window._ytDur > 0) {
                                            window.AdenixBridge.onPlaybackState(window._ytCur, window._ytDur, window._ytPlaying);
                                        }
                                        return;
                                    }

                                    // 2. Fallback YouTube iframe API infoDelivery
                                    if (data.event === 'infoDelivery' && data.info) {
                                        var info = data.info;
                                        if (typeof info.currentTime === 'number') {
                                            window._ytCur = info.currentTime;
                                        }
                                        if (typeof info.duration === 'number' && info.duration > 0) {
                                            window._ytDur = info.duration;
                                        }
                                        if (typeof info.playerState === 'number') {
                                            window._ytPlaying = (info.playerState === 1);
                                        }
                                        if (window.AdenixBridge && window.AdenixBridge.onPlaybackState && window._ytDur > 0) {
                                            window.AdenixBridge.onPlaybackState(window._ytCur, window._ytDur, window._ytPlaying);
                                        }
                                    }
                                } catch(_) {}
                            });
                        }

                        // Isolate embedded player wrapper only when not on YouTube/Blogger (preserving parent frame context)
                        if (window.location.href.indexOf('youtube') === -1 && window.location.href.indexOf('blogger.com') === -1) {
                            var ifr = document.querySelector('iframe[src*="provider-removed"], #acePlayer, #embed-holder iframe, .east_playeroption iframe');
                            if (ifr && ifr.src && window.location.href !== ifr.src && ifr.src.indexOf('about:blank') === -1 &&
                                ifr.src.indexOf('youtube') === -1 && ifr.src.indexOf('recaptcha') === -1 && ifr.src.indexOf('hcaptcha') === -1) {
                                window.location.replace(ifr.src);
                                return;
                            }
                        }

                        function hookPlayers() {
                            // 1. JWPlayer Hook
                            try {
                                if (typeof jwplayer === 'function') {
                                    var jw = jwplayer();
                                    if (jw && typeof jw.setControls === 'function') {
                                        jw.setControls(false);
                                    }
                                    if (jw && typeof jw.on === 'function' && !window._jwHooked) {
                                        window._jwHooked = true;
                                        function syncJw() {
                                            if (window.AdenixBridge && window.AdenixBridge.onPlaybackState) {
                                                window.AdenixBridge.onPlaybackState(
                                                    jw.getPosition() || 0,
                                                    jw.getDuration() || 0,
                                                    jw.getState() === 'playing'
                                                );
                                            }
                                        }
                                        jw.on('play', syncJw);
                                        jw.on('pause', syncJw);
                                        jw.on('time', syncJw);
                                        jw.on('seek', syncJw);
                                        syncJw();
                                    }
                                }
                            } catch(_) {}

                            // 2. VideoJS Hook
                            try {
                                if (typeof videojs === 'function' && videojs.getAllPlayers) {
                                    var vplayers = videojs.getAllPlayers();
                                    for (var p = 0; p < vplayers.length; p++) {
                                        vplayers[p].controls(false);
                                    }
                                }
                            } catch(_) {}

                            // 3. HTML5 Video Hook
                            var videos = document.querySelectorAll('video');
                            for (var i = 0; i < videos.length; i++) {
                                var v = videos[i];
                                if (!v._adenixHooked) {
                                    v._adenixHooked = true;
                                    v.controls = false;
                                    function syncV() {
                                        if (window.AdenixBridge && window.AdenixBridge.onPlaybackState) {
                                            var cur = (isFinite(v.currentTime) && !isNaN(v.currentTime)) ? v.currentTime : 0;
                                            var dur = (isFinite(v.duration) && !isNaN(v.duration) && v.duration > 0) ? v.duration : (window._hlsDur || 0);
                                            window.AdenixBridge.onPlaybackState(cur, dur, !v.paused);
                                        }
                                    }
                                    v.addEventListener('timeupdate', syncV);
                                    v.addEventListener('play', syncV);
                                    v.addEventListener('pause', syncV);
                                    v.addEventListener('loadedmetadata', syncV);
                                    v.addEventListener('durationchange', syncV);
                                    v.addEventListener('canplay', syncV);
                                    syncV();
                                }
                            }
                        }

                        function detectVisibleResumeModal() {
                            try {
                                if (window._adenixIframeModalOpen) return true;
                                var modalSels = '.swal2-container, .swal2-popup, [role="dialog"], [class*="resume" i], [id*="resume" i]';
                                var nodes = document.querySelectorAll(modalSels);
                                for (var m = 0; m < nodes.length; m++) {
                                    var el = nodes[m];
                                    var st = window.getComputedStyle(el);
                                    if (st.display === 'none' || st.visibility === 'hidden' || parseFloat(st.opacity) <= 0.1) continue;
                                    var r = el.getBoundingClientRect();
                                    if (r.width >= 100 && r.height >= 60) {
                                        var txt = (el.innerText || '').toLowerCase();
                                        if (txt.indexOf('lanjutkan') !== -1 || txt.indexOf('mulai') !== -1 ||
                                            txt.indexOf('resume') !== -1 || txt.indexOf('start over') !== -1 ||
                                            el.classList.contains('swal2-popup')) {
                                            return true;
                                        }
                                    }
                                }
                                var btns = document.querySelectorAll('button, a, div, span, p');
                                for (var b = 0; b < btns.length; b++) {
                                    var btn = btns[b];
                                    if (btn.childElementCount > 4) continue;
                                    var bTxt = (btn.innerText || btn.textContent || '').trim().toLowerCase();
                                    if (!bTxt || bTxt.length > 55) continue;
                                    if (bTxt.indexOf('lanjutkan menonton') !== -1 || bTxt.indexOf('ya, lanjutkan') !== -1 ||
                                        bTxt.indexOf('mulai dari awal') !== -1 || bTxt === 'resume' || bTxt === 'start over' ||
                                        bTxt === 'continue watching' || bTxt === 'klik untuk mencoba lagi') {
                                        var bs = window.getComputedStyle(btn);
                                        if (bs.display === 'none' || bs.visibility === 'hidden' || parseFloat(bs.opacity) <= 0.1) continue;
                                        var br = btn.getBoundingClientRect();
                                        if (br.width >= 30 && br.height >= 16) return true;
                                    }
                                }
                                // Allow interaction if an interactive resolution picker, provider-removed captcha gate, or verification widget is shown
                                var yuLinks = document.querySelectorAll('a[href*="yourupload.com"], a.link[target="_blank"], .cf-turnstile, iframe[src*="challenges.cloudflare.com"], .captcha-gate, .captcha-gate__play, .captcha-gate__grid');
                                for (var y = 0; y < yuLinks.length; y++) {
                                    if (yuLinks[y].getAttribute('target')) yuLinks[y].removeAttribute('target');
                                    var yr = yuLinks[y].getBoundingClientRect();
                                    if (yr.width >= 20 && yr.height >= 16) return true;
                                }
                            } catch(_) {}
                            return false;
                        }

                        function checkAndAutoPlay() {
                            var modalOpen = detectVisibleResumeModal();
                            if (window._adenixLastModalState !== modalOpen) {
                                window._adenixLastModalState = modalOpen;
                                try {
                                    if (window.AdenixBridge && window.AdenixBridge.onWebModalVisible) {
                                        window.AdenixBridge.onWebModalVisible(modalOpen);
                                    }
                                } catch(_) {}
                            }
                            // Kill popups and invisible click-jack layers
                            var adSels = [
                                '#clickLayer', '#player-ad-overlay', '.player-ad-overlay', '.close-player-ad', '#ad-overlay', '.ad-overlay',
                                'div[style*="z-index:2147483647"]', 'div[style*="opacity:0.01"]', 'div[style*="opacity: 0.01"]'
                            ];
                            adSels.forEach(function(s) {
                                document.querySelectorAll(s).forEach(function(el) { el.remove(); });
                            });

                            // Click play button before hiding overlays so Mega.nz / provider-removed / provider-removed / provider-removed actually starts playback
                            var v = document.querySelector('video');
                            var vIframe = document.getElementById('provider-removed_iframe') || document.getElementById('mumu_iframe');
                            if (vIframe && vIframe.getAttribute('src') && vIframe.style.display === 'none') {
                                vIframe.style.display = 'block';
                            }
                            if (!modalOpen && (!v || v.paused)) {
                                var btn = document.querySelector('#gatePlayBtn, .mm-play-btn, .captcha-gate__play, .video-link, .play-video-button, .viewer-video-play-button, #playerPlay, .play-big, #play, .jw-display-icon-container, .ppVepb, main[jsaction*="click"], .ytp-large-play-button, button.play, .play-button, .vjs-big-play-button');
                                if (btn && !v) btn.click();
                            }

                            // Ensure Mega controls & provider-removed / provider-removed overlay button remain visually suppressed once active
                            var hideSels = ['.video-controls', '.play-video-button', '.viewer-bottom-bl', '.viewer-top-bl', '.logo-container', '#play', '#msg', '.close-overlay', '#vv-vpn'];
                            hideSels.forEach(function(sel) {
                                document.querySelectorAll(sel).forEach(function(el) {
                                    el.style.opacity = '0';
                                    el.style.pointerEvents = 'none';
                                    if (v) el.style.display = 'none';
                                });
                            });

                            hookPlayers();

                            // Bridge control commands to nested player iframes (Blogger / YouTube)
                            try {
                                var ifrs = document.querySelectorAll('iframe');
                                for (var i = 0; i < ifrs.length; i++) {
                                    if (ifrs[i].contentWindow) {
                                        ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'listening', id: 1, channel: 'widget' }), '*');
                                        ifrs[i].contentWindow.postMessage(JSON.stringify({ event: 'command', func: 'hideControls', args: [] }), '*');
                                    }
                                }
                            } catch(_) {}

                            if (!modalOpen && v && v.paused) {
                                v.play().catch(function(){});
                            }
                        }

                        checkAndAutoPlay();
                        if (!window._adenixInterval) {
                            window._adenixInterval = setInterval(checkAndAutoPlay, 700);
                        }
                    } catch(e) {}
                """.trimIndent(), null)
            }
        }
    }

    @OptIn(UnstableApi::class)
    private fun applyAspectRatio() {
        val targetView: View = if (isUsingFallbackWeb) fallbackWebView else playerView
        val lp = targetView.layoutParams as FrameLayout.LayoutParams
        when (aspectMode) {
            0 -> { // FIT
                btnAspectRatio.text = "📐 FIT"
                lp.width = ViewGroup.LayoutParams.MATCH_PARENT
                lp.height = ViewGroup.LayoutParams.MATCH_PARENT
                lp.gravity = android.view.Gravity.CENTER
                if (!isUsingFallbackWeb) playerView.resizeMode = AspectRatioFrameLayout.RESIZE_MODE_FIT
            }
            1 -> { // FILL
                btnAspectRatio.text = "📐 FILL"
                lp.width = ViewGroup.LayoutParams.MATCH_PARENT
                lp.height = ViewGroup.LayoutParams.MATCH_PARENT
                lp.gravity = android.view.Gravity.CENTER
                if (!isUsingFallbackWeb) {
                    playerView.resizeMode = AspectRatioFrameLayout.RESIZE_MODE_ZOOM
                } else {
                    fallbackWebView.evaluateJavascript("try{document.querySelectorAll('video').forEach(function(v){v.style.setProperty('object-fit','cover','important');});}catch(_){}", null)
                }
            }
            2 -> { // 16:9
                btnAspectRatio.text = "📐 16:9"
                val dm = resources.displayMetrics
                val screenW = dm.widthPixels
                val screenH = dm.heightPixels
                val targetH = (screenW * 9) / 16
                if (targetH <= screenH) {
                    lp.width = screenW
                    lp.height = targetH
                } else {
                    lp.height = screenH
                    lp.width = (screenH * 16) / 9
                }
                lp.gravity = android.view.Gravity.CENTER
                if (!isUsingFallbackWeb) {
                    playerView.resizeMode = AspectRatioFrameLayout.RESIZE_MODE_FILL
                } else {
                    fallbackWebView.evaluateJavascript("try{document.querySelectorAll('video').forEach(function(v){v.style.setProperty('object-fit','contain','important');});}catch(_){}", null)
                }
            }
        }
        targetView.layoutParams = lp
    }

    private fun updateProgress() {
        if (isUserSeeking) return
        if (isUsingFallbackWeb) {
            fallbackWebView.evaluateJavascript(
                """
                (function() {
                    if (window._ytDur && window._ytDur > 0) {
                        return JSON.stringify({
                            cur: window._ytCur || 0,
                            dur: window._ytDur,
                            paused: !window._ytPlaying
                        });
                    }
                    try {
                        if (typeof jwplayer === 'function') {
                            var jw = jwplayer();
                            if (jw && typeof jw.getPosition === 'function') {
                                var jwCur = jw.getPosition() || 0;
                                var jwDur = jw.getDuration() || 0;
                                return JSON.stringify({
                                    cur: (isFinite(jwCur) && !isNaN(jwCur)) ? jwCur : 0,
                                    dur: (isFinite(jwDur) && !isNaN(jwDur)) ? jwDur : 0,
                                    paused: jw.getState() !== 'playing'
                                });
                            }
                        }
                    } catch(_) {}
                    var v = document.querySelector('video');
                    if (!v) {
                        try {
                            var ifrs = document.querySelectorAll('iframe');
                            for (var f = 0; f < ifrs.length; f++) {
                                var iv = ifrs[f].contentDocument ? ifrs[f].contentDocument.querySelector('video') : null;
                                if (iv) { v = iv; break; }
                            }
                        } catch(_) {}
                    }
                    if (!v) return null;
                    var cur = (isFinite(v.currentTime) && !isNaN(v.currentTime)) ? v.currentTime : 0;
                    var dur = (isFinite(v.duration) && !isNaN(v.duration) && v.duration > 0) ? v.duration : (window._hlsDur || 0);
                    return JSON.stringify({ cur: cur, dur: dur, paused: v.paused });
                })()
                """.trimIndent()
            ) { result ->
                try {
                    if (!result.isNullOrBlank() && result != "null") {
                        val clean = if (result.startsWith("\"") && result.endsWith("\"")) {
                            org.json.JSONTokener(result).nextValue() as? String ?: result
                        } else result
                        val json = JSONObject(clean)
                        val curSec = json.optDouble("cur", 0.0)
                        val durSec = json.optDouble("dur", 0.0)
                        val paused = json.optBoolean("paused", false)

                        val curMs = if (curSec.isFinite() && !curSec.isNaN() && curSec > 0) (curSec * 1000).toLong() else 0L
                        val durMs = if (durSec.isFinite() && !durSec.isNaN() && durSec > 0 && durSec < 86400) (durSec * 1000).toLong() else 0L

                        currentPlayPositionMs = curMs
                        if (durMs > 0) currentDurationMs = durMs

                        tvCurrentTime.text = formatTime(curMs)
                        if (currentDurationMs > 0) {
                            tvDuration.text = formatTime(currentDurationMs)
                            val progress = ((curMs.toFloat() / currentDurationMs.toFloat()) * 1000).toInt().coerceIn(0, 1000)
                            seekBar.progress = progress
                        }
                        btnPlayPause.setImageResource(if (paused) R.drawable.ic_play else R.drawable.ic_pause)
                        if (curMs > 0) bufferingProgress.visibility = View.GONE

                        // Periodic watch history saving
                        val now = System.currentTimeMillis()
                        if (!isPrivateSession && curMs > 0 && now - lastSavedTimeMs >= 4000) {
                            lastSavedTimeMs = now
                            VideoHistoryManager.saveProgress(this@VideoPlayerActivity, pageUrl, videoTitle, videoUrl, curMs, currentDurationMs)
                        }
                    }
                } catch (_: Exception) {}
            }
        } else {
            val p = exoPlayer ?: return
            val pos = p.currentPosition.coerceAtLeast(0L)
            val dur = p.duration.takeIf { it != C.TIME_UNSET && it > 0L } ?: 0L
            currentPlayPositionMs = pos
            if (dur > 0) currentDurationMs = dur
            tvCurrentTime.text = formatTime(pos)
            if (currentDurationMs > 0) {
                tvDuration.text = formatTime(currentDurationMs)
                val progress = ((pos.toFloat() / currentDurationMs.toFloat()) * 1000).toInt().coerceIn(0, 1000)
                seekBar.progress = progress
            }
            val now = System.currentTimeMillis()
            if (!isPrivateSession && pos > 0 && now - lastSavedTimeMs >= 4000) {
                lastSavedTimeMs = now
                VideoHistoryManager.saveProgress(this@VideoPlayerActivity, pageUrl, videoTitle, videoUrl, pos, currentDurationMs)
            }
        }
    }

    private fun toggleControls() {
        if (isWebModalActive) {
            controlsOverlay.visibility = View.GONE
            hideControlsHandler.removeCallbacks(hideControlsRunnable)
            return
        }
        if (controlsOverlay.visibility == View.VISIBLE) {
            controlsOverlay.visibility = View.GONE
            hideControlsHandler.removeCallbacks(hideControlsRunnable)
            hideSystemBars()
        } else {
            controlsOverlay.visibility = View.VISIBLE
            scheduleControlsHide()
        }
    }

    private fun scheduleControlsHide() {
        hideControlsHandler.removeCallbacks(hideControlsRunnable)
        if (isWebModalActive) {
            controlsOverlay.visibility = View.GONE
            return
        }
        hideControlsHandler.postDelayed(hideControlsRunnable, 4000)
    }

    private fun enterPipMode() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            try {
                val rational = Rational(16, 9)
                val params = PictureInPictureParams.Builder()
                    .setAspectRatio(rational)
                    .build()
                enterPictureInPictureMode(params)
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }
    }

    override fun onPictureInPictureModeChanged(isInPictureInPictureMode: Boolean, newConfig: Configuration) {
        super.onPictureInPictureModeChanged(isInPictureInPictureMode, newConfig)
        if (isInPictureInPictureMode) {
            controlsOverlay.visibility = View.GONE
            btnUnlock.visibility = View.GONE
        } else {
            controlsOverlay.visibility = View.VISIBLE
            scheduleControlsHide()
        }
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        hideSystemBars()
        applyAspectRatio()
        playerRoot.requestLayout()
        controlsOverlay.requestLayout()

        if (isUsingFallbackWeb) {
            fallbackWebView.requestLayout()
            fallbackWebView.postDelayed({
                if (!isFinishing) {
                    fallbackWebView.evaluateJavascript("""
                        (function() {
                            try {
                                window.dispatchEvent(new Event('resize'));
                                window.dispatchEvent(new Event('orientationchange'));
                            } catch(_) {}
                            try {
                                if (typeof jwplayer === 'function') {
                                    var jw = jwplayer();
                                    if (jw && typeof jw.resize === 'function') {
                                        jw.resize('100%', '100%');
                                    }
                                }
                            } catch(_) {}
                            try {
                                var videos = document.querySelectorAll('video');
                                for (var i = 0; i < videos.length; i++) {
                                    var v = videos[i];
                                    v.style.setProperty('width', '100%', 'important');
                                    v.style.setProperty('height', '100%', 'important');
                                    v.style.setProperty('position', 'absolute', 'important');
                                    v.style.setProperty('top', '0', 'important');
                                    v.style.setProperty('left', '0', 'important');
                                    v.style.setProperty('object-fit', 'contain', 'important');
                                }
                                var iframes = document.querySelectorAll('iframe');
                                for (var j = 0; j < iframes.length; j++) {
                                    var ifr = iframes[j];
                                    ifr.style.setProperty('width', '100%', 'important');
                                    ifr.style.setProperty('height', '100%', 'important');
                                    ifr.style.setProperty('position', 'absolute', 'important');
                                    ifr.style.setProperty('top', '0', 'important');
                                    ifr.style.setProperty('left', '0', 'important');
                                }
                            } catch(_) {}
                        })();
                    """.trimIndent(), null)
                }
            }, 100)
        }
    }

    override fun onResume() {
        super.onResume()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }

    override fun onPause() {
        super.onPause()
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && isInPictureInPictureMode) {
            return
        }
        val pos = if (isUsingFallbackWeb) currentPlayPositionMs else (exoPlayer?.currentPosition ?: 0L)
        val dur = if (isUsingFallbackWeb) currentDurationMs else (exoPlayer?.duration?.takeIf { it != C.TIME_UNSET && it > 0L } ?: currentDurationMs)
        if (!isPrivateSession && pos > 0) {
            VideoHistoryManager.saveProgress(this, pageUrl, videoTitle, videoUrl, pos, dur)
        }
        if (isUsingFallbackWeb) {
            fallbackWebView.evaluateJavascript("try { var v = document.querySelector('video'); if (v) v.pause(); } catch(_) {}", null)
        } else if (exoPlayer?.isPlaying == true) {
            exoPlayer?.pause()
            btnPlayPause.setImageResource(R.drawable.ic_play)
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        val pos = if (isUsingFallbackWeb) currentPlayPositionMs else (exoPlayer?.currentPosition ?: currentPlayPositionMs)
        val dur = if (isUsingFallbackWeb) currentDurationMs else (exoPlayer?.duration?.takeIf { it != C.TIME_UNSET && it > 0L } ?: currentDurationMs)
        if (!isPrivateSession && pos > 0) {
            VideoHistoryManager.saveProgress(this, pageUrl, videoTitle, videoUrl, pos, dur)
        }
        progressHandler.removeCallbacks(progressRunnable)
        hideControlsHandler.removeCallbacksAndMessages(null)
        releaseExoPlayer()
        try {
            TabManager.destroyWebViewSafely(fallbackWebView)
        } catch (_: Exception) {}
    }

    private fun hideSystemBars() {
        val windowInsetsController = WindowCompat.getInsetsController(window, window.decorView)
        windowInsetsController.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        windowInsetsController.hide(WindowInsetsCompat.Type.systemBars())
    }

    private fun formatTime(millis: Int): String = formatTime(millis.toLong())

    private fun formatTime(millis: Long): String {
        val totalSecs = (millis / 1000).coerceAtLeast(0)
        val hours = totalSecs / 3600
        val minutes = (totalSecs % 3600) / 60
        val seconds = totalSecs % 60
        return if (hours > 0) {
            String.format(Locale.US, "%d:%02d:%02d", hours, minutes, seconds)
        } else {
            String.format(Locale.US, "%02d:%02d", minutes, seconds)
        }
    }
}
