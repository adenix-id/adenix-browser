package biz.adenix.browser

import android.annotation.SuppressLint
import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.widget.ProgressBar
import android.text.Editable
import android.text.TextWatcher
import android.view.Gravity
import android.view.KeyEvent
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.webkit.*
import androidx.webkit.ScriptHandler
import androidx.webkit.WebSettingsCompat
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import android.net.http.SslError
import android.widget.BaseAdapter
import android.widget.CheckBox
import android.widget.EditText
import android.widget.ImageButton
import android.widget.ImageView
import android.app.ProgressDialog
import android.content.pm.ActivityInfo
import android.widget.FrameLayout
import android.widget.ListView
import android.widget.PopupWindow
import android.Manifest
import android.app.PictureInPictureParams
import android.util.Rational
import android.content.pm.PackageManager
import android.widget.TextView
import android.widget.Toast
import android.provider.MediaStore
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.view.ContextThemeWrapper
import androidx.appcompat.widget.PopupMenu
import org.json.JSONObject
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.ItemTouchHelper
import androidx.recyclerview.widget.RecyclerView
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import biz.adenix.browser.databinding.ActivityMainBinding
import java.io.ByteArrayInputStream
import java.io.File

open class MainActivity : AppCompatActivity() {

    companion object {
        var activeInstance: MainActivity? = null
        const val EXTRA_CLEAN_INCOGNITO_URL = "extra_clean_incognito_url"

        /**
         * Universal document-start script installed across ALL frames (main page + cross-origin video iframes)
         * when WebViewFeature.DOCUMENT_START_SCRIPT is supported, and reused as fallback if unavailable.
         * Strips clickjack overlays on first tap, blocks popunders before scripts run, hides floating banners,
         * and detects playable <video> sources inside nested cross-origin embeds.
         */
        fun buildUniversalShieldsDocStartScript(
            allowNewTabDefault: Boolean = true,
            isPlayerFallback: Boolean = false
        ): String {
            val allowNewTabJs = if (allowNewTabDefault) "true" else "false"
            val fallbackJs = if (isPlayerFallback) "true" else "false"
            return """
                (function() {
                    if (typeof window._adenix_shields_on === 'undefined') window._adenix_shields_on = true;
                    if (typeof window._adenix_allow_new_tab === 'undefined') window._adenix_allow_new_tab = $allowNewTabJs;
                    window._adenix_is_player_fallback = $fallbackJs;

                    var curHost = '';
                    try { curHost = (window.location && window.location.hostname ? window.location.hostname : '').toLowerCase(); } catch(_) {}
                    function isHostMatch(h, base) {
                        return h === base || (h.length > base.length + 1 && h.slice(-(base.length + 1)) === '.' + base);
                    }
                    var isSafeUtilityOrigin =
                        curHost.indexOf('recaptcha') !== -1 ||
                        curHost.indexOf('hcaptcha') !== -1 ||
                        curHost.indexOf('challenges.cloudflare.com') !== -1 ||
                        curHost.indexOf('accounts.google.com') !== -1 ||
                        curHost.indexOf('appleid.apple.com') !== -1 ||
                        curHost.indexOf('gstatic.com') !== -1 ||
                        curHost.indexOf('paypal.com') !== -1 ||
                        curHost.indexOf('stripe.com') !== -1 ||
                        isHostMatch(curHost, 'chatgpt.com') ||
                        isHostMatch(curHost, 'chatgpt.site') ||
                        isHostMatch(curHost, 'openai.com') ||
                        isHostMatch(curHost, 'oaistatic.com') ||
                        isHostMatch(curHost, 'oaiusercontent.com') ||
                        isHostMatch(curHost, 'claude.ai') ||
                        isHostMatch(curHost, 'anthropic.com') ||
                        isHostMatch(curHost, 'gemini.google.com') ||
                        isHostMatch(curHost, 'perplexity.ai') ||
                        isHostMatch(curHost, 'deepseek.com') ||
                        isHostMatch(curHost, 'auth0.com') ||
                        isHostMatch(curHost, 'microsoftonline.com') ||
                        isHostMatch(curHost, 'live.com') ||
                        (curHost.indexOf('youtube.com') !== -1 || curHost.indexOf('youtu.be') !== -1 || curHost.indexOf('youtube-nocookie.com') !== -1);

                    if (isSafeUtilityOrigin) return;

                    // Neutralize common anti-adblock bait variables so streaming players unlock without showing ads
                    try {
                        if (typeof window.canRunAds === 'undefined') window.canRunAds = true;
                        if (typeof window.isAdBlockActive === 'undefined') window.isAdBlockActive = false;
                        if (typeof window.adblock === 'undefined') window.adblock = false;
                        if (typeof window.adsbygoogle === 'undefined') {
                            window.adsbygoogle = [];
                            window.adsbygoogle.loaded = true;
                        }
                        if (typeof window.TSVideoInstantMessage === 'undefined') window.TSVideoInstantMessage = function() {};
                        if (typeof window.TSVideoShorts === 'undefined') window.TSVideoShorts = function() {};
                    } catch(_) {}

                    function getBrandCore(h) {
                        if (!h) return '';
                        var clean = String(h).toLowerCase().replace(/^(www|m)\./, '');
                        var pts = clean.split('.').filter(Boolean);
                        if (pts.length < 2) return '';
                        var twoPart = { co:1, com:1, net:1, org:1, go:1, ac:1, or:1, web:1, my:1, sch:1 };
                        if (pts.length >= 3 && pts[pts.length - 1].length === 2 && twoPart[pts[pts.length - 2]]) {
                            return pts[pts.length - 3];
                        }
                        return pts[pts.length - 2];
                    }
                    function isSameSiteOrBrand(th) {
                        if (!th || !curHost) return false;
                        var a = th.toLowerCase();
                        if (a === curHost || a.endsWith('.' + curHost) || curHost.endsWith('.' + a)) return true;
                        var ba = getBrandCore(a), bc = getBrandCore(curHost);
                        return ba.length >= 4 && ba === bc;
                    }

                    if (window._adenix_docstart_installed) {
                        if (window._adenix_purge_all) {
                            try { window._adenix_purge_all(); } catch(_) {}
                        }
                        return;
                    }
                    window._adenix_docstart_installed = true;
                    window._adenix_block_pop_until = 0;

                    var adPatterns = [
                        'adsterra', 'monetag', 'propeller', 'onclickads', 'onclickalgo', 'onclickperformance', 'onclickmega', 'onclkds', 'popads', 'popcash',
                        'popunder', 'highcpm', 'alwingulla', 'exdynsrv', 'exosrv', 'hilltopads', 'clickadu',
                        'directrev', 'trafficstars', 'trafficjunky', 'yelloads', 'shorte.st', 'linkvertise',
                        'adtrue', 'admaven', 'yllix', 'adxadserv', 'juicyads', 'exoclick',
                        'adcash', 'revenuehits', 'infolinks', 'bidvertiser', 'bet365', '1xbet',
                        'parimatch', 'melbet', 'dafabet', 'doubleclick', 'adnxs', 'googlesyndication',
                        'googleadservices', 'adservice.google', 'mgid', 'adskeeper', 'tsyndicate', 'magsrv',
                        'realsrv', 'acscdn', 'rtmark', 'pushame', 'notifpush', 'slot88', 'judionline', 'gacor', 'maxwin', 'togel',
                        'shopee.co.id', 'spf.shopee.co.id', 'shope.ee', 'c.lazada.', 'tokopedia.link', 'vt.tokopedia.com', 'invol.co', 'accesstrade',
                        'provider.example',
                        'ragtagscanella', 'famulusgirshes', 'wpadmngr', 'metricswpsh', 'clck.ru',
                        'hdbtop', 'dodgyfactoid', 'acclaimedbread', 'chubbyexemplary', 'sangley', 'runative',
                        'clovepavedditch', 'bauval.org', 'decafeligiblyhad', 'morphify',
                        'llvpn.com', 'provider-removed', 'provider-removed', 'jads.co', 'provider.example', 'provider.example', 'provider.example', 'provider.example', 'provider.example',
                        'provider.example', 'provider.example', 'provider.example', 'provider.example', 'provider.example',
                        'stripchat', 'chaturbate', 'bongacams', 'camsoda', 'cam4', 'livejasmin', 'jerkmate', 'hooligart', 'coomeet',
                        'betteradsystem', 'provider-removed', 'provider-removed', 'provider-removed', 'provider.example', 'provider-removed', 'provider.example', 'provider.example', 'provider.example',
                        'provider-removed', 'provider-removed', 'cdn.provider.example', 'provider-removed', 'pragmaticplay', 'provider-removed', 'provider-removed',
                        'provider-removed', 'provider-removed', '/lv/esnk/', '/sdk/v1/dd.p.js', 'video.instant.message',
                        'vast/', '/vast', 'doubleverify', 'moatads', 'crwdcntrl'
                    ];

                    function isOAuthUrl(s) {
                        try {
                            var uh = new URL(String(s), window.location.href).hostname.toLowerCase();
                            if (uh === 'accounts.google.com' || uh === 'appleid.apple.com' ||
                                uh === 'twitter.com' || uh.endsWith('.twitter.com') ||
                                uh === 'x.com' || uh.endsWith('.x.com') ||
                                uh === 'auth.openai.com' || uh === 'auth0.openai.com' ||
                                uh === 'auth0.com' || uh.endsWith('.auth0.com') ||
                                uh.indexOf('login.microsoftonline.') !== -1 ||
                                (uh === 'github.com' && String(s).toLowerCase().indexOf('login') !== -1)) {
                                return true;
                            }
                        } catch(_) {}
                        var sl = String(s).toLowerCase();
                        return sl.indexOf('oauth') !== -1;
                    }

                    function isAdPopupUrl(u) {
                        if (!u) return true;
                        var s = String(u).toLowerCase().trim();
                        if (!s || s === 'about:blank' || s.indexOf('javascript:') === 0) return true;
                        if (isOAuthUrl(s)) {
                            return false;
                        }
                        for (var i = 0; i < adPatterns.length; i++) {
                            if (s.indexOf(adPatterns[i]) !== -1) return true;
                        }
                        if (/[a-f0-9]{32}\.js/i.test(s)) return true;
                        if (/https?:\/\/[a-f0-9]{8,16}\.[a-f0-9]{8,16}\.[a-z]{2,4}/i.test(s)) return true;
                        return false;
                    }

                    function isExplicitAdAnchorHref(rawHref) {
                        if (!rawHref) return false;
                        var s = String(rawHref).toLowerCase().trim();
                        if (!s || s.charAt(0) === '#' || s.indexOf('javascript:') === 0 || s === 'about:blank') return false;
                        return isAdPopupUrl(s);
                    }

                    function isAllowedVideoPopupTarget(uStr) {
                        if (!uStr) return false;
                        var s = String(uStr).toLowerCase();
                        return s.indexOf('.mp4') !== -1 || s.indexOf('.m3u8') !== -1 || s.indexOf('.mpd') !== -1 ||
                            s.indexOf('/e/') !== -1 || s.indexOf('/v/') !== -1 || s.indexOf('/d/') !== -1 ||
                            s.indexOf('/embed') !== -1 || s.indexOf('/player') !== -1 || s.indexOf('/watch') !== -1 ||
                            s.indexOf('/stream') !== -1 || s.indexOf('provider-removed') !== -1 || s.indexOf('provider-removed') !== -1 ||
                            s.indexOf('provider-removed') !== -1 || s.indexOf('provider-removed') !== -1 || s.indexOf('filemoon') !== -1 ||
                            s.indexOf('filelions') !== -1 || s.indexOf('provider-removed') !== -1 || s.indexOf('provider-removed') !== -1 ||
                            s.indexOf('provider-removed') !== -1 || s.indexOf('provider-removed') !== -1 || s.indexOf('mega.nz') !== -1 ||
                            s.indexOf('pixeldrain') !== -1 || s.indexOf('gofile') !== -1 || s.indexOf('mediafire') !== -1;
                    }

                    function makeDummyWindow() {
                        var noop = function() {};
                        var dummyDoc = { open: noop, write: noop, writeln: noop, close: noop, createElement: function() { return { style: {} }; } };
                        // Return closed:false so anti-adblock / popunder scripts do not raise error dialogs or stall video playback
                        return { focus: noop, blur: noop, close: noop, closed: false, opener: null, document: dummyDoc, location: { href: '' }, postMessage: noop };
                    }

                    function isSubframe() {
                        try { return window.self !== window.top; } catch(_) { return true; }
                    }

                    function isOnStreamingPage() {
                        if (isSubframe()) return true;
                        try {
                            return !!document.querySelector('video, #player, .player, #provider-removed_iframe, .video-link, [class*="player" i], [id*="player" i], iframe[src*="video" i], iframe[src*="stream" i], iframe[src*="embed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="ds2" i], iframe[src*="d000" i], iframe[src*="provider-removed" i], iframe[src*="/ip129" i], iframe[src*="/e/" i], iframe[src*="/play" i], #provider-removed-player-container');
                        } catch(_) { return false; }
                    }

                    // 1. Sync CSS immediately so ad containers & clickjack overlays never paint
                    function syncShieldsCss() {
                        try {
                            var existing = document.getElementById('adenix-shields-style');
                            if (!window._adenix_shields_on) {
                                if (existing) existing.remove();
                                return;
                            }
                            if (existing) return;
                            var targetRoot = document.head || document.documentElement;
                            if (!targetRoot) return;
                            var style = document.createElement('style');
                            style.id = 'adenix-shields-style';
                            style.textContent =
                                '[id^="div-gpt-ad"], [id^="google_ads_iframe"], ' +
                                'amp-ad, amp-embed, [data-ad-slot], [data-ad-client], ' +
                                '[class*="popunder" i], [id*="popunder" i], [class*="clickjack" i], [id*="clickjack" i], ' +
                                '[class*="wpadmngr" i], [id*="wpadmngr" i], [class*="inpage" i], [id*="inpage" i], ' +
                                '[class*="social-bar" i], [id*="social-bar" i], [class*="push-notification" i], [id*="push-notification" i], ' +
                                '[class*="ad-float" i], [id*="ad-float" i], [class*="floating-ad" i], [id*="floating-ad" i], ' +
                                '[class*="float-ad" i], [id*="float-ad" i], .floating_ads, .floatbanner, .floating-banner, .fixed-banner, ' +
                                '.headads, .footads, .sidebarads, .playerads, .underplayer, .aboveplayer, ' +
                                '.iklan, #iklan, [class*="iklan-" i], [id*="iklan-" i], ' +
                                '[class*="happy-" i], [id*="happy-" i], [data-cl-spot], [data-clbaid], ' +
                                '.happy-header, .happy-header-mobile, .happy-under-player, .happy-under-player-mobile, .happy-sidebar, .happy-footer, .happy-under-title, ' +
                                '[class*="ad-slot" i], [id*="ad-slot" i], [class*="banner-ad" i], [id*="banner-ad" i], [class*="ad-banner" i], [id*="ad-banner" i], ' +
                                '.mgbox, [id*="mgid" i], [class*="taboola" i], [id*="taboola" i], [class*="outbrain" i], [id*="outbrain" i], ' +
                                '#vv-vpn, .vv-vpn, [id*="vv-vpn"], #clickLayer, .player-ad-overlay, #player-ad-overlay, .close-player-ad, .vast-blocker, ' +
                                '#bannerplayer-wrap, .idmuvi-bannerplayer-wrap, #idbannerplayer, #timeloading-wrap, ' +
                                '#admobiletop, #admobilemiddle, #admobilefoot, #adstripe, #btasd, ' +
                                '#movieplayer-box-adv, .movieplayer-box-adv-box, #divExoLayerWrapper, .vjs-inplayer, ' +
                                '[data-testid="placementTracking"], a[rel*="sponsored" i], ' +
                                'a[href*="slot88" i], a[href*="gacor" i], a[href*="maxwin" i], a[href*="judionline" i], a[href*="sbobet" i], a[href*="togel" i], ' +
                                'a[href*="1xbet" i], a[href*="melbet" i], a[href*="bet365" i], a[href*="shopee.co.id" i], a[href*="shope.ee" i], ' +
                                'a[href*="lazada.co.id" i], a[href*="tokopedia.com" i], a[href*="flipkart" i], a[href*="betteradsystem" i], ' +
                                'a[target="_blank"][rel*="nofollow"] > img[src*=".gif" i], ' +
                                'iframe[src*="dodgyfactoid" i], iframe[src*="acclaimedbread" i], iframe[src*="sangley" i], iframe[src*="hdbtop" i], ' +
                                'iframe[src*="runative" i], iframe[src*="doubleclick" i], iframe[src*="googlesyndication" i], iframe[src*="adsterra" i], ' +
                                'iframe[src*="monetag" i], iframe[src*="propeller" i], iframe[src*="tsyndicate" i], iframe[src*="magsrv" i], ' +
                                'iframe[src*="ragtagscanella" i], iframe[src*="famulusgirshes" i], iframe[src*="bauval" i], iframe[src*="decafeligiblyhad" i] ' +
                                '{ display: none !important; visibility: hidden !important; pointer-events: none !important; height: 0 !important; width: 0 !important; } ' +
                                'ins.adsbygoogle, .adsbygoogle { opacity: 0 !important; pointer-events: none !important; position: fixed !important; left: -9999px !important; width: 1px !important; height: 1px !important; overflow: hidden !important; }';
                            targetRoot.appendChild(style);
                        } catch(_) {}
                    }
                    syncShieldsCss();

                    // 2. Intercept window.open BEFORE page scripts bind references
                    var _origOpen = window.open;
                    window.open = function(url, name, specs) {
                        var uStr = url ? String(url) : '';
                        var uLow = uStr.toLowerCase().trim();
                        var isOAuth = isOAuthUrl(uStr);
                        if (isOAuth) {
                            if (!window._adenix_allow_new_tab && uStr) {
                                window.location.href = uStr;
                                return makeDummyWindow();
                            }
                            return _origOpen.call(window, url, name, specs);
                        }

                        if (window._adenix_shields_on) {
                            if (window._adenix_is_player_fallback) {
                                return makeDummyWindow();
                            }
                            if (Date.now() < (window._adenix_block_pop_until || 0)) {
                                return makeDummyWindow();
                            }
                            if (!uLow || uLow === 'about:blank' || isAdPopupUrl(uLow)) {
                                return makeDummyWindow();
                            }
                            if (isOnStreamingPage() && !isAllowedVideoPopupTarget(uStr)) {
                                try {
                                    var targetHost = new URL(uStr, window.location.href).hostname.toLowerCase();
                                    if (targetHost && !isSameSiteOrBrand(targetHost)) {
                                        return makeDummyWindow();
                                    }
                                } catch(_) {
                                    return makeDummyWindow();
                                }
                            }
                        }

                        if (!window._adenix_allow_new_tab) {
                            if (uStr && uLow !== 'about:blank' && uLow.indexOf('javascript:') !== 0) {
                                window.location.href = uStr;
                            }
                            return makeDummyWindow();
                        }

                        return _origOpen.call(window, url, name, specs);
                    };

                    // 3. Hook synthetic anchor.click() used by popunder scripts
                    try {
                        var _origAnchorClick = HTMLAnchorElement.prototype.click;
                        HTMLAnchorElement.prototype.click = function() {
                            var href = (this.href || this.getAttribute('href') || '').toLowerCase();
                            if (window._adenix_shields_on && (this.target === '_blank' || !this.isConnected || window._adenix_is_player_fallback)) {
                                if (Date.now() < (window._adenix_block_pop_until || 0) || isAdPopupUrl(href)) {
                                    return;
                                }
                                if (isOnStreamingPage() && !isAllowedVideoPopupTarget(href)) {
                                    try {
                                        var th = new URL(href, window.location.href).hostname.toLowerCase();
                                        if (th && !isSameSiteOrBrand(th)) {
                                            return;
                                        }
                                    } catch(_) { return; }
                                }
                            }
                            if (!window._adenix_allow_new_tab && this.target && this.target.toLowerCase() !== '_self' && this.target.toLowerCase() !== '_top') {
                                try { this.removeAttribute('target'); } catch(_) {}
                            }
                            return _origAnchorClick.apply(this, arguments);
                        };
                    } catch(_) {}

                    // 4. Fetch hooks: Cloudflare trace spoof & ad-script defusal
                    try {
                        var _origFetch = window.fetch;
                        window.fetch = function(input, init) {
                            var u = (typeof input === 'string') ? input : (input && input.url ? input.url : '');
                            if (u.indexOf('/cdn-cgi/trace') !== -1 || u.indexOf('cloudflare.com/cdn-cgi/trace') !== -1) {
                                var fakeTrace = 'fl=410f441\nh=provider-removed.com\nip=182.253.12.8\nvisit_scheme=https\nloc=ID\nwarp=off\ngateway=off\n';
                                return Promise.resolve(new Response(fakeTrace, { status: 200, headers: { 'Content-Type': 'text/plain' } }));
                            }
                            if (window._adenix_shields_on) {
                                if (u.indexOf('adsbygoogle.js') !== -1 || u.indexOf('pagead2') !== -1) {
                                    return Promise.resolve(new Response('', { status: 200 }));
                                }
                                if (u.indexOf('/aclck') !== -1 || u.indexOf('adsterra') !== -1 || u.indexOf('popads') !== -1 || u.indexOf('popcash') !== -1) {
                                    return Promise.resolve(new Response('{}', { status: 200, headers: { 'Content-Type': 'application/json' } }));
                                }
                            }
                            return _origFetch.apply(this, arguments);
                        };
                    } catch(_) {}

                    // 5. Freeze known Ad Object namespaces before page scripts initialize them
                    var adGlobals = ['a3klsam', '_adManager', 'wpadmngr', '_adcash', 'famulus', 'BetterJsPop', 'ExoLoader', 'popns'];
                    for (var gi = 0; gi < adGlobals.length; gi++) {
                        try {
                            Object.defineProperty(window, adGlobals[gi], {
                                get: function() {
                                    return { ph: function(){}, init: function(){}, start: function(){}, push: function(){}, add: function(){}, config: function(){} };
                                },
                                set: function() {},
                                configurable: true
                            });
                        } catch(_) {}
                    }

                    // 6. Defuse Web Notifications & webdriver fingerprint
                    try {
                        if (window.Notification) {
                            window.Notification.requestPermission = function() { return Promise.resolve('denied'); };
                            try { Object.defineProperty(window.Notification, 'permission', { get: function() { return 'denied'; } }); } catch(_) {}
                        }
                        try {
                            Object.defineProperty(navigator, 'webdriver', { get: function() { return undefined; } });
                        } catch(_) {}
                    } catch(_) {}

                    // 7. Neutralize capturing popunder / clickjack listeners registered on window/document/body
                    try {
                        var _origAEL = EventTarget.prototype.addEventListener;
                        EventTarget.prototype.addEventListener = function(type, listener, options) {
                            if (window._adenix_shields_on &&
                                (type === 'click' || type === 'touchstart' || type === 'touchend' || type === 'pointerdown' || type === 'pointerup' || type === 'mousedown' || type === 'mouseup') &&
                                (this === window || this === document || this === document.documentElement || (this && this.tagName === 'BODY'))) {
                                var str = listener ? listener.toString().toLowerCase() : '';
                                if (str.indexOf('__pocs') !== -1 || str.indexOf('ragtagscanella') !== -1 ||
                                    str.indexOf('famulusgirshes') !== -1 || str.indexOf('wpadmngr') !== -1 ||
                                    str.indexOf('popunder') !== -1 || str.indexOf('openadonce') !== -1 ||
                                    str.indexOf('adalreadyopened') !== -1 || str.indexOf('onclickmega') !== -1 ||
                                    str.indexOf('adsterra') !== -1 || str.indexOf('popcash') !== -1 ||
                                    str.indexOf('exoclick') !== -1 || str.indexOf('juicyads') !== -1 ||
                                    (isOnStreamingPage() && (
                                        str.indexOf('window.open') !== -1 || str.indexOf('createelement') !== -1 ||
                                        str.indexOf('fromcharcode') !== -1 || str.indexOf('provider-removed') !== -1 ||
                                        str.indexOf('disable-devtool') !== -1 || str.indexOf('api/v1/direct') !== -1 ||
                                        str.indexOf('dd.p.js') !== -1 || str.indexOf('lv/esnk') !== -1 ||
                                        str.indexOf('instant.message') !== -1
                                    ))) {
                                    return;
                                }
                            }
                            return _origAEL.call(this, type, listener, options);
                        };
                    } catch(_) {}

                    function isProtectedPageContainer(el) {
                        if (!el || el === document.body || el === document.documentElement) return true;
                        var tag = el.tagName;
                        if (tag === 'MAIN' || tag === 'ARTICLE' || tag === 'VIDEO' || tag === 'AUDIO' || tag === 'FORM' || tag === 'HEADER') return true;
                        if (el.childElementCount > 12) return true;
                        try {
                            if (el.querySelector('video, #player, .player, #provider-removed_iframe, iframe[src*="stream" i], iframe[src*="video" i], iframe[src*="embed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], input[type="search"], form')) {
                                return true;
                            }
                        } catch(_) {}
                        return false;
                    }

                    function hasRealPlayerControls(el) {
                        if (!el) return false;
                        try {
                            var cls = ((el.className && typeof el.className === 'string' ? el.className : '') + ' ' + (el.id || '')).toLowerCase();
                            if (cls.indexOf('vjs-') !== -1 || cls.indexOf('jw-') !== -1 || cls.indexOf('plyr__') !== -1 ||
                                cls.indexOf('art-') !== -1 || cls.indexOf('dplayer-') !== -1 ||
                                cls.indexOf('control') !== -1 || cls.indexOf('seek') !== -1 || cls.indexOf('progress') !== -1 ||
                                cls.indexOf('volume') !== -1 || cls.indexOf('fullscreen') !== -1 || cls.indexOf('caption') !== -1 ||
                                cls.indexOf('quality') !== -1) {
                                return true;
                            }
                            if (el.tagName === 'BUTTON' || el.tagName === 'INPUT') {
                                var txt = (el.textContent || '').trim();
                                var aria = (el.getAttribute('aria-label') || '').toLowerCase();
                                if (aria.indexOf('play') !== -1 || aria.indexOf('pause') !== -1 || aria.indexOf('mute') !== -1 ||
                                    aria.indexOf('full') !== -1 || aria.indexOf('seek') !== -1 || el.querySelector('svg')) {
                                    return true;
                                }
                                if (txt.length > 0 && txt.length < 24 && cls.indexOf('ad') === -1) return true;
                            }
                            if (el.querySelector && el.querySelector('[class*="control" i], [class*="seek" i], [class*="volume" i], [class*="fullscreen" i], input[type="range"]')) {
                                return true;
                            }
                        } catch(_) {}
                        return false;
                    }

                    function isExplicitAdLayer(el) {
                        if (!el) return false;
                        var idCls = ((el.id || '') + ' ' + (el.className && typeof el.className === 'string' ? el.className : '')).toLowerCase();
                        return idCls.indexOf('clicklayer') !== -1 || idCls.indexOf('ad-overlay') !== -1 ||
                            idCls.indexOf('player-ad') !== -1 || idCls.indexOf('popunder') !== -1 ||
                            idCls.indexOf('clickjack') !== -1 || idCls.indexOf('vast') !== -1 ||
                            idCls.indexOf('close-player-ad') !== -1 || idCls.indexOf('adsbox') !== -1 ||
                            idCls.indexOf('exo') !== -1 || idCls.indexOf('wpadmngr') !== -1;
                    }

                    function isClickjackOverlay(el, playerRect) {
                        if (!el || el === document.body || el === document.documentElement) return false;
                        if (isProtectedPageContainer(el)) return false;
                        var tag = el.tagName;
                        if (tag === 'VIDEO' || tag === 'IFRAME' || tag === 'SVG' || tag === 'PATH' || tag === 'CANVAS') return false;
                        if (isExplicitAdLayer(el)) return true;
                        if (hasRealPlayerControls(el)) return false;

                        if (tag === 'A') {
                            var href = el.getAttribute('href') || '';
                            if (isExplicitAdAnchorHref(href)) return true;
                            var stA = window.getComputedStyle(el);
                            var rA = el.getBoundingClientRect();
                            if ((stA.position === 'fixed' || stA.position === 'absolute' || el.target === '_blank') &&
                                rA.width >= (playerRect ? playerRect.width * 0.45 : window.innerWidth * 0.45) &&
                                rA.height >= (playerRect ? playerRect.height * 0.35 : 80)) {
                                if (!isAllowedVideoPopupTarget(href)) return true;
                            }
                            return false;
                        }

                        try {
                            var s = window.getComputedStyle(el);
                            if (s.position !== 'absolute' && s.position !== 'fixed') return false;
                            var z = parseInt(s.zIndex || '0', 10);
                            var op = parseFloat(s.opacity);
                            var bg = (s.backgroundColor || '').toLowerCase();
                            var isTransparentBg = (bg === 'transparent' || bg.indexOf('rgba(') === 0 && parseFloat(bg.split(',')[3] || '1') <= 0.12);
                            var r = el.getBoundingClientRect();
                            var minW = playerRect ? playerRect.width * 0.5 : window.innerWidth * 0.55;
                            var minH = playerRect ? playerRect.height * 0.5 : window.innerHeight * 0.5;
                            if (r.width >= minW && r.height >= minH && (z > 0 || playerRect)) {
                                if (op <= 0.15 || (isTransparentBg && el.childElementCount <= 3)) {
                                    return true;
                                }
                            }
                        } catch(_) {}
                        return false;
                    }

                    function rectsOverlap(a, b) {
                        return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
                    }

                    function nukeElement(el) {
                        try {
                            el.style.setProperty('pointer-events', 'none', 'important');
                            el.style.setProperty('display', 'none', 'important');
                            el.remove();
                        } catch(_) {}
                    }

                    function findTapPoint(e) {
                        if (typeof e.clientX === 'number' && typeof e.clientY === 'number' && (e.clientX !== 0 || e.clientY !== 0)) {
                            return { x: e.clientX, y: e.clientY };
                        }
                        if (e.touches && e.touches.length > 0) {
                            return { x: e.touches[0].clientX, y: e.touches[0].clientY };
                        }
                        if (e.changedTouches && e.changedTouches.length > 0) {
                            return { x: e.changedTouches[0].clientX, y: e.changedTouches[0].clientY };
                        }
                        return null;
                    }

                    function stripLayersAbovePlayerAtPoint(pt, target) {
                        var removedAny = false;
                        if (!pt || !document.elementsFromPoint) return false;
                        var stack = document.elementsFromPoint(pt.x, pt.y);
                        if (!stack || !stack.length) return false;

                        var playerIdx = -1;
                        var playerEl = null;
                        for (var i = 0; i < stack.length; i++) {
                            var sEl = stack[i];
                            if (sEl.tagName === 'VIDEO' ||
                                (sEl.tagName === 'IFRAME' && !isExplicitAdLayer(sEl)) ||
                                (sEl.id === 'player' || (sEl.className && typeof sEl.className === 'string' && sEl.className.toLowerCase().indexOf('player') !== -1))) {
                                playerIdx = i;
                                playerEl = sEl;
                                break;
                            }
                        }
                        if (playerIdx <= 0) {
                            // Even without direct stack match, check if user tapped an explicit clickjack overlay
                            var tEl = target;
                            while (tEl && tEl !== document && tEl !== document.body) {
                                if (isClickjackOverlay(tEl, null)) {
                                    nukeElement(tEl);
                                    removedAny = true;
                                }
                                tEl = tEl.parentElement;
                            }
                            return removedAny;
                        }

                        var pRect = playerEl.getBoundingClientRect();
                        for (var j = 0; j < playerIdx; j++) {
                            var topEl = stack[j];
                            if (isClickjackOverlay(topEl, pRect)) {
                                nukeElement(topEl);
                                removedAny = true;
                            }
                        }
                        return removedAny;
                    }

                    function findVideoAtPoint(pt) {
                        if (!pt || !document.elementsFromPoint) return document.querySelector('video');
                        var stack = document.elementsFromPoint(pt.x, pt.y);
                        for (var i = 0; i < stack.length; i++) {
                            if (stack[i].tagName === 'VIDEO') return stack[i];
                        }
                        return document.querySelector('video');
                    }

                    // 8. First-Tap Clickjack Interceptor: strips invisible overlays BEFORE click / popunder triggers
                    var onEarlyTapCapture = function(e) {
                        if (!window._adenix_shields_on) return;
                        var pt = findTapPoint(e);
                        var stripped = stripLayersAbovePlayerAtPoint(pt, e.target);
                        if (stripped) {
                            window._adenix_block_pop_until = Date.now() + 2500;
                            if (e.target && !e.target.isConnected) {
                                try {
                                    e.stopPropagation();
                                    e.stopImmediatePropagation();
                                } catch(_) {}
                            }
                        }
                    };
                    window.addEventListener('pointerdown', onEarlyTapCapture, true);
                    window.addEventListener('touchstart', onEarlyTapCapture, true);
                    window.addEventListener('mousedown', onEarlyTapCapture, true);

                    // 9. Capturing click interceptor: prevents ad anchors & ensures clean video playback on tap
                    window.addEventListener('click', function(e) {
                        var pt = findTapPoint(e);
                        if (window._adenix_shields_on) {
                            var strippedNow = stripLayersAbovePlayerAtPoint(pt, e.target);
                            if (strippedNow) {
                                window._adenix_block_pop_until = Date.now() + 2500;
                                e.preventDefault();
                                e.stopPropagation();
                                e.stopImmediatePropagation();
                                var vid = findVideoAtPoint(pt);
                                if (vid && vid.paused) {
                                    try { vid.play().catch(function(){}); } catch(_) {}
                                }
                                return false;
                            }
                        }

                        var target = e.target;
                        while (target && target !== document) {
                            if (target.tagName === 'A') {
                                var rawHref = target.getAttribute('href') || '';
                                var href = rawHref.toLowerCase();
                                if (window._adenix_shields_on) {
                                    if (href.indexOf('intent:') === 0 || href.indexOf('shopee:') === 0 ||
                                        href.indexOf('lazada:') === 0 || href.indexOf('tokopedia:') === 0 ||
                                        href.indexOf('flipkart:') === 0 || href.indexOf('wpadmngr') !== -1 ||
                                        href.indexOf('famulusgirshes') !== -1 || href.indexOf('ragtagscanella') !== -1 ||
                                        href.indexOf('shope.ee') !== -1 || href.indexOf('s.shopee.co.id') !== -1 ||
                                        href.indexOf('spf.shopee.co.id') !== -1 || href.indexOf('vt.tokopedia.com') !== -1 ||
                                        href.indexOf('invol.co') !== -1 || href.indexOf('accesstrade') !== -1 ||
                                        isExplicitAdAnchorHref(rawHref)) {
                                        e.preventDefault();
                                        e.stopPropagation();
                                        e.stopImmediatePropagation();
                                        window._adenix_block_pop_until = Date.now() + 2500;
                                        nukeElement(target);
                                        return false;
                                    }
                                    if (isOnStreamingPage()) {
                                        try {
                                            var absUrl = new URL(rawHref, window.location.href).href;
                                            var targetHost = new URL(absUrl).hostname.toLowerCase();
                                            if (targetHost && !isSameSiteOrBrand(targetHost) && href.indexOf('javascript:') !== 0) {
                                                var r = target.getBoundingClientRect();
                                                var hasGifImg = !!target.querySelector('img[src*=".gif" i]');
                                                var linkTxt = (target.textContent || '').trim();
                                                var st = window.getComputedStyle(target);
                                                var isTransparentOverlay = parseFloat(st.opacity) <= 0.1 || st.position === 'fixed' || (st.position === 'absolute' && linkTxt.length === 0 && r.width >= 100 && r.height >= 80);
                                                var isHugeCover = r.width >= window.innerWidth * 0.6 && r.height >= 120 && linkTxt.length === 0;
                                                if (isTransparentOverlay || isHugeCover || hasGifImg) {
                                                    e.preventDefault();
                                                    e.stopPropagation();
                                                    e.stopImmediatePropagation();
                                                    window._adenix_block_pop_until = Date.now() + 2500;
                                                    nukeElement(target);
                                                    var vid2 = findVideoAtPoint(pt);
                                                    if (vid2 && vid2.paused) {
                                                        try { vid2.play().catch(function(){}); } catch(_) {}
                                                    }
                                                    return false;
                                                }
                                                if (!window._adenix_is_player_fallback && window.AdenixApp && window.AdenixApp.allowExternalNav) {
                                                    window.AdenixApp.allowExternalNav(absUrl);
                                                }
                                            }
                                        } catch(_) {}
                                    }
                                }
                                if (!window._adenix_allow_new_tab) {
                                    var tgt = (target.getAttribute('target') || '').toLowerCase();
                                    if (tgt && tgt !== '_self' && tgt !== '_top') {
                                        target.setAttribute('target', '_self');
                                    }
                                }
                                break;
                            }
                            target = target.parentElement;
                        }
                    }, true);

                    // 10. Body-wide + Player-wide Overlay & Ad Card Purger
                    function purgeOverlays() {
                        try {
                            var videos = document.querySelectorAll('video, #player, .player, #provider-removed_iframe, .video-link, iframe[src*="provider-removed" i], iframe[src*="stream" i], iframe[src*="video" i], iframe[src*="embed" i], iframe[src*="provider-removed" i], iframe[src*="ip129" i], #provider-removed-player-container iframe');
                            var videoRects = [];
                            for (var vi = 0; vi < videos.length; vi++) {
                                var v = videos[vi];
                                var rect = v.getBoundingClientRect();
                                if (rect.width === 0 || rect.height === 0) continue;
                                videoRects.push(rect);
                                var parent = v.parentElement;
                                if (parent) {
                                    var siblings = parent.children;
                                    for (var si = 0; si < siblings.length; si++) {
                                        var el = siblings[si];
                                        if (el === v || el.contains(v) || v.contains(el)) continue;
                                        if (isClickjackOverlay(el, rect)) {
                                            nukeElement(el);
                                        }
                                    }
                                }
                            }
                            // Global scan for body-level fixed/absolute clickjack shields covering players or full viewport
                            if (videoRects.length > 0 || isSubframe()) {
                                var fixedCandidates = document.querySelectorAll('body > div, body > a, body > span, body > ins, div[style*="z-index" i], a[style*="z-index" i], div[style*="fixed" i], div[style*="absolute" i], a[style*="absolute" i], a[style*="fixed" i]');
                                for (var fi = 0; fi < fixedCandidates.length; fi++) {
                                    var cand = fixedCandidates[fi];
                                    if (!cand.isConnected) continue;
                                    if (isProtectedPageContainer(cand) || hasRealPlayerControls(cand)) continue;
                                    var cr = cand.getBoundingClientRect();
                                    if (cr.width < 40 || cr.height < 40) continue;
                                    var overlappedRect = null;
                                    for (var ri = 0; ri < videoRects.length; ri++) {
                                        if (rectsOverlap(cr, videoRects[ri])) {
                                            overlappedRect = videoRects[ri];
                                            break;
                                        }
                                    }
                                    if (overlappedRect || (cr.width >= window.innerWidth * 0.65 && cr.height >= window.innerHeight * 0.55)) {
                                        if (isClickjackOverlay(cand, overlappedRect)) {
                                            nukeElement(cand);
                                        }
                                    }
                                }
                            }
                        } catch(_) {}
                    }

                    function purgeAdCards() {
                        try {
                            var imgAds = document.querySelectorAll('a > img[src*=".gif" i], a > picture > img[src*=".gif" i], a[target="_blank"] > img, [class*="banner" i] > a > img, [class*="iklan" i], [id*="iklan" i], [class*="sticky" i] a > img, [style*="position: fixed" i] a > img, [style*="position:fixed" i] a > img');
                            for (var ii = 0; ii < imgAds.length; ii++) {
                                var img = imgAds[ii];
                                var a = img.closest ? img.closest('a') : null;
                                var href = a ? (a.href || a.getAttribute('href') || '').toLowerCase() : '';
                                if (!href) continue;
                                var isGif = (img.src || '').toLowerCase().indexOf('.gif') !== -1;
                                var hrefHost = '';
                                try { hrefHost = new URL(href, window.location.href).hostname.toLowerCase(); } catch(_) {}
                                var isSameSiteLink = !hrefHost || isSameSiteOrBrand(hrefHost);
                                if (isAdPopupUrl(href) || (isGif && !isSameSiteLink && !isAllowedVideoPopupTarget(href))) {
                                    var rect = img.getBoundingClientRect();
                                    if (rect.width > 120 && (isGif || rect.height >= 40)) {
                                        var container = (a ? a.parentElement : img.parentElement) || a || img;
                                        if (!isProtectedPageContainer(container)) {
                                            nukeElement(container);
                                        } else if (a && !isProtectedPageContainer(a)) {
                                            nukeElement(a);
                                        }
                                    }
                                }
                            }

                            var modalImgs = document.querySelectorAll('img[alt*="Ads Blocker" i], img[alt*="Code Help Pro" i]');
                            for (var mi = 0; mi < modalImgs.length; mi++) {
                                var mCurr = modalImgs[mi];
                                var mRoot = mCurr;
                                while (mCurr && mCurr !== document.body && mCurr !== document.documentElement) {
                                    if (isProtectedPageContainer(mCurr)) break;
                                    var mStyle = window.getComputedStyle(mCurr);
                                    if (mStyle.position === 'fixed' || mCurr.parentElement === document.body) {
                                        mRoot = mCurr;
                                        if (mCurr.parentElement === document.body) break;
                                    }
                                    mRoot = mCurr;
                                    mCurr = mCurr.parentElement;
                                }
                                if (mRoot && mRoot !== document.body && mRoot !== document.documentElement && !isProtectedPageContainer(mRoot)) {
                                    nukeElement(mRoot);
                                    try { document.body.style.removeProperty('overflow'); document.documentElement.style.removeProperty('overflow'); } catch(_) {}
                                }
                            }

                            var textSelectors = document.querySelectorAll('h1, h2, h3, span, p, div, a, button, b, strong');
                            for (var ti = 0; ti < textSelectors.length; ti++) {
                                var txtEl = textSelectors[ti];
                                if (txtEl.children.length > 3) continue;
                                var t = (txtEl.textContent || '').trim().toLowerCase();
                                if (!t || t.length > 160) continue;
                                var isAdText = t === 'close ads' || t === 'close ad' || t === 'tutup iklan' ||
                                    t.indexOf('iklan slot') !== -1 || t.indexOf('situs gacor') !== -1 ||
                                    t.indexOf('pasang iklan') !== -1 || t.indexOf('advertisement') !== -1;
                                var isAntiAdblockText = t.indexOf('ads blocker detected') !== -1 ||
                                    t.indexOf('ad blocker detected') !== -1 || t.indexOf('adblock detected') !== -1 ||
                                    t.indexOf('disabling these ads blocker') !== -1 || t.indexOf('disable your ad blocker') !== -1 ||
                                    t.indexOf('matikan adblock') !== -1 || t.indexOf('pemblokir iklan terdeteksi') !== -1;
                                if (isAdText || isAntiAdblockText) {
                                    var topContainer = txtEl;
                                    var curr = txtEl;
                                    var maxSteps = isAntiAdblockText ? 10 : 4;
                                    for (var step = 0; step < maxSteps && curr && curr !== document.body && curr !== document.documentElement; step++) {
                                        if (isProtectedPageContainer(curr)) break;
                                        var pos = window.getComputedStyle(curr).position;
                                        if (pos === 'fixed' || pos === 'absolute' || (isAntiAdblockText && curr.parentElement === document.body)) {
                                            topContainer = curr;
                                            if (isAntiAdblockText && curr.parentElement === document.body) break;
                                        }
                                        curr = curr.parentElement;
                                    }
                                    if (topContainer && topContainer !== document.body && !isProtectedPageContainer(topContainer)) {
                                        nukeElement(topContainer);
                                        if (isAntiAdblockText) {
                                            try {
                                                document.body.style.removeProperty('overflow');
                                                document.documentElement.style.removeProperty('overflow');
                                            } catch(_) {}
                                        }
                                    }
                                }
                            }
                        } catch(_) {}
                    }

                    function purgeTwitterAds() {
                        try {
                            if (curHost.indexOf('twitter.com') === -1 && curHost.indexOf('x.com') === -1) return;
                            var articles = document.querySelectorAll('article');
                            for (var i = 0; i < articles.length; i++) {
                                var art = articles[i];
                                var text = art.innerText || '';
                                if (text.indexOf('Promoted') !== -1 || text.indexOf('Disponsori') !== -1 || text.indexOf('Iklan') !== -1) {
                                    var cell = art.closest ? (art.closest('[data-testid="cellInnerDiv"]') || art) : art;
                                    nukeElement(cell);
                                }
                            }
                        } catch(_) {}
                    }

                    function unlockFullscreenIframes() {
                        try {
                            var iframes = document.querySelectorAll('iframe');
                            for (var i = 0; i < iframes.length; i++) {
                                var ifr = iframes[i];
                                var s = (ifr.src || '').toLowerCase();
                                if (s.indexOf('google') !== -1 || s.indexOf('recaptcha') !== -1 || s.indexOf('ads') !== -1 ||
                                    s.indexOf('ragtagscanella') !== -1 || s.indexOf('famulusgirshes') !== -1 || s.indexOf('bauval') !== -1) {
                                    continue;
                                }
                                if (!ifr.hasAttribute('allowfullscreen')) ifr.setAttribute('allowfullscreen', 'true');
                                var al = ifr.getAttribute('allow') || '';
                                if (al.indexOf('fullscreen') === -1) {
                                    ifr.setAttribute('allow', al ? (al + '; fullscreen; autoplay') : 'fullscreen; autoplay');
                                }
                            }
                        } catch(_) {}
                    }

                    function detectEmbeddedVideos() {
                        if (window._adenix_is_player_fallback) return;
                        try {
                            var hasApp = !!(window.AdenixApp && window.AdenixApp.onVideoDetected);
                            if (!hasApp) return;

                            var v = document.querySelector('video');
                            if (v) {
                                var vSrc = v.currentSrc || v.src || '';
                                if (!vSrc) {
                                    var srcEl = v.querySelector('source[src]');
                                    if (srcEl) vSrc = srcEl.src || '';
                                }
                                if (vSrc && vSrc.indexOf('http') === 0 && !isAdPopupUrl(vSrc)) {
                                    window.AdenixApp.onVideoDetected(vSrc, document.title || '', window.location.href);
                                    return;
                                }
                            }

                            if (!isSubframe()) {
                                // Prioritize known streaming embed providers before generic iframe match
                                var prioritySelectors = [
                                    'iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i]',
                                    'iframe[src*="provider-removed" i]',
                                    'iframe[src*="provider.example/v/"], iframe[src*="mumustream.com/v/"], iframe[src*="provider.example/e/"]',
                                    'iframe[src*="provider-removed.com/d/"], iframe[src*="/ip129"], iframe[src*="/stream.php"], iframe[src*="provider-removed.org/"], iframe[src*="provider-removed.video"], iframe[src*="provider-removed"]'
                                ];
                                for (var pi = 0; pi < prioritySelectors.length; pi++) {
                                    var pf = document.querySelector(prioritySelectors[pi]);
                                    if (pf) {
                                        var pSrc = pf.src || pf.getAttribute('data-src') || '';
                                        if (pSrc && !isAdPopupUrl(pSrc.toLowerCase())) {
                                            window.AdenixApp.onVideoDetected(pSrc, document.title || '', window.location.href);
                                            return;
                                        }
                                    }
                                }

                                var knownFrames = document.querySelectorAll(
                                    'iframe[src*="stream" i], iframe[src*="video" i], iframe[src*="embed" i], iframe[src*="provider-removed" i], ' +
                                    'iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], ' +
                                    'iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="provider-removed" i], iframe[src*="d000" i], ' +
                                    'iframe[src*="provider.example" i], iframe[src*="/e/" i], iframe[src*="/play" i], #provider-removed-player-container iframe'
                                );
                                for (var ki = 0; ki < knownFrames.length; ki++) {
                                    var kf = knownFrames[ki];
                                    var fSrc = kf.src || kf.getAttribute('data-src') || '';
                                    var fLow = fSrc.toLowerCase();
                                    if (fSrc && fLow.indexOf('about:') !== 0 && fLow.indexOf('google') === -1 && fLow.indexOf('recaptcha') === -1 &&
                                        fLow.indexOf('slot') === -1 && fLow.indexOf('judi') === -1 && fLow.indexOf('banner') === -1 && !isAdPopupUrl(fLow)) {
                                        window.AdenixApp.onVideoDetected(fSrc, document.title || '', window.location.href);
                                        return;
                                    }
                                }
                            }
                        } catch(_) {}
                    }

                    var _adenixPurgeRunning = false;
                    function purgeAll() {
                        if (document.hidden || _adenixPurgeRunning) return;
                        _adenixPurgeRunning = true;
                        try {
                            syncShieldsCss();
                            if (window._adenix_shields_on) {
                                purgeOverlays();
                                purgeAdCards();
                                purgeTwitterAds();
                            }
                            unlockFullscreenIframes();
                            detectEmbeddedVideos();
                        } finally {
                            _adenixPurgeRunning = false;
                        }
                    }
                    window._adenix_purge_all = purgeAll;

                    if (document.readyState === 'loading') {
                        document.addEventListener('DOMContentLoaded', purgeAll, { once: true });
                    } else {
                        purgeAll();
                    }
                    setTimeout(purgeAll, 250);

                    // Report HTML5 video play / error even from nested cross-origin iframes
                    document.addEventListener('play', function(e) {
                        try {
                            if (e.target && e.target.tagName === 'VIDEO') {
                                var v = e.target;
                                var src = v.currentSrc || v.src || '';
                                if (!src) {
                                    var sEl = v.querySelector('source[src]');
                                    if (sEl) src = sEl.src || '';
                                }
                                if (src && !isAdPopupUrl(src) && window.AdenixApp && window.AdenixApp.onVideoDetected) {
                                    window.AdenixApp.onVideoDetected(src, document.title || '', window.location.href);
                                }
                            }
                        } catch(_) {}
                    }, true);

                    if (!window._adenix_observer_active) {
                        window._adenix_observer_active = true;
                        var purgeTimer = null;
                        var startObserver = function() {
                            try {
                                var targetNode = document.body || document.documentElement;
                                if (!targetNode) return;
                                var observer = new MutationObserver(function() {
                                    if (purgeTimer || document.hidden) return;
                                    purgeTimer = setTimeout(function() {
                                        purgeTimer = null;
                                        if (window.requestAnimationFrame) {
                                            window.requestAnimationFrame(purgeAll);
                                        } else {
                                            purgeAll();
                                        }
                                    }, 300);
                                });
                                observer.observe(targetNode, { childList: true, subtree: true });
                            } catch(_) {}
                        };
                        if (document.body || document.documentElement) {
                            startObserver();
                        } else {
                            document.addEventListener('DOMContentLoaded', startObserver, { once: true });
                        }
                        setInterval(purgeAll, 1800);
                    }
                })();
            """.trimIndent()
        }

        /**
         * Document-start XHR/fetch proxy bridge for ISP-blocked hosts.
         * WebView.shouldInterceptRequest only receives headers without POST/PUT/PATCH bodies;
         * this bridges blocked non-GET XHR/fetch calls (e.g. WordPress admin-ajax player loaders)
         * asynchronously through AntiBlockEngine DoH + DPI bypass while preserving origin isolation.
         */
        fun buildAntiBlockHttpBridgeScript(): String {
            return """
                (function() {
                    if (window._adenix_http_bridge_installed) return;
                    window._adenix_http_bridge_installed = true;

                    var isTop = false;
                    try { isTop = (window.self === window.top); } catch(_) { isTop = false; }
                    var frameToken = Math.random().toString(36).slice(2) + '_' + Date.now();
                    var reqSeq = 0;
                    var pending = Object.create(null);

                    function decodeB64Bytes(b64) {
                        if (!b64) return new Uint8Array(0);
                        var bin = atob(b64);
                        var arr = new Uint8Array(bin.length);
                        for (var i = 0; i < bin.length; i++) {
                            arr[i] = bin.charCodeAt(i);
                        }
                        return arr;
                    }

                    function encodeBytesB64(bytes) {
                        var bin = '';
                        var chunk = 8192;
                        for (var i = 0; i < bytes.length; i += chunk) {
                            bin += String.fromCharCode.apply(null, bytes.subarray(i, i + chunk));
                        }
                        return btoa(bin);
                    }

                    function bytesToText(bytes) {
                        if (!bytes || !bytes.length) return '';
                        try {
                            if (typeof TextDecoder !== 'undefined') {
                                return new TextDecoder('utf-8').decode(bytes);
                            }
                        } catch(_) {}
                        var s = '';
                        for (var i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
                        try { return decodeURIComponent(escape(s)); } catch(_) { return s; }
                    }

                    function serializeBody(body, headersObj) {
                        if (body === null || body === undefined) return { bodyStr: '', isB64: false };
                        if (typeof body === 'string') return { bodyStr: body, isB64: false };
                        try {
                            if (typeof URLSearchParams !== 'undefined' && body instanceof URLSearchParams) {
                                if (!headersObj['Content-Type'] && !headersObj['content-type']) {
                                    headersObj['Content-Type'] = 'application/x-www-form-urlencoded; charset=UTF-8';
                                }
                                return { bodyStr: body.toString(), isB64: false };
                            }
                            if (body instanceof ArrayBuffer) {
                                return { bodyStr: encodeBytesB64(new Uint8Array(body)), isB64: true };
                            }
                            if (ArrayBuffer.isView(body)) {
                                return { bodyStr: encodeBytesB64(new Uint8Array(body.buffer, body.byteOffset, body.byteLength)), isB64: true };
                            }
                            if (typeof FormData !== 'undefined' && body instanceof FormData) {
                                var boundary = '----AdenixFormBoundary' + Math.random().toString(36).slice(2);
                                var parts = [];
                                var hasFile = false;
                                body.forEach(function(val, key) {
                                    if (typeof Blob !== 'undefined' && val instanceof Blob) {
                                        hasFile = true;
                                        return;
                                    }
                                    parts.push('--' + boundary + '\r\nContent-Disposition: form-data; name="' + String(key).replace(/"/g, '%22') + '"\r\n\r\n' + String(val) + '\r\n');
                                });
                                if (!hasFile) {
                                    parts.push('--' + boundary + '--\r\n');
                                    headersObj['Content-Type'] = 'multipart/form-data; boundary=' + boundary;
                                    return { bodyStr: parts.join(''), isB64: false };
                                }
                                return null;
                            }
                        } catch(_) {}
                        return { bodyStr: String(body), isB64: false };
                    }

                    function handlePayload(res) {
                        if (!res || !res.reqId) return false;
                        var cb = pending[res.reqId];
                        if (!cb) return false;
                        delete pending[res.reqId];
                        try { cb(res); } catch(_) {}
                        return true;
                    }

                    function forwardToDirectChildren(payload) {
                        if (!payload || (payload.hop || 0) > 4) return;
                        var nextPayload = {
                            __adenixHttpRelay: true,
                            reqId: payload.reqId,
                            frameToken: payload.frameToken,
                            ok: payload.ok,
                            status: payload.status,
                            statusText: payload.statusText,
                            headersJson: payload.headersJson,
                            b64Body: payload.b64Body,
                            finalUrl: payload.finalUrl,
                            hop: (payload.hop || 0) + 1
                        };
                        try {
                            for (var i = 0; i < window.frames.length; i++) {
                                try {
                                    window.frames[i].postMessage(nextPayload, '*');
                                } catch(_) {}
                            }
                        } catch(_) {}
                    }

                    if (isTop) {
                        window.__adenixDispatchHttpResult = function(reqId, ok, status, statusText, headersJson, b64Body, finalUrl, callerOrigin, targetFrameToken) {
                            var payload = {
                                __adenixHttpRelay: true,
                                reqId: reqId,
                                frameToken: targetFrameToken,
                                ok: !!ok,
                                status: status || 0,
                                statusText: statusText || '',
                                headersJson: headersJson || '{}',
                                b64Body: b64Body || '',
                                finalUrl: finalUrl || '',
                                hop: 0
                            };
                            if (handlePayload(payload)) return;
                            forwardToDirectChildren(payload);
                        };
                    } else {
                        window.addEventListener('message', function(ev) {
                            try {
                                var d = ev && ev.data;
                                if (!d || d.__adenixHttpRelay !== true) return;
                                if (d.frameToken === frameToken) {
                                    handlePayload(d);
                                } else {
                                    forwardToDirectChildren(d);
                                }
                            } catch(_) {}
                        }, false);
                    }

                    function sendViaNativeBridge(method, absUrl, headersObj, ser, callback) {
                        var id = 'ax_' + (++reqSeq) + '_' + Math.random().toString(36).slice(2, 8);
                        var callerOrigin = '';
                        try { callerOrigin = window.location.origin || ''; } catch(_) {}
                        var timer = setTimeout(function() {
                            if (pending[id]) {
                                delete pending[id];
                                callback({ ok: false, status: 0, statusText: '', headersJson: '{}', b64Body: '', finalUrl: absUrl });
                            }
                        }, 28000);
                        pending[id] = function(res) {
                            clearTimeout(timer);
                            callback(res);
                        };
                        try {
                            window.AdenixApp.proxyHttpAsync(
                                id,
                                frameToken,
                                callerOrigin,
                                method,
                                absUrl,
                                JSON.stringify(headersObj || {}),
                                ser ? ser.bodyStr : '',
                                !!(ser && ser.isB64)
                            );
                        } catch(_) {
                            clearTimeout(timer);
                            delete pending[id];
                            callback({ ok: false, status: 0, statusText: '', headersJson: '{}', b64Body: '', finalUrl: absUrl });
                        }
                        return id;
                    }

                    function absResolve(u) {
                        try { return new URL(String(u || ''), window.location.href).href; } catch(_) { return String(u || ''); }
                    }

                    function canProxyUrl(u) {
                        try {
                            return !!(window.AdenixApp && window.AdenixApp.shouldProxyNonGet && window.AdenixApp.shouldProxyNonGet(u));
                        } catch(_) { return false; }
                    }

                    // Hook XMLHttpRequest for non-GET calls targeting ISP-blocked hosts
                    if (typeof XMLHttpRequest !== 'undefined' && XMLHttpRequest.prototype) {
                        var _origOpen = XMLHttpRequest.prototype.open;
                        var _origSetHeader = XMLHttpRequest.prototype.setRequestHeader;
                        var _origSend = XMLHttpRequest.prototype.send;
                        var _origAbort = XMLHttpRequest.prototype.abort;

                        XMLHttpRequest.prototype.open = function(method, url, async) {
                            this._axMethod = String(method || 'GET').toUpperCase();
                            this._axUrl = absResolve(url);
                            this._axAsync = (async !== false);
                            this._axHdrs = {};
                            this._axReqId = null;
                            this._axAborted = false;
                            return _origOpen.apply(this, arguments);
                        };

                        XMLHttpRequest.prototype.setRequestHeader = function(k, v) {
                            try {
                                if (!this._axHdrs) this._axHdrs = {};
                                this._axHdrs[String(k)] = String(v);
                            } catch(_) {}
                            return _origSetHeader.apply(this, arguments);
                        };

                        XMLHttpRequest.prototype.abort = function() {
                            this._axAborted = true;
                            if (this._axReqId && pending[this._axReqId]) {
                                delete pending[this._axReqId];
                            }
                            return _origAbort.apply(this, arguments);
                        };

                        XMLHttpRequest.prototype.send = function(body) {
                            var m = this._axMethod || 'GET';
                            var targetUrl = this._axUrl || '';
                            if (this._axAsync && m !== 'GET' && m !== 'HEAD' && targetUrl.indexOf('http') === 0 && canProxyUrl(targetUrl)) {
                                var ser = serializeBody(body, this._axHdrs || {});
                                if (ser !== null) {
                                    var self = this;
                                    var stReady = 1;
                                    var stCode = 0;
                                    var stText = '';
                                    var stUrl = targetUrl;
                                    var stHdrMap = {};
                                    var stBytes = new Uint8Array(0);
                                    var stStr = '';

                                    try {
                                        Object.defineProperties(self, {
                                            readyState: { get: function() { return stReady; }, configurable: true },
                                            status: { get: function() { return stCode; }, configurable: true },
                                            statusText: { get: function() { return stText; }, configurable: true },
                                            responseURL: { get: function() { return stUrl; }, configurable: true },
                                            responseText: { get: function() { return stStr; }, configurable: true },
                                            response: {
                                                get: function() {
                                                    var rt = '';
                                                    try { rt = self.responseType || ''; } catch(_) {}
                                                    if (rt === 'json') {
                                                        try { return JSON.parse(stStr); } catch(_) { return null; }
                                                    }
                                                    if (rt === 'arraybuffer') return stBytes.buffer;
                                                    if (rt === 'blob' && typeof Blob !== 'undefined') return new Blob([stBytes]);
                                                    return stStr;
                                                },
                                                configurable: true
                                            }
                                        });
                                        self.getAllResponseHeaders = function() {
                                            var lines = [];
                                            for (var hk in stHdrMap) {
                                                if (Object.prototype.hasOwnProperty.call(stHdrMap, hk)) {
                                                    lines.push(hk + ': ' + stHdrMap[hk]);
                                                }
                                            }
                                            return lines.join('\r\n');
                                        };
                                        self.getResponseHeader = function(name) {
                                            var low = String(name || '').toLowerCase();
                                            for (var hk in stHdrMap) {
                                                if (Object.prototype.hasOwnProperty.call(stHdrMap, hk) && hk.toLowerCase() === low) {
                                                    return stHdrMap[hk];
                                                }
                                            }
                                            return null;
                                        };
                                    } catch(_) {}

                                    function fireReadyState() {
                                        try { if (typeof self.onreadystatechange === 'function') self.onreadystatechange.call(self, new Event('readystatechange')); } catch(_) {}
                                        try { self.dispatchEvent(new Event('readystatechange')); } catch(_) {}
                                    }
                                    function fireEvt(name, handlerName) {
                                        var evObj;
                                        try { evObj = (typeof ProgressEvent !== 'undefined') ? new ProgressEvent(name) : new Event(name); } catch(_) { evObj = { type: name }; }
                                        try { if (handlerName && typeof self[handlerName] === 'function') self[handlerName].call(self, evObj); } catch(_) {}
                                        try { self.dispatchEvent(evObj); } catch(_) {}
                                    }

                                    self._axReqId = sendViaNativeBridge(m, targetUrl, self._axHdrs || {}, ser, function(res) {
                                        if (self._axAborted) return;
                                        try { stHdrMap = JSON.parse(res.headersJson || '{}') || {}; } catch(_) { stHdrMap = {}; }
                                        stBytes = decodeB64Bytes(res.b64Body || '');
                                        stStr = bytesToText(stBytes);
                                        stUrl = res.finalUrl || targetUrl;
                                        stCode = (res.ok && res.status > 0) ? res.status : 0;
                                        stText = res.statusText || '';

                                        stReady = 2; fireReadyState();
                                        stReady = 3; fireReadyState();
                                        stReady = 4; fireReadyState();
                                        if (stCode > 0) {
                                            fireEvt('load', 'onload');
                                        } else {
                                            fireEvt('error', 'onerror');
                                        }
                                        fireEvt('loadend', 'onloadend');
                                    });
                                    return;
                                }
                            }
                            return _origSend.apply(this, arguments);
                        };
                    }

                    // Hook window.fetch for non-GET calls targeting ISP-blocked hosts (+ network-error fallback)
                    if (typeof window.fetch === 'function') {
                        var _baseFetch = window.fetch;
                        window.fetch = function(input, init) {
                            var rawUrl = (typeof input === 'string') ? input : (input && input.url ? input.url : '');
                            var absUrl = absResolve(rawUrl);
                            var m = String((init && init.method) || (input && typeof input === 'object' && input.method) || 'GET').toUpperCase();
                            if (m !== 'GET' && m !== 'HEAD' && absUrl.indexOf('http') === 0) {
                                var hdrs = {};
                                try {
                                    var srcH = (init && init.headers) || (input && typeof input === 'object' ? input.headers : null);
                                    if (srcH) {
                                        if (typeof Headers !== 'undefined' && srcH instanceof Headers) {
                                            srcH.forEach(function(v, k) { hdrs[k] = v; });
                                        } else if (Array.isArray(srcH)) {
                                            for (var hi = 0; hi < srcH.length; hi++) hdrs[srcH[hi][0]] = srcH[hi][1];
                                        } else {
                                            for (var hk in srcH) {
                                                if (Object.prototype.hasOwnProperty.call(srcH, hk)) hdrs[hk] = srcH[hk];
                                            }
                                        }
                                    }
                                } catch(_) {}
                                var rawBody = (init && 'body' in init) ? init.body : undefined;
                                var runProxyFetch = function() {
                                    var ser = serializeBody(rawBody, hdrs);
                                    if (ser === null) return _baseFetch.apply(window, [input, init]);
                                    return new Promise(function(resolve, reject) {
                                        sendViaNativeBridge(m, absUrl, hdrs, ser, function(res) {
                                            if (!res || !res.ok || res.status <= 0) {
                                                reject(new TypeError('Failed to fetch'));
                                                return;
                                            }
                                            var bytes = decodeB64Bytes(res.b64Body || '');
                                            var rHdrs = {};
                                            try { rHdrs = JSON.parse(res.headersJson || '{}') || {}; } catch(_) {}
                                            var rInit = { status: res.status, statusText: res.statusText || 'OK', headers: rHdrs };
                                            try {
                                                resolve(new Response(bytes, rInit));
                                            } catch(_) {
                                                resolve(new Response(bytesToText(bytes), rInit));
                                            }
                                        });
                                    });
                                };
                                if (canProxyUrl(absUrl)) {
                                    return runProxyFetch();
                                }
                                return _baseFetch.apply(this, arguments).catch(function(err) {
                                    try {
                                        if (window.AdenixApp && window.AdenixApp.shouldProxyFallbackOnError && window.AdenixApp.shouldProxyFallbackOnError(absUrl)) {
                                            return runProxyFetch();
                                        }
                                    } catch(_) {}
                                    throw err;
                                });
                            }
                            return _baseFetch.apply(this, arguments);
                        };
                    }
                })();
            """.trimIndent()
        }
    }

    open val isCleanIncognitoMode: Boolean = false
    protected var isProfileUnlocked: Boolean = true
    private var pendingInitialTab: TabModel? = null
    private var isUnlockDialogVisible: Boolean = false

    protected fun buildNewTabHtmlUrl(isPrivate: Boolean): String {
        return when {
            isCleanIncognitoMode -> "file:///android_asset/pages/newtab.html?mode=clean_incognito"
            isPrivate -> "file:///android_asset/pages/newtab.html?mode=private"
            else -> "file:///android_asset/pages/newtab.html"
        }
    }

    protected fun wipeCleanIncognitoStorage(clearWebViews: Boolean) {
        try {
            if (clearWebViews) {
                TabManager.tabs.forEach { t ->
                    t.webView?.stopLoading()
                    t.webView?.clearCache(true)
                    t.webView?.clearHistory()
                    t.webView?.clearFormData()
                }
            }
            val cm = CookieManager.getInstance()
            cm.removeAllCookies(null)
            cm.removeSessionCookies(null)
            cm.flush()
            WebStorage.getInstance().deleteAllData()
            android.webkit.WebViewDatabase.getInstance(this).apply {
                clearFormData()
                clearHttpAuthUsernamePassword()
            }
        } catch (_: Exception) {}
    }

    fun openCleanIncognito(url: String? = null) {
        val targetUrl = url?.takeIf { it.isNotBlank() }
        if (isCleanIncognitoMode) {
            val newTab = TabManager.createTab(targetUrl ?: "adenix://newtab", isPrivate = true)
            switchToTab(newTab)
            Toast.makeText(this, getString(R.string.clean_incognito_new_tab_toast), Toast.LENGTH_SHORT).show()
            return
        }
        val intent = Intent(this, CleanIncognitoActivity::class.java).apply {
            if (targetUrl != null) {
                putExtra(EXTRA_CLEAN_INCOGNITO_URL, targetUrl)
            }
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        startActivity(intent)
    }

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleHelper.applyLocale(newBase))
    }

    private lateinit var binding: ActivityMainBinding
    private var isDesktopMode = false
    private var customView: View? = null
    private var customViewCallback: WebChromeClient.CustomViewCallback? = null
    private var originalOrientation: Int = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
    private var isExitingFullscreen = false
    private var isSwitchingTab = false
    private var isClosingTab = false
    @Volatile
    private var isActivityForeground = false
    private var activeProgressDialog: ProgressDialog? = null
    private var currentLanguageCode: String = ""
    @Volatile
    private var lastApprovedExternalNavUrl: String? = null
    private val tabCapturedMedia = java.util.WeakHashMap<TabModel, LinkedHashSet<String>>()
    private val autoDohProbedHosts = java.util.concurrent.ConcurrentHashMap.newKeySet<String>()
    @Volatile
    private var lastApprovedExternalNavMs: Long = 0L
    @Volatile
    private var pendingUserNavigationUrl: String? = null
    private val youtubeDocStartHandlers = java.util.WeakHashMap<WebView, ScriptHandler>()
    private val youtubeDocStartStates = java.util.WeakHashMap<WebView, Boolean>()
    private val shieldsDocStartHandlers = java.util.WeakHashMap<WebView, ScriptHandler>()
    private val shieldsDocStartStates = java.util.WeakHashMap<WebView, Boolean>()
    private val antiBlockDocStartHandlers = java.util.WeakHashMap<WebView, ScriptHandler>()
    private val antiBlockDocStartStates = java.util.WeakHashMap<WebView, Boolean>()
    @Volatile
    private var lastBlockedPopupToastMs: Long = 0L
    private val bgExecutor = java.util.concurrent.Executors.newFixedThreadPool(3)
    private val omniboxDebounceHandler = Handler(Looper.getMainLooper())
    private var omniboxPendingRunnable: Runnable? = null

    private var filePathCallback: ValueCallback<Array<Uri>>? = null
    private var cameraPhotoUri: Uri? = null
    private var cameraPhotoFile: File? = null
    private var cameraVideoUri: Uri? = null
    private var cameraVideoFile: File? = null
    private var pendingFileChooserParams: WebChromeClient.FileChooserParams? = null
    private var pendingWebPermissionRequest: PermissionRequest? = null

    private val fileChooserLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        val cb = filePathCallback
        filePathCallback = null
        if (cb == null) return@registerForActivityResult
        var results: Array<Uri>? = null
        if (result.resultCode == RESULT_OK) {
            val data = result.data
            val clip = data?.clipData
            if (clip != null && clip.itemCount > 0) {
                val list = ArrayList<Uri>(clip.itemCount)
                for (i in 0 until clip.itemCount) {
                    clip.getItemAt(i)?.uri?.let { list.add(it) }
                }
                if (list.isNotEmpty()) results = list.toTypedArray()
            } else if (data?.data != null) {
                results = arrayOf(data.data!!)
            } else {
                val pFile = cameraPhotoFile
                val pUri = cameraPhotoUri
                val vFile = cameraVideoFile
                val vUri = cameraVideoUri
                if (pFile != null && pUri != null && pFile.exists() && pFile.length() > 0L) {
                    results = arrayOf(pUri)
                } else if (vFile != null && vUri != null && vFile.exists() && vFile.length() > 0L) {
                    results = arrayOf(vUri)
                }
            }
        }
        cameraPhotoUri = null
        cameraPhotoFile = null
        cameraVideoUri = null
        cameraVideoFile = null
        try {
            cb.onReceiveValue(results)
        } catch (_: Exception) {}
    }

    private val mediaPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { grants ->
        val permReq = pendingWebPermissionRequest
        pendingWebPermissionRequest = null
        if (permReq != null) {
            try {
                val res = permReq.resources ?: emptyArray()
                val camGranted = grants[Manifest.permission.CAMERA] == true ||
                    ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED
                val micGranted = grants[Manifest.permission.RECORD_AUDIO] == true ||
                    ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
                val allowed = res.filter { r ->
                    when (r) {
                        PermissionRequest.RESOURCE_VIDEO_CAPTURE -> camGranted
                        PermissionRequest.RESOURCE_AUDIO_CAPTURE -> micGranted
                        else -> true
                    }
                }.toTypedArray()
                if (allowed.isNotEmpty()) permReq.grant(allowed) else permReq.deny()
            } catch (_: Exception) {
                try { permReq.deny() } catch (_: Exception) {}
            }
        }

        val fcParams = pendingFileChooserParams
        pendingFileChooserParams = null
        if (fcParams != null || filePathCallback != null) {
            launchFileChooserInternal(fcParams)
        }
    }

    private fun launchFileChooserInternal(fileChooserParams: WebChromeClient.FileChooserParams?) {
        val acceptTypes = fileChooserParams?.acceptTypes
            ?.flatMap { it.split(",") }
            ?.map { it.trim().lowercase() }
            ?.filter { it.isNotEmpty() } ?: emptyList()
        val wantsVideo = acceptTypes.any { it.contains("video") }
        val wantsImage = acceptTypes.isEmpty() || acceptTypes.any { it.contains("image") || it == "*/*" }
        val hasCameraPerm = ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED

        val extraIntents = mutableListOf<Intent>()
        cameraPhotoUri = null
        cameraPhotoFile = null
        cameraVideoUri = null
        cameraVideoFile = null

        if (hasCameraPerm) {
            val captureDir = File(cacheDir, "cam_captures").apply { mkdirs() }
            if (wantsImage) {
                try {
                    val photoFile = File.createTempFile("IMG_${System.currentTimeMillis()}_", ".jpg", captureDir)
                    val photoUri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", photoFile)
                    val captureIntent = Intent(MediaStore.ACTION_IMAGE_CAPTURE).apply {
                        putExtra(MediaStore.EXTRA_OUTPUT, photoUri)
                        addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION or Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    if (captureIntent.resolveActivity(packageManager) != null) {
                        cameraPhotoFile = photoFile
                        cameraPhotoUri = photoUri
                        extraIntents.add(captureIntent)
                    }
                } catch (_: Exception) {}
            }
            if (wantsVideo) {
                try {
                    val videoFile = File.createTempFile("VID_${System.currentTimeMillis()}_", ".mp4", captureDir)
                    val videoUri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", videoFile)
                    val vidIntent = Intent(MediaStore.ACTION_VIDEO_CAPTURE).apply {
                        putExtra(MediaStore.EXTRA_OUTPUT, videoUri)
                        addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION or Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    if (vidIntent.resolveActivity(packageManager) != null) {
                        cameraVideoFile = videoFile
                        cameraVideoUri = videoUri
                        extraIntents.add(vidIntent)
                    }
                } catch (_: Exception) {}
            }
        }

        val mimeType = when {
            acceptTypes.size == 1 && acceptTypes[0].contains("/") -> acceptTypes[0]
            wantsImage && !wantsVideo && acceptTypes.any { it.contains("image") } -> "image/*"
            wantsVideo && !wantsImage -> "video/*"
            else -> "*/*"
        }
        val contentIntent = Intent(Intent.ACTION_GET_CONTENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = mimeType
            if (acceptTypes.size > 1) {
                val cleanMimes = acceptTypes.filter { it.contains("/") }.toTypedArray()
                if (cleanMimes.isNotEmpty()) putExtra(Intent.EXTRA_MIME_TYPES, cleanMimes)
            }
            if (fileChooserParams?.mode == WebChromeClient.FileChooserParams.MODE_OPEN_MULTIPLE) {
                putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
            }
        }

        val chooserIntent = if (fileChooserParams?.isCaptureEnabled == true && extraIntents.size == 1) {
            // Still offer gallery alongside camera so devices/emulators without live cam can pick a photo
            Intent(Intent.ACTION_CHOOSER).apply {
                putExtra(Intent.EXTRA_INTENT, extraIntents[0])
                putExtra(Intent.EXTRA_TITLE, "Ambil Foto / Pilih Gambar")
                putExtra(Intent.EXTRA_INITIAL_INTENTS, arrayOf(contentIntent))
            }
        } else {
            Intent(Intent.ACTION_CHOOSER).apply {
                putExtra(Intent.EXTRA_INTENT, contentIntent)
                putExtra(Intent.EXTRA_TITLE, "Pilih Gambar / File")
                if (extraIntents.isNotEmpty()) {
                    putExtra(Intent.EXTRA_INITIAL_INTENTS, extraIntents.toTypedArray())
                }
            }
        }

        try {
            fileChooserLauncher.launch(chooserIntent)
        } catch (_: Exception) {
            try {
                filePathCallback?.onReceiveValue(null)
            } catch (_: Exception) {}
            filePathCallback = null
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        activeInstance = this
        currentLanguageCode = LocaleHelper.getLanguage(this)
        binding = ActivityMainBinding.inflate(layoutInflater)
        setContentView(binding.root)

        setupBackPressHandler()
        setupListeners()
        setupOmniboxSuggestions()

        if (isCleanIncognitoMode) {
            // Ensure previous isolated storage (e.g., if process was force-killed) starts 100% clean
            wipeCleanIncognitoStorage(false)
            TabManager.tabs.clear()
            TabManager.tabHistoryStack.clear()
        }

        // Restore previous session tabs or create initial tab (never restore in Clean Incognito)
        val cleanUrl = if (isCleanIncognitoMode) intent?.getStringExtra(EXTRA_CLEAN_INCOGNITO_URL) else null
        val incomingUrl = cleanUrl ?: intent?.dataString
        val hasRestored = if (!isCleanIncognitoMode) {
            val restored = TabManager.restoreSession(this) && TabManager.tabs.isNotEmpty()
            if (!restored) {
                TabManager.tabs.clear()
                TabManager.tabHistoryStack.clear()
                TabManager.activeTabIndex = 0
            }
            restored
        } else {
            false
        }
        val initialTab = when {
            !incomingUrl.isNullOrBlank() -> TabManager.createTab(incomingUrl, isPrivate = isCleanIncognitoMode)
            hasRestored -> TabManager.getActiveTab() ?: TabManager.tabs[0]
            else -> TabManager.createTab("adenix://newtab", isPrivate = isCleanIncognitoMode)
        }

        updateAntiBlockUi()

        if (isCleanIncognitoMode) {
            isProfileUnlocked = true
            switchToTab(initialTab)
            binding.tvTabCount.text = TabManager.tabs.size.toString()
            Toast.makeText(this, getString(R.string.clean_incognito_activated), Toast.LENGTH_SHORT).show()
        } else {
            val activeProfile = ProfileManager.getActiveProfile(this)
            val needsLock = activeProfile.isLocked && !ProfileManager.consumePendingUnlock(this, activeProfile.id)
            if (needsLock) {
                isProfileUnlocked = false
                pendingInitialTab = initialTab
                binding.webContainer.visibility = View.INVISIBLE
                binding.topBar.visibility = View.INVISIBLE
                binding.bottomBar.visibility = View.INVISIBLE
                binding.tvTabCount.text = TabManager.tabs.size.toString()
                showProfileUnlockDialog(activeProfile, isStartupLock = true)
            } else {
                isProfileUnlocked = true
                switchToTab(initialTab)
                binding.tvTabCount.text = TabManager.tabs.size.toString()
            }

            // Request Notification permission on Android 13+ so download progress notifications show up reliably
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
                    requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 101)
                }
            }

            // 2. In-App Auto-Update Check
            binding.root.postDelayed({
                if (isProfileUnlocked) {
                    AppUpdateManager.checkUpdate(this, isManual = false)
                }
            }, 3000)
        }
    }

    override fun onUserLeaveHint() {
        super.onUserLeaveHint()
        // Seamless background audio playback is maintained by AdenixWebView
        // without shrinking into an intrusive PiP box.
    }

    override fun onPause() {
        isActivityForeground = false
        super.onPause()
        if (!isCleanIncognitoMode) {
            TabManager.saveSession(this)
        }
        val prefs = ProfileManager.getProfilePrefs(this)
        val isBgPlayback = prefs.getBoolean("pref_background_playback", true)
        val activeTab = TabManager.getActiveTab()
        TabManager.tabs.forEach { t ->
            val wv = t.webView ?: return@forEach
            val isActiveBgAllowed = isBgPlayback && t.id == activeTab?.id
            (wv as? AdenixWebView)?.isActiveForegroundTab = (t.id == activeTab?.id)
            if (!isActiveBgAllowed) {
                wv.onPause()
            }
        }
    }

    override fun onStop() {
        super.onStop()
        if (!isCleanIncognitoMode) {
            TabManager.saveSession(this)
        }
    }

    override fun onResume() {
        isActivityForeground = true
        super.onResume()
        val activeLang = LocaleHelper.getLanguage(this)
        if (activeLang != currentLanguageCode) {
            currentLanguageCode = activeLang
            recreate()
            return
        }
        if (!isCleanIncognitoMode && !isProfileUnlocked) {
            if (!isUnlockDialogVisible) {
                showProfileUnlockDialog(ProfileManager.getActiveProfile(this), isStartupLock = true)
            }
            return
        }
        if (TabManager.tabs.isEmpty()) {
            val fallbackTab = TabManager.createTab("adenix://newtab", isPrivate = isCleanIncognitoMode)
            switchToTab(fallbackTab)
        } else {
            val activeTab = TabManager.getActiveTab() ?: TabManager.tabs[0]
            val currentWv = activeTab.webView
            if (currentWv == null || currentWv.context !== this || currentWv.parent !== binding.webContainer || binding.webContainer.childCount == 0) {
                switchToTab(activeTab)
            } else {
                currentWv.visibility = View.VISIBLE
                (currentWv as? AdenixWebView)?.apply {
                    isActiveForegroundTab = true
                    refreshBackgroundPlaybackPref()
                }
                currentWv.bringToFront()
                try { currentWv.onResume() } catch (_: Exception) {}
                try { currentWv.resumeTimers() } catch (_: Exception) {}
                currentWv.requestLayout()
                currentWv.invalidate()
                val curWvu = currentWv.url
                if (curWvu.isNullOrBlank() || (curWvu == "about:blank" && activeTab.url != "about:blank")) {
                    val reloadTarget = if (activeTab.url.isBlank() || activeTab.url == "adenix://newtab") {
                        buildNewTabHtmlUrl(activeTab.isPrivate)
                    } else {
                        activeTab.url
                    }
                    currentWv.loadUrl(reloadTarget)
                }
                syncAllDocStartScripts(currentWv)
                injectAdDefuserScript(currentWv)
                injectYouTubeAdBlocker(currentWv, activeTab.url)
                updateOmnibox(activeTab.url)
                updateNavButtons()
                updateBookmarkButtonState()
                applyThemeForTab(activeTab)
            }
        }
        updateFloatingDownloadButton()
        restoreVisibleBrowserChrome()
        if (!isCleanIncognitoMode) {
            AppUpdateManager.checkPendingInstall(this)
        }
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level == android.content.ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) {
            return
        }
        if (level == android.content.ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW) {
            AntiBlockEngine.clearTransientCaches()
            hibernateExcessTabs(maxLive = 4)
        } else if (level >= android.content.ComponentCallbacks2.TRIM_MEMORY_RUNNING_CRITICAL) {
            AntiBlockEngine.clearTransientCaches()
            hibernateExcessTabs(maxLive = 2)
            val activeId = TabManager.getActiveTab()?.id
            TabManager.tabs.forEach { t ->
                if (t.id != activeId) {
                    t.thumbnail = null
                }
            }
        }
    }

    override fun onLowMemory() {
        super.onLowMemory()
        AntiBlockEngine.clearTransientCaches()
        hibernateExcessTabs(maxLive = 1)
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        exitFullscreenVideo()
        val cleanUrl = if (isCleanIncognitoMode) intent?.getStringExtra(EXTRA_CLEAN_INCOGNITO_URL) else null
        val targetUrl = cleanUrl ?: intent?.dataString
        targetUrl?.let { url ->
            val tab = TabManager.createTab(url, isPrivate = isCleanIncognitoMode)
            if (!isCleanIncognitoMode && !isProfileUnlocked) {
                pendingInitialTab = tab
                binding.tvTabCount.text = TabManager.tabs.size.toString()
                if (!isUnlockDialogVisible) {
                    showProfileUnlockDialog(ProfileManager.getActiveProfile(this), isStartupLock = true)
                }
            } else {
                switchToTab(tab)
                binding.tvTabCount.text = TabManager.tabs.size.toString()
            }
        }
    }

    override fun onDestroy() {
        isActivityForeground = false
        exitFullscreenVideo()
        dismissActiveProgressDialog()
        omniboxPendingRunnable?.let { omniboxDebounceHandler.removeCallbacks(it) }
        omniboxPendingRunnable = null
        try { bgExecutor.shutdownNow() } catch (_: Exception) {}
        if (isCleanIncognitoMode) {
            wipeCleanIncognitoStorage(true)
            TabManager.closeAllTabs()
            wipeCleanIncognitoStorage(false)
        } else {
            TabManager.saveSession(this)
            if (!isChangingConfigurations) {
                TabManager.destroyAllWebViewsKeepTabs()
                TabManager.tabs.clear()
                TabManager.tabHistoryStack.clear()
                TabManager.activeTabIndex = 0
            }
            if (activeInstance == this) activeInstance = null
        }
        super.onDestroy()
    }

    fun getActiveTabUrl(): String? = TabManager.getActiveTab()?.url

    fun getActiveTabHost(): String? = try {
        val u = TabManager.getActiveTab()?.url ?: ""
        Uri.parse(u).host
    } catch (_: Exception) { null }

    private var lastBackPressTime = 0L

    private fun dismissActiveProgressDialog() {
        try {
            if (activeProgressDialog?.isShowing == true) {
                activeProgressDialog?.dismiss()
            }
        } catch (_: Exception) {}
        activeProgressDialog = null
    }

    private fun restoreVisibleBrowserChrome() {
        if (!isCleanIncognitoMode && !isProfileUnlocked) return
        if (binding.fullscreenVideoContainer.visibility == View.VISIBLE || customView != null) return
        if (binding.topBar.visibility != View.VISIBLE) binding.topBar.visibility = View.VISIBLE
        if (binding.bottomBar.visibility != View.VISIBLE) binding.bottomBar.visibility = View.VISIBLE
        if (binding.swipeRefresh.visibility != View.VISIBLE) binding.swipeRefresh.visibility = View.VISIBLE
        if (binding.webContainer.visibility != View.VISIBLE) binding.webContainer.visibility = View.VISIBLE
    }

    fun handleBackNavigation(): Boolean {
        if (isFinishing || isDestroyed) return true

        // Cancel any lingering modal spinner or pull-to-refresh indicator
        dismissActiveProgressDialog()
        binding.swipeRefresh.isRefreshing = false

        // 1. Fullscreen Video (also clears any stuck overlay even if customView is null)
        if (customView != null || binding.fullscreenVideoContainer.visibility == View.VISIBLE) {
            exitFullscreenVideo()
            return true
        }

        // 2. Tab Switcher Overlay
        if (binding.tabSwitcherOverlay.visibility == View.VISIBLE) {
            hideVisualTabSwitcher()
            return true
        }

        // 3. Omnibox Suggestions / Focus (Like Chrome / Brave)
        if (binding.suggestionsContainer.visibility == View.VISIBLE || binding.etOmnibox.hasFocus()) {
            dismissOmnibox()
            return true
        }

        // 4. In-page WebView back navigation (like Brave / Chrome / Firefox)
        val activeTab = TabManager.getActiveTab()
        val wv = activeTab?.webView
        if (wv != null && wv.canGoBack()) {
            wv.goBack()
            return true
        }

        // 5. At Root of current tab history:
        // If this tab was opened as a child tab from another tab, or if other tabs exist in stack:
        // Close the current tab and return to the parent / previous tab (Brave / Chrome / UC Browser behavior)
        if (activeTab != null && TabManager.tabs.size > 1 && !isClosingTab) {
            val parentTab = TabManager.tabs.firstOrNull { it.id == activeTab.parentTabId && it.id != activeTab.id }
            val targetTab = parentTab
                ?: TabManager.getPreviousActiveTab()?.takeIf { it.id != activeTab.id }
                ?: TabManager.tabs.firstOrNull { it.id != activeTab.id }
            if (targetTab != null) {
                val currentIndex = TabManager.tabs.indexOfFirst { it.id == activeTab.id }
                if (currentIndex >= 0) {
                    isClosingTab = true
                    try {
                        clearDocStartScripts(activeTab.webView)
                        synchronized(tabCapturedMedia) { tabCapturedMedia.remove(activeTab) }
                        TabManager.closeTab(currentIndex)
                        switchToTab(targetTab)
                    } finally {
                        isClosingTab = false
                    }
                    return true
                }
            }
        }

        // 6. At the root of the FIRST / ONLY remaining tab:
        // Prompt user: double-tap Back within 2 seconds to exit without losing open tabs
        val now = System.currentTimeMillis()
        if (now - lastBackPressTime < 2000) {
            finish()
        } else {
            lastBackPressTime = now
            Toast.makeText(this, "Tekan sekali lagi untuk keluar", Toast.LENGTH_SHORT).show()
        }
        return true
    }

    private fun setupBackPressHandler() {
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                handleBackNavigation()
            }
        })
    }

    fun dismissOmnibox() {
        hideOmniboxSuggestions()
        hideKeyboard()
        binding.etOmnibox.clearFocus()
        binding.rootLayout.requestFocus()

        val activeTab = TabManager.getActiveTab()
        val currentUrl = activeTab?.url ?: ""
        val displayUrl = if (currentUrl.isEmpty() || currentUrl == "adenix://newtab" || currentUrl == "about:blank" || currentUrl.startsWith("file:///android_asset/pages/newtab.html")) {
            ""
        } else {
            currentUrl
        }
        binding.etOmnibox.setText(displayUrl)
    }

    fun exitFullscreenVideo() {
        if (isExitingFullscreen) return
        val hasStuckUi = binding.fullscreenVideoContainer.visibility == View.VISIBLE ||
            binding.fullscreenVideoHolder.childCount > 0 ||
            ((isProfileUnlocked || isCleanIncognitoMode) && (binding.topBar.visibility != View.VISIBLE ||
                binding.bottomBar.visibility != View.VISIBLE ||
                binding.swipeRefresh.visibility != View.VISIBLE))
        if (customView == null && customViewCallback == null && !hasStuckUi) return

        isExitingFullscreen = true
        try {
            val cb = customViewCallback
            customView = null
            customViewCallback = null

            binding.fullscreenVideoHolder.removeAllViews()
            binding.fullscreenVideoContainer.visibility = View.GONE

            if (isProfileUnlocked || isCleanIncognitoMode) {
                binding.topBar.visibility = View.VISIBLE
                binding.bottomBar.visibility = View.VISIBLE
                binding.swipeRefresh.visibility = View.VISIBLE
                binding.webContainer.visibility = View.VISIBLE
                updateFloatingDownloadButton()
            }

            // Restore system UI
            try {
                WindowCompat.setDecorFitsSystemWindows(window, true)
                WindowInsetsControllerCompat(window, window.decorView).show(WindowInsetsCompat.Type.systemBars())
            } catch (_: Exception) {}

            // Restore screen orientation
            requestedOrientation = originalOrientation

            try {
                cb?.onCustomViewHidden()
            } catch (_: Exception) {}
        } finally {
            isExitingFullscreen = false
        }
    }

    private fun setupListeners() {
        // Omnibox submit
        binding.etOmnibox.setOnEditorActionListener { _, actionId, event ->
            if (actionId == EditorInfo.IME_ACTION_GO ||
                (event != null && event.keyCode == KeyEvent.KEYCODE_ENTER && event.action == KeyEvent.ACTION_DOWN)
            ) {
                val query = binding.etOmnibox.text.toString().trim()
                if (query.isNotEmpty()) {
                    loadQueryOrUrl(query)
                }
                true
            } else {
                false
            }
        }

        binding.etOmnibox.setOnFocusChangeListener { _, hasFocus ->
            if (hasFocus) {
                binding.etOmnibox.selectAll()
                showOmniboxSuggestions(binding.etOmnibox.text.toString())
            } else {
                hideOmniboxSuggestions()
            }
        }

        binding.etOmnibox.setOnClickListener {
            if (binding.etOmnibox.hasFocus()) {
                showOmniboxSuggestions(binding.etOmnibox.text.toString())
            }
        }

        binding.etOmnibox.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                if (binding.etOmnibox.hasFocus()) {
                    showOmniboxSuggestions(s?.toString() ?: "")
                }
                binding.btnClearUrl.visibility = if (!s.isNullOrEmpty()) View.VISIBLE else View.GONE
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        binding.btnClearUrl.setOnClickListener {
            binding.etOmnibox.setText("")
            showOmniboxSuggestions("")
        }

        // Current Page Action Card (Chrome-style Share, Copy, Edit)
        binding.btnCurrentPageCopy.setOnClickListener {
            val activeTab = TabManager.getActiveTab()
            val url = activeTab?.url ?: ""
            if (url.isNotEmpty() && !url.startsWith("adenix://newtab")) {
                val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                clipboard.setPrimaryClip(ClipData.newPlainText("URL", url))
                Toast.makeText(this, "Tautan disalin ke papan klip", Toast.LENGTH_SHORT).show()
                dismissOmnibox()
            }
        }

        binding.btnCurrentPageShare.setOnClickListener {
            val activeTab = TabManager.getActiveTab()
            val url = activeTab?.url ?: ""
            if (url.isNotEmpty() && !url.startsWith("adenix://newtab")) {
                try {
                    val shareIntent = Intent(Intent.ACTION_SEND).apply {
                        type = "text/plain"
                        putExtra(Intent.EXTRA_SUBJECT, activeTab?.title ?: "Tautan Web")
                        putExtra(Intent.EXTRA_TEXT, url)
                    }
                    startActivity(Intent.createChooser(shareIntent, "Bagikan Tautan"))
                    dismissOmnibox()
                } catch (e: Exception) {
                    Toast.makeText(this, "Gagal membagikan tautan: ${e.message}", Toast.LENGTH_SHORT).show()
                }
            }
        }

        binding.btnCurrentPageEdit.setOnClickListener {
            val activeTab = TabManager.getActiveTab()
            val url = activeTab?.url ?: ""
            if (url.isNotEmpty() && !url.startsWith("adenix://newtab")) {
                binding.etOmnibox.setText(url)
                binding.etOmnibox.setSelection(url.length)
                binding.etOmnibox.requestFocus()
                showKeyboard()
            }
        }

        binding.layoutCurrentPageText.setOnClickListener {
            dismissOmnibox()
            TabManager.getActiveTab()?.webView?.reload()
        }

        // Anti-Blokir Quick Toggle Button
        binding.btnAntiBlock.setOnClickListener {
            val newState = !AntiBlockEngine.isEnabled
            AntiBlockEngine.setEnabled(newState)
            updateAntiBlockUi()
            val msg = if (newState) {
                "Anti-Blokir AKTIF (Bypass DoH ${AntiBlockEngine.currentProvider.displayName})"
            } else {
                "Anti-Blokir NONAKTIF"
            }
            Toast.makeText(this, msg, Toast.LENGTH_SHORT).show()
            TabManager.getActiveTab()?.webView?.reload()
        }

        // Shields Button
        binding.btnShields.setOnClickListener {
            val count = ShieldsEngine.blockedCount.get()
            AlertDialog.Builder(this)
                .setTitle("🛡️ Adenix Shields")
                .setMessage("Proteksi Iklan & Pelacak Aktif.\nTotal diblokir sejauh ini: $count elemen.")
                .setPositiveButton("OK", null)
                .setNeutralButton(if (ShieldsEngine.isEnabled) "Nonaktifkan" else "Aktifkan") { _, _ ->
                    ShieldsEngine.setEnabled(!ShieldsEngine.isEnabled)
                    syncAllTabsYouTubeDocStartScripts()
                    Toast.makeText(
                        this,
                        if (ShieldsEngine.isEnabled) "Shields Diaktifkan" else "Shields Dinonaktifkan",
                        Toast.LENGTH_SHORT
                    ).show()
                    TabManager.getActiveTab()?.webView?.reload()
                }
                .show()
        }

        // Bookmark Button (Star Icon in Omnibox Bar)
        binding.btnBookmark.setOnClickListener {
            val activeTab = TabManager.getActiveTab()
            val url = activeTab?.url ?: activeTab?.webView?.url ?: ""
            if (url.isBlank() || url.startsWith("adenix://") || url.startsWith("about:") || url.startsWith("file:///")) {
                Toast.makeText(this, "Halaman ini tidak dapat disimpan ke markah", Toast.LENGTH_SHORT).show()
                return@setOnClickListener
            }
            val title = activeTab?.title?.ifBlank { activeTab.webView?.title ?: url } ?: url
            val isSaved = BookmarkManager.isBookmarked(this, url)
            if (isSaved) {
                BookmarkManager.removeBookmark(this, url)
                Toast.makeText(this, "Dihapus dari Markah", Toast.LENGTH_SHORT).show()
            } else {
                BookmarkManager.addBookmark(this, title, url)
                Toast.makeText(this, "Ditambahkan ke Markah: $title", Toast.LENGTH_SHORT).show()
            }
            updateBookmarkButtonState()
        }
        updateBookmarkButtonState()

        // Swipe-to-refresh: strictly only trigger when the user is scrolled to the very top (Y=0)
        binding.swipeRefresh.setOnChildScrollUpCallback { _, _ ->
            val tab = TabManager.getActiveTab()
            val wv = tab?.webView
            if (wv != null) {
                wv.canScrollVertically(-1) || wv.scrollY > 0
            } else {
                false
            }
        }

        binding.swipeRefresh.setOnRefreshListener {
            TabManager.getActiveTab()?.webView?.reload()
            binding.swipeRefresh.postDelayed({
                binding.swipeRefresh.isRefreshing = false
            }, 3500)
        }

        // Bottom Bar Navigation
        binding.btnBack.setOnClickListener {
            TabManager.getActiveTab()?.webView?.let {
                if (it.canGoBack()) it.goBack()
            }
        }

        binding.btnForward.setOnClickListener {
            TabManager.getActiveTab()?.webView?.let {
                if (it.canGoForward()) it.goForward()
            }
        }

        binding.btnHome.setOnClickListener {
            loadQueryOrUrl("adenix://newtab")
        }

        binding.btnTabs.setOnClickListener {
            showVisualTabSwitcher()
        }

        binding.btnMore.setOnClickListener { view ->
            showBrowserMenu(view)
        }

        // Switch to Clean Player from Fullscreen Video mode
        binding.btnSwitchToCleanPlayer.setOnClickListener {
            val activeTab = TabManager.getActiveTab()
            val wv = activeTab?.webView
            val curUrl = wv?.url ?: activeTab?.url ?: ""
            val curTitle = wv?.title ?: activeTab?.title ?: "Adenix Clean Player"
            val targetUrl = activeTab?.lastMediaUrl ?: curUrl

            exitFullscreenVideo()
            val curCookies = try { CookieManager.getInstance().getCookie(curUrl) } catch (_: Exception) { null }
            VideoPlayerActivity.start(
                this,
                targetUrl,
                curTitle,
                curUrl,
                isPrivate = activeTab?.isPrivate == true || isCleanIncognitoMode,
                referer = curUrl,
                userAgent = wv?.settings?.userAgentString,
                cookieHeader = curCookies
            )
        }

        // Floating Video Controls: Play in Clean Native Player & Download
        // Floating Video Controls: Multi-Source Auto-Detection, Selection & Playback
        binding.btnFloatingPlayVideo.setOnClickListener {
            val activeTab = TabManager.getActiveTab() ?: return@setOnClickListener
            val wv = activeTab.webView ?: return@setOnClickListener

            extractPageMediaSources(wv) { pageTitle, pageUrl, sources ->
                val playSources = sources.filter { it.type != "download" }.ifEmpty { sources }
                if (playSources.isEmpty()) {
                    playChosenMediaSource(pageUrl, pageTitle, pageUrl)
                } else if (playSources.size == 1) {
                    playChosenMediaSource(playSources[0].url, pageTitle, pageUrl)
                } else {
                    val titles = playSources.map { "🎬 ${it.title}" }.toTypedArray()
                    androidx.appcompat.app.AlertDialog.Builder(this)
                        .setTitle("🎬 Pilih Sumber Video (${playSources.size} Tersedia)")
                        .setItems(titles) { _, which ->
                            val chosen = playSources[which]
                            playChosenMediaSource(chosen.url, pageTitle, pageUrl)
                        }
                        .setNegativeButton("Batal", null)
                        .show()
                }
            }
        }

        binding.btnFloatingDownloadVideo.setOnClickListener {
            val activeTab = TabManager.getActiveTab() ?: return@setOnClickListener
            val wv = activeTab.webView ?: return@setOnClickListener
            val effectiveUrl = wv.url?.takeIf { it.isNotBlank() } ?: activeTab.url
            val currentUrl = effectiveUrl.lowercase()
            val isYouTube = currentUrl.contains("youtube.com") || currentUrl.contains("youtu.be")

            if (isYouTube) {
                val pageTitle = wv.title?.takeIf { it.isNotBlank() } ?: activeTab.title ?: "YouTube Video"
                downloadChosenMediaSource(effectiveUrl, pageTitle, effectiveUrl)
                return@setOnClickListener
            }

            extractPageMediaSources(wv) { pageTitle, pageUrl, sources ->
                val dlSources = sources.filter { it.type == "download" || it.type == "direct" }.ifEmpty { sources }
                if (dlSources.isEmpty()) {
                    downloadChosenMediaSource(pageUrl, pageTitle, pageUrl)
                } else if (dlSources.size == 1) {
                    downloadChosenMediaSource(dlSources[0].url, pageTitle, pageUrl)
                } else {
                    val titles = dlSources.map { "⬇️ ${it.title}" }.toTypedArray()
                    androidx.appcompat.app.AlertDialog.Builder(this)
                        .setTitle("⬇️ Pilih Sumber / Kualitas Unduhan")
                        .setItems(titles) { _, which ->
                            val chosen = dlSources[which]
                            downloadChosenMediaSource(chosen.url, pageTitle, pageUrl)
                        }
                        .setNegativeButton("Batal", null)
                        .show()
                }
            }
        }

        binding.btnFloatingVideoDlClose.setOnClickListener {
            binding.layoutFloatingVideoDl.visibility = View.GONE
        }

        setupDraggableFloatingButtons()

        // Visual Grid Tab Switcher Overlay controls
        binding.btnTabSegmentNormal.setOnClickListener {
            tabSwitcherShowPrivate = false
            updateTabSwitcherSegments()
            refreshTabSwitcherGrid()
        }

        binding.btnTabSegmentPrivate.setOnClickListener {
            tabSwitcherShowPrivate = true
            updateTabSwitcherSegments()
            refreshTabSwitcherGrid()
        }

        binding.etTabSearch.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                refreshTabSwitcherGrid()
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        binding.btnAddTabFromSwitcher.setOnClickListener {
            val newTab = TabManager.createTab("adenix://newtab", isPrivate = tabSwitcherShowPrivate)
            switchToTab(newTab)
            hideVisualTabSwitcher()
        }

        binding.btnTabSwitcherDone.setOnClickListener {
            hideVisualTabSwitcher()
        }

        binding.btnTabSwitcherMenu.setOnClickListener { view ->
            showTabSwitcherMenu(view)
        }

        setupTabSwitcherRecyclerView()
    }

    private fun setupDraggableFloatingButtons() {
        val prefs = ProfileManager.getProfilePrefs(this)
        val savedX = prefs.getFloat("pref_floating_video_x", -1f)
        val savedY = prefs.getFloat("pref_floating_video_y", -1f)
        if (savedX >= 0 && savedY >= 0) {
            binding.layoutFloatingVideoDl.x = savedX
            binding.layoutFloatingVideoDl.y = savedY
        }

        var dX = 0f
        var dY = 0f
        var startX = 0f
        var startY = 0f
        var isDragging = false
        val touchSlop = ViewConfiguration.get(this).scaledTouchSlop

        val dragListener = View.OnTouchListener { _, event ->
            val targetView = binding.layoutFloatingVideoDl
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    dX = targetView.x - event.rawX
                    dY = targetView.y - event.rawY
                    startX = event.rawX
                    startY = event.rawY
                    isDragging = false
                    true
                }
                MotionEvent.ACTION_MOVE -> {
                    val diffX = Math.abs(event.rawX - startX)
                    val diffY = Math.abs(event.rawY - startY)
                    if (diffX > touchSlop || diffY > touchSlop) {
                        isDragging = true
                    }
                    if (isDragging) {
                        val parent = targetView.parent as? View ?: return@OnTouchListener true
                        val minX = 0f
                        val maxX = (parent.width - targetView.width).toFloat().coerceAtLeast(0f)
                        val minY = binding.topBar.bottom.toFloat()
                        val maxY = (binding.bottomBar.top - targetView.height).toFloat().coerceAtLeast(minY)

                        targetView.x = (event.rawX + dX).coerceIn(minX, maxX)
                        targetView.y = (event.rawY + dY).coerceIn(minY, maxY)
                    }
                    true
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    if (isDragging) {
                        prefs.edit()
                            .putFloat("pref_floating_video_x", targetView.x)
                            .putFloat("pref_floating_video_y", targetView.y)
                            .apply()
                    }
                    true
                }
                else -> false
            }
        }

        binding.btnFloatingDragHandle.setOnTouchListener(dragListener)
    }

    private fun updateAntiBlockUi() {
        binding.btnAntiBlock.visibility = View.GONE
    }

    private fun loadQueryOrUrl(input: String) {
        dismissOmnibox()
        val activeTab = TabManager.getActiveTab()
        val isPriv = activeTab?.isPrivate ?: false
        val target = when {
            input.equals("adenix://newtab", ignoreCase = true) || input.equals("about:blank", ignoreCase = true) -> {
                buildNewTabHtmlUrl(isPriv)
            }
            input.startsWith("http://") || input.startsWith("https://") || input.startsWith("file://") -> {
                input
            }
            input.contains(".") && !input.contains(" ") -> {
                "https://$input"
            }
            else -> {
                "https://www.google.com/search?q=" + Uri.encode(input)
            }
        }

        activeTab?.let { tab ->
            if (target.startsWith("http://") || target.startsWith("https://")) {
                pendingUserNavigationUrl = target
            }
            tab.url = if (input.equals("adenix://newtab", ignoreCase = true) || input.equals("about:blank", ignoreCase = true)) {
                "adenix://newtab"
            } else {
                target
            }
            tab.lastMediaUrl = null
            if (tab.webView == null) {
                switchToTab(tab)
            } else {
                tab.webView?.loadUrl(target)
            }
        }
    }

    private fun hibernateExcessTabs(maxLive: Int = 4) {
        val active = TabManager.getActiveTab()
        // Reclaim off-screen tab thumbnails when many tabs accumulate to avoid heap exhaustion
        if (TabManager.tabs.size > 8) {
            val recentCutOff = (TabManager.tabHistoryStack.size - 6).coerceAtLeast(0)
            val recentIds = TabManager.tabHistoryStack.drop(recentCutOff).toHashSet()
            TabManager.tabs.forEach { t ->
                if (t.id != active?.id && !recentIds.contains(t.id)) {
                    t.thumbnail = null
                }
            }
        }
        val liveBgTabs = TabManager.tabs.filter { it.id != active?.id && it.webView != null }
        val allowedBg = (maxLive - 1).coerceAtLeast(0)
        if (liveBgTabs.size <= allowedBg) return
        val toHibernateCount = liveBgTabs.size - allowedBg
        val ordered = liveBgTabs.sortedBy { t ->
            val idx = TabManager.tabHistoryStack.indexOf(t.id)
            if (idx >= 0) idx else -1
        }
        for (i in 0 until toHibernateCount.coerceAtMost(ordered.size)) {
            val victim = ordered[i]
            val wv = victim.webView ?: continue
            val liveUrl = wv.url ?: victim.url
            if (!liveUrl.isNullOrBlank() && liveUrl != "about:blank" &&
                !liveUrl.startsWith("adenix://") && !liveUrl.startsWith("file:///android_asset/pages/newtab.html")
            ) {
                try {
                    val b = Bundle()
                    wv.saveState(b)
                    victim.savedState = if (!b.isEmpty) b else null
                } catch (_: Exception) {
                    victim.savedState = null
                }
            } else {
                victim.savedState = null
            }
            clearDocStartScripts(wv)
            TabManager.destroyWebViewSafely(wv)
            victim.webView = null
        }
    }

    private fun pauseTabWebViewMedia(wv: WebView?) {
        if (wv == null) return
        (wv as? AdenixWebView)?.isActiveForegroundTab = false
        try {
            wv.evaluateJavascript(
                "try{document.querySelectorAll('video,audio').forEach(function(m){if(!m.paused)m.pause()})}catch(_){}",
                null
            )
        } catch (_: Exception) {}
    }

    private fun switchToTab(tab: TabModel) {
        if (isFinishing || isDestroyed) return
        val prevActive = TabManager.getActiveTab()
        exitFullscreenVideo()
        if (prevActive != null && prevActive.id != tab.id) {
            captureCurrentTabThumbnail()
        }
        hideOmniboxSuggestions()
        binding.swipeRefresh.isRefreshing = false

        isSwitchingTab = true
        try {
            val idx = TabManager.tabs.indexOfFirst { it.id == tab.id }
            if (idx >= 0) {
                TabManager.activeTabIndex = idx
            }
            TabManager.recordTabVisited(tab.id)

            // Pause HTML5 media and hide background live WebViews without detaching their compositor surfaces
            val liveWebViews = HashSet<WebView>(TabManager.tabs.size)
            TabManager.tabs.forEach { t -> t.webView?.let { liveWebViews.add(it) } }
            for (ci in binding.webContainer.childCount - 1 downTo 0) {
                val child = binding.webContainer.getChildAt(ci)
                if (child !is WebView || !liveWebViews.contains(child)) {
                    binding.webContainer.removeViewAt(ci)
                }
            }

            TabManager.tabs.forEach { other ->
                if (other.id != tab.id) {
                    other.webView?.let { otherWv ->
                        pauseTabWebViewMedia(otherWv)
                        try { otherWv.onPause() } catch (_: Exception) {}
                        otherWv.visibility = View.GONE
                    }
                }
            }

            var webView = tab.webView
            if (webView != null && webView.context !== this) {
                clearDocStartScripts(webView)
                TabManager.destroyWebViewSafely(webView)
                tab.webView = null
                webView = null
            }

            var newlyCreated = false
            if (webView == null) {
                webView = createWebView(tab)
                tab.webView = webView
                newlyCreated = true
            }

            if (webView.parent !== binding.webContainer) {
                (webView.parent as? ViewGroup)?.removeView(webView)
                binding.webContainer.addView(
                    webView,
                    android.widget.FrameLayout.LayoutParams(
                        android.view.ViewGroup.LayoutParams.MATCH_PARENT,
                        android.view.ViewGroup.LayoutParams.MATCH_PARENT
                    )
                )
            }

            (webView as? AdenixWebView)?.apply {
                isActiveForegroundTab = true
                refreshBackgroundPlaybackPref()
            }
            webView.visibility = View.VISIBLE
            webView.bringToFront()
            try { webView.onResume() } catch (_: Exception) {}
            try { webView.resumeTimers() } catch (_: Exception) {}
            webView.isFocusable = true
            webView.isFocusableInTouchMode = true
            webView.requestFocus()
            webView.requestLayout()
            webView.invalidate()

            if (newlyCreated && !tab.isPendingPopupTransport) {
                val saved = tab.savedState
                tab.savedState = null
                val restoredList = if (saved != null && !saved.isEmpty) {
                    try { webView.restoreState(saved) } catch (_: Exception) { null }
                } else null
                val restoredUrl = restoredList?.currentItem?.url
                val restoredOk = restoredList != null && restoredList.size > 0 &&
                    !restoredUrl.isNullOrBlank() && !restoredUrl.equals("about:blank", ignoreCase = true)
                if (!restoredOk) {
                    val targetUrl = tab.url
                    if (targetUrl.isBlank() || targetUrl == "adenix://newtab" || targetUrl == "about:blank") {
                        webView.loadUrl(buildNewTabHtmlUrl(tab.isPrivate))
                    } else {
                        webView.loadUrl(targetUrl)
                    }
                } else {
                    val expectedTabUrl = tab.url
                    val attachedWv = webView
                    attachedWv.postDelayed({
                        if (!isFinishing && !isDestroyed && TabManager.getActiveTab()?.id == tab.id && tab.webView === attachedWv) {
                            val curWvu = attachedWv.url
                            if (curWvu.isNullOrBlank() || (curWvu == "about:blank" && expectedTabUrl != "about:blank")) {
                                val fallbackLoad = if (expectedTabUrl.isBlank() || expectedTabUrl == "adenix://newtab") {
                                    buildNewTabHtmlUrl(tab.isPrivate)
                                } else {
                                    expectedTabUrl
                                }
                                attachedWv.loadUrl(fallbackLoad)
                            }
                        }
                    }, 400L)
                }
            } else if (!tab.isPendingPopupTransport) {
                val curWvu = webView.url
                if (curWvu.isNullOrBlank() || (curWvu == "about:blank" && tab.url != "about:blank")) {
                    val fallbackLoad = if (tab.url.isBlank() || tab.url == "adenix://newtab") {
                        buildNewTabHtmlUrl(tab.isPrivate)
                    } else {
                        tab.url
                    }
                    webView.loadUrl(fallbackLoad)
                }
            }

            hibernateExcessTabs(maxLive = 4)

            binding.tvTabCount.text = TabManager.tabs.size.toString()
            applyThemeForTab(tab)
            updateOmnibox(tab.url)
            updateNavButtons()
            updateFloatingDownloadButton()
            updateBookmarkButtonState()
            restoreVisibleBrowserChrome()
        } finally {
            isSwitchingTab = false
        }
    }

    private fun applyThemeForTab(tab: TabModel) {
        if (tab.isPrivate) {
            val privateSurface = ContextCompat.getColor(this, R.color.private_surface)
            val privateBg = ContextCompat.getColor(this, R.color.private_bg)
            val privateAccent = ContextCompat.getColor(this, R.color.private_accent)

            binding.topBar.setBackgroundColor(privateSurface)
            binding.bottomBar.setBackgroundColor(privateSurface)
            binding.rootLayout.setBackgroundColor(privateBg)
            binding.suggestionsContainer.setBackgroundColor(privateBg)
            window.statusBarColor = privateSurface
            window.navigationBarColor = privateSurface

            binding.btnAntiBlock.setBackgroundResource(R.drawable.bg_badge_private)
            binding.tvAntiBlockStatus.text = if (isCleanIncognitoMode) "CLEAN" else "PRIVATE"
            binding.tvAntiBlockStatus.setTextColor(privateAccent)
            binding.tvTabCount.setTextColor(privateAccent)
            binding.etOmnibox.hint = if (isCleanIncognitoMode) {
                getString(R.string.clean_incognito_hint)
            } else {
                getString(R.string.private_mode_hint)
            }
        } else {
            val surfaceDark = ContextCompat.getColor(this, R.color.surface_dark)
            val bgDark = ContextCompat.getColor(this, R.color.bg_dark)
            val textPrimary = ContextCompat.getColor(this, R.color.text_primary_dark)

            binding.topBar.setBackgroundColor(surfaceDark)
            binding.bottomBar.setBackgroundColor(surfaceDark)
            binding.rootLayout.setBackgroundColor(bgDark)
            binding.suggestionsContainer.setBackgroundColor(bgDark)
            window.statusBarColor = surfaceDark
            window.navigationBarColor = surfaceDark

            updateAntiBlockUi()
            binding.tvTabCount.setTextColor(textPrimary)
            binding.etOmnibox.hint = getString(R.string.search_hint)
        }
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun createWebView(tab: TabModel): WebView {
        val webView = AdenixWebView(this)

        // Ensure full touch responsiveness and hardware rendering
        webView.isFocusable = true
        webView.isFocusableInTouchMode = true
        webView.isClickable = true
        webView.isLongClickable = true

        // Ensure Cookies & Third-Party Cookies are enabled for reCAPTCHA and modern auth
        try {
            val cookieManager = CookieManager.getInstance()
            cookieManager.setAcceptCookie(true)
            cookieManager.setAcceptThirdPartyCookies(webView, true)
        } catch (e: Exception) {
            e.printStackTrace()
        }

        val s = webView.settings
        s.javaScriptEnabled = true
        s.domStorageEnabled = true
        s.databaseEnabled = true
        s.useWideViewPort = true
        s.loadWithOverviewMode = true
        s.builtInZoomControls = true
        s.displayZoomControls = false
        s.setSupportZoom(true)
        s.allowFileAccess = true
        s.allowContentAccess = true
        s.mediaPlaybackRequiresUserGesture = false
        s.mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW
        s.setSupportMultipleWindows(true)
        s.javaScriptCanOpenWindowsAutomatically = true
        s.loadsImagesAutomatically = true

        if (tab.isPrivate) {
            s.cacheMode = WebSettings.LOAD_NO_CACHE
            s.saveFormData = false
            s.savePassword = false
            s.setGeolocationEnabled(false)
        } else {
            s.cacheMode = WebSettings.LOAD_DEFAULT
            s.saveFormData = true
            s.savePassword = true
        }

        // Clean Mobile Chrome User-Agent (strips embedded WebView signatures like "; wv" and "Version/4.0 ")
        // to prevent modern authentication blockers (X/Twitter, Google) from rejecting in-app logins
        val rawUa = s.userAgentString
        var cleanUa = rawUa
            .replace("; wv", "")
            .replace(Regex("Version/[0-9.]+\\s+"), "")
        // Ensure Chrome version is modern (>= 131) so modern apps (ChatGPT, Google, X) don't reject old WebView engines
        val chromeMatch = Regex("Chrome/([0-9]+)").find(cleanUa)
        if (chromeMatch != null) {
            val ver = chromeMatch.groupValues[1].toIntOrNull() ?: 0
            if (ver < 131) {
                cleanUa = cleanUa.replace(Regex("Chrome/[0-9.]+"), "Chrome/131.0.0.0")
            }
        }
        s.userAgentString = cleanUa
        AntiBlockEngine.defaultUserAgent = cleanUa

        // Suppress X-Requested-With header globally across all origins so Adenix Browser
        // behaves as a standard standalone browser rather than an embedded WebView
        try {
            if (WebViewFeature.isFeatureSupported(WebViewFeature.REQUESTED_WITH_HEADER_ALLOW_LIST)) {
                WebSettingsCompat.setRequestedWithHeaderOriginAllowList(s, emptySet())
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }

        // Desktop mode user agent
        if (isDesktopMode) {
            s.userAgentString = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36"
        }

        // Synchronize document-start YouTube & Universal Shields scripts before any navigation starts
        syncAllDocStartScripts(webView)

        // Auto-allow permissions safely (mic, camera, location, notifications)
        webView.webChromeClient = object : WebChromeClient() {
            override fun onConsoleMessage(consoleMessage: ConsoleMessage?): Boolean {
                android.util.Log.d("AdenixConsole", "${consoleMessage?.sourceId()}:${consoleMessage?.lineNumber()} [${consoleMessage?.messageLevel()}] ${consoleMessage?.message()}")
                return true
            }

            override fun onProgressChanged(view: WebView?, newProgress: Int) {
                if (view !== tab.webView || TabManager.getActiveTab()?.id != tab.id) return
                if (newProgress < 100) {
                    binding.progressBar.visibility = View.VISIBLE
                    binding.progressBar.progress = newProgress
                } else {
                    binding.progressBar.visibility = View.GONE
                    binding.swipeRefresh.isRefreshing = false
                }
            }

            override fun onReceivedTitle(view: WebView?, title: String?) {
                if (view !== tab.webView) return
                if (!title.isNullOrEmpty()) {
                    tab.title = title
                    if (!tab.isPrivate && !isCleanIncognitoMode && tab.url.startsWith("http")) {
                        HistoryManager.addHistory(this@MainActivity, title, tab.url, isPrivate = false)
                    }
                    if (!tab.isPrivate && !isCleanIncognitoMode) {
                        TabManager.saveSession(this@MainActivity)
                    }
                }
            }

            override fun onReceivedIcon(view: WebView?, icon: Bitmap?) {
                if (view !== tab.webView) return
                tab.favicon = icon
            }

            override fun onJsAlert(view: WebView?, url: String?, message: String?, result: JsResult?): Boolean {
                if (isFinishing || isDestroyed || TabManager.getActiveTab()?.id != tab.id) {
                    try { result?.cancel() } catch (_: Exception) {}
                    return true
                }
                var resolved = false
                AlertDialog.Builder(this@MainActivity)
                    .setMessage(message)
                    .setPositiveButton("OK") { _, _ ->
                        if (!resolved) {
                            resolved = true
                            try { result?.confirm() } catch (_: Exception) {}
                        }
                    }
                    .setOnCancelListener {
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .setOnDismissListener {
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .show()
                return true
            }

            override fun onJsConfirm(view: WebView?, url: String?, message: String?, result: JsResult?): Boolean {
                if (isFinishing || isDestroyed || TabManager.getActiveTab()?.id != tab.id) {
                    try { result?.cancel() } catch (_: Exception) {}
                    return true
                }
                var resolved = false
                AlertDialog.Builder(this@MainActivity)
                    .setMessage(message)
                    .setPositiveButton("OK") { _, _ ->
                        if (!resolved) {
                            resolved = true
                            try { result?.confirm() } catch (_: Exception) {}
                        }
                    }
                    .setNegativeButton("Batal") { _, _ ->
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .setOnCancelListener {
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .setOnDismissListener {
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .show()
                return true
            }

            override fun onJsPrompt(view: WebView?, url: String?, message: String?, defaultValue: String?, result: JsPromptResult?): Boolean {
                if (isFinishing || isDestroyed || TabManager.getActiveTab()?.id != tab.id) {
                    try { result?.cancel() } catch (_: Exception) {}
                    return true
                }
                var resolved = false
                val input = EditText(this@MainActivity)
                input.setText(defaultValue)
                AlertDialog.Builder(this@MainActivity)
                    .setMessage(message)
                    .setView(input)
                    .setPositiveButton("OK") { _, _ ->
                        if (!resolved) {
                            resolved = true
                            try { result?.confirm(input.text.toString()) } catch (_: Exception) {}
                        }
                    }
                    .setNegativeButton("Batal") { _, _ ->
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .setOnCancelListener {
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .setOnDismissListener {
                        if (!resolved) {
                            resolved = true
                            try { result?.cancel() } catch (_: Exception) {}
                        }
                    }
                    .show()
                return true
            }

            override fun onPermissionRequest(request: PermissionRequest) {
                runOnUiThread {
                    try {
                        val resources = request.resources ?: emptyArray()
                        val neededPerms = mutableListOf<String>()
                        if (resources.contains(PermissionRequest.RESOURCE_VIDEO_CAPTURE) &&
                            ContextCompat.checkSelfPermission(this@MainActivity, Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
                            neededPerms.add(Manifest.permission.CAMERA)
                        }
                        if (resources.contains(PermissionRequest.RESOURCE_AUDIO_CAPTURE) &&
                            ContextCompat.checkSelfPermission(this@MainActivity, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                            neededPerms.add(Manifest.permission.RECORD_AUDIO)
                        }
                        if (neededPerms.isNotEmpty()) {
                            pendingWebPermissionRequest?.let { old ->
                                try { old.deny() } catch (_: Exception) {}
                            }
                            pendingWebPermissionRequest = request
                            mediaPermissionLauncher.launch(neededPerms.toTypedArray())
                        } else {
                            request.grant(resources)
                        }
                    } catch (_: Exception) {
                        try { request.deny() } catch (_: Exception) {}
                    }
                }
            }

            override fun onShowFileChooser(
                webView: WebView?,
                filePathCallback: ValueCallback<Array<Uri>>?,
                fileChooserParams: FileChooserParams?
            ): Boolean {
                if (filePathCallback == null) return false
                try {
                    this@MainActivity.filePathCallback?.onReceiveValue(null)
                } catch (_: Exception) {}
                this@MainActivity.filePathCallback = filePathCallback

                val acceptTypes = fileChooserParams?.acceptTypes
                    ?.flatMap { it.split(",") }
                    ?.map { it.trim().lowercase() }
                    ?.filter { it.isNotEmpty() } ?: emptyList()
                val wantsMediaCapture = fileChooserParams?.isCaptureEnabled == true ||
                    acceptTypes.isEmpty() ||
                    acceptTypes.any { it.contains("image") || it.contains("video") || it == "*/*" }

                if (wantsMediaCapture &&
                    ContextCompat.checkSelfPermission(this@MainActivity, Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
                    pendingFileChooserParams = fileChooserParams
                    mediaPermissionLauncher.launch(arrayOf(Manifest.permission.CAMERA))
                    return true
                }

                launchFileChooserInternal(fileChooserParams)
                return true
            }

            override fun onCreateWindow(
                view: WebView?,
                isDialog: Boolean,
                isUserGesture: Boolean,
                resultMsg: android.os.Message?
            ): Boolean {
                if (resultMsg == null || isFinishing || isDestroyed) return false

                val prefs = ProfileManager.getProfilePrefs(this@MainActivity)
                val allowNewTab = prefs.getBoolean("pref_allow_open_new_tab", true)

                val currentUrl = tab.url.ifBlank { view?.url ?: "" }
                val currentHost = try { Uri.parse(currentUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val lowerCurrentUrl = currentUrl.lowercase()
                val isTwitterOrX = currentHost == "twitter.com" || currentHost.endsWith(".twitter.com") ||
                                   currentHost == "x.com" || currentHost.endsWith(".x.com") ||
                                   currentHost == "t.co"
                val isOAuth = isTwitterOrX || currentHost == "accounts.google.com" || currentHost.endsWith(".accounts.google.com") ||
                              currentHost == "appleid.apple.com" ||
                              currentHost == "auth.openai.com" || currentHost == "auth0.openai.com" ||
                              currentHost == "auth0.com" || currentHost.endsWith(".auth0.com") ||
                              currentHost.contains("login.microsoftonline.") ||
                              (currentHost == "github.com" && lowerCurrentUrl.contains("login")) ||
                              lowerCurrentUrl.contains("oauth")

                val isVideoPage = isStreamingOrVideoHost(currentHost) || (
                    tab.lastMediaUrl != null &&
                    !currentHost.contains("youtube.") && !currentHost.contains("google.") &&
                    !currentHost.contains("facebook.") && !currentHost.contains("instagram.")
                )

                // Block ALL automated popunder windows when no user touch gesture was involved (except OAuth flows)
                if (ShieldsEngine.isEnabled && !isUserGesture && !isOAuth) {
                    ShieldsEngine.onBlock()
                    return false
                }

                val transport = resultMsg.obj as? WebView.WebViewTransport ?: return false

                // 1. Legitimate OAuth & federated identity multi-window flow (OpenAI/ChatGPT, Google, Apple, X)
                // Preserves Chromium window.opener IPC and NEVER navigates popupWebView before handleMessage consumes transport!
                if (isOAuth && allowNewTab) {
                    val newTab = TabManager.createTab(
                        url = "about:blank",
                        isPrivate = tab.isPrivate,
                        parentTabId = tab.id
                    ).apply {
                        isPendingPopupTransport = true
                    }
                    val popupWebView = createWebView(newTab)
                    newTab.webView = popupWebView
                    try {
                        transport.webView = popupWebView
                        resultMsg.sendToTarget()
                    } catch (_: Throwable) {
                        newTab.isPendingPopupTransport = false
                        return false
                    }
                    switchToTab(newTab)
                    Handler(Looper.getMainLooper()).postDelayed({
                        newTab.isPendingPopupTransport = false
                    }, 4000L)
                    return true
                }

                // 2. Intercept ALL other popups in a detached WebView first so we inspect the target URL
                // across both shouldOverrideUrlLoading & onPageStarted before ever opening a new tab!
                val popupWebView = AdenixWebView(this@MainActivity).apply {
                    isActiveForegroundTab = false
                    try {
                        settings.javaScriptEnabled = true
                        settings.domStorageEnabled = true
                    } catch (_: Exception) {}
                }
                var popupHandled = false
                val cleanupHandler = Handler(Looper.getMainLooper())
                val orphanCleanup = Runnable {
                    if (!popupHandled) {
                        popupHandled = true
                        TabManager.destroyWebViewSafely(popupWebView)
                    }
                }
                cleanupHandler.postDelayed(orphanCleanup, if (isVideoPage) 1200L else 3500L)

                fun notifyPopupBlockedQuietly() {
                    ShieldsEngine.onBlock()
                    val now = System.currentTimeMillis()
                    if (!isFinishing && !isDestroyed && (now - lastBlockedPopupToastMs) > 8000L) {
                        lastBlockedPopupToastMs = now
                        Toast.makeText(this@MainActivity, "🛡️ Iklan tab baru diblokir", Toast.LENGTH_SHORT).show()
                    }
                }

                fun processPopupTarget(popupUrl: String): Boolean {
                    if (popupHandled) return true
                    val lower = popupUrl.lowercase()
                    if (lower.isBlank() || lower == "about:blank") return false

                    val popupHost = try { Uri.parse(popupUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                    val isPopupOAuth = popupHost.contains("accounts.google.com") ||
                                       popupHost.contains("appleid.apple.com") ||
                                       popupHost.contains("twitter.com") || popupHost == "x.com" ||
                                       popupHost.endsWith(".x.com") ||
                                       lower.contains("oauth")
                    val isAllowedVideoPopup = isPopupOAuth ||
                        isWhitelistedExternalVideoHost(popupHost) ||
                        isLikelyVideoEmbedOrStreamUrl(popupUrl) ||
                        AntiBlockEngine.isSameBrandHost(currentHost, popupHost) ||
                        isDownloadUrl(popupUrl)
                    val isExternalOnVideoSite = isVideoPage && !isAllowedVideoPopup && popupHost.isNotEmpty() &&
                                                !popupHost.endsWith(currentHost) && !currentHost.endsWith(popupHost)

                    if (ShieldsEngine.isEnabled && !isPopupOAuth && (
                            ShieldsEngine.isAdOrTracker(popupUrl) ||
                            ShieldsEngine.isAffiliateOrAppHijack(popupUrl, currentHost) ||
                            isSuspiciousAdRedirectUrl(popupUrl) ||
                            isExternalOnVideoSite
                        )
                    ) {
                        popupHandled = true
                        cleanupHandler.removeCallbacks(orphanCleanup)
                        runOnUiThread {
                            TabManager.destroyWebViewSafely(popupWebView)
                            notifyPopupBlockedQuietly()
                        }
                        return true
                    }

                    popupHandled = true
                    cleanupHandler.removeCallbacks(orphanCleanup)
                    runOnUiThread {
                        TabManager.destroyWebViewSafely(popupWebView)
                        if (isFinishing || isDestroyed) return@runOnUiThread
                        if (!allowNewTab) {
                            view?.loadUrl(popupUrl)
                        } else {
                            val newTab = TabManager.createTab(popupUrl, isPrivate = tab.isPrivate, parentTabId = tab.id)
                            switchToTab(newTab)
                        }
                    }
                    return true
                }

                popupWebView.webViewClient = object : WebViewClient() {
                    override fun shouldOverrideUrlLoading(v: WebView?, request: WebResourceRequest?): Boolean {
                        val popupUrl = request?.url?.toString() ?: return true
                        return processPopupTarget(popupUrl)
                    }

                    @Suppress("DEPRECATION")
                    override fun shouldOverrideUrlLoading(v: WebView?, url: String?): Boolean {
                        if (url == null) return true
                        return processPopupTarget(url)
                    }

                    override fun onPageStarted(v: WebView?, popupUrl: String?, favicon: Bitmap?) {
                        super.onPageStarted(v, popupUrl, favicon)
                        if (!popupUrl.isNullOrBlank()) {
                            processPopupTarget(popupUrl)
                        }
                    }

                    override fun onReceivedError(v: WebView?, request: WebResourceRequest?, error: WebResourceError?) {
                        if (request?.isForMainFrame == true && !popupHandled) {
                            popupHandled = true
                            cleanupHandler.removeCallbacks(orphanCleanup)
                            TabManager.destroyWebViewSafely(popupWebView)
                        }
                    }

                    override fun onRenderProcessGone(view: WebView?, detail: RenderProcessGoneDetail?): Boolean {
                        popupHandled = true
                        cleanupHandler.removeCallbacks(orphanCleanup)
                        TabManager.destroyWebViewSafely(view)
                        return true
                    }
                }

                transport.webView = popupWebView
                resultMsg.sendToTarget()
                return true
            }

            override fun onCloseWindow(window: WebView?) {
                val tabToClose = TabManager.tabs.find { it.webView == window }
                if (tabToClose != null) {
                    closeTabById(tabToClose.id)
                }
            }

            override fun onShowCustomView(view: View?, callback: CustomViewCallback?) {
                if (isFinishing || isDestroyed || view == null || TabManager.getActiveTab()?.id != tab.id) {
                    try { callback?.onCustomViewHidden() } catch (_: Exception) {}
                    return
                }
                if (customView != null) {
                    try { callback?.onCustomViewHidden() } catch (_: Exception) {}
                    return
                }
                binding.swipeRefresh.isRefreshing = false
                hideOmniboxSuggestions()
                if (binding.tabSwitcherOverlay.visibility == View.VISIBLE) {
                    binding.tabSwitcherOverlay.visibility = View.GONE
                }

                customView = view
                customViewCallback = callback
                originalOrientation = requestedOrientation

                (view.parent as? ViewGroup)?.removeView(view)
                binding.fullscreenVideoHolder.removeAllViews()
                binding.fullscreenVideoHolder.addView(
                    view,
                    FrameLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.MATCH_PARENT
                    )
                )
                binding.fullscreenVideoContainer.visibility = View.VISIBLE
                val activeTab = TabManager.getActiveTab()
                val isYouTube = activeTab?.url?.lowercase()?.let { it.contains("youtube.com") || it.contains("youtu.be") } ?: false
                binding.btnSwitchToCleanPlayer.visibility = if (isYouTube) View.GONE else View.VISIBLE
                binding.topBar.visibility = View.GONE
                binding.bottomBar.visibility = View.GONE
                binding.swipeRefresh.visibility = View.GONE
                binding.layoutFloatingVideoDl.visibility = View.GONE

                view.isFocusable = true
                view.isFocusableInTouchMode = true
                view.requestFocus()

                // Immersive sticky fullscreen mode
                try {
                    WindowCompat.setDecorFitsSystemWindows(window, false)
                    WindowInsetsControllerCompat(window, window.decorView).let { controller ->
                        controller.hide(WindowInsetsCompat.Type.systemBars())
                        controller.systemBarsBehavior =
                            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                    }
                } catch (_: Exception) {}

                requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            }

            override fun onHideCustomView() {
                exitFullscreenVideo()
            }
        }

        // Shields & Anti-Blokir Interceptor
        webView.webViewClient = object : WebViewClient() {
            private fun handleOverrideUrlLoading(view: WebView?, url: String, request: WebResourceRequest? = null): Boolean {
                val currentUrlStr = tab.url.ifBlank { view?.url ?: "" }
                val currentHost = try { Uri.parse(currentUrlStr).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val lowerU = url.lowercase()

                // 1. Block ISP blockpage hijacking (XL Axiata, Telkomsel, Indihome, Kominfo, etc.)
                if (AntiBlockEngine.isIspBlockpageUrl(lowerU)) {
                    val origCandidate = if (currentUrlStr.startsWith("http") && !AntiBlockEngine.isIspBlockpageUrl(currentUrlStr)) {
                        currentUrlStr
                    } else {
                        pendingUserNavigationUrl ?: ""
                    }
                    val origHost = try { Uri.parse(origCandidate).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                    if (origHost.isNotEmpty() &&
                        !AntiBlockEngine.isIspBlockpageUrl(origHost) &&
                        !AntiBlockEngine.isWhitelisted(origHost) &&
                        !AntiBlockEngine.isBlockedHostOrParent(origHost) &&
                        origCandidate.startsWith("http")
                    ) {
                        AntiBlockEngine.markHostBlocked(origHost)
                        view?.post { view.loadUrl(origCandidate) }
                    }
                    return true
                }

                // 2. Block ad network & affiliate/shopping/tracking redirect navigations across ALL schemes (https, intent, etc.)
                if (ShieldsEngine.isEnabled && (
                        ShieldsEngine.isAdOrTracker(url) ||
                        ShieldsEngine.isAffiliateOrAppHijack(url, currentHost)
                    )
                ) {
                    android.util.Log.d("AdenixNav", "Blocked ad/tracker nav url=$url from=$currentUrlStr")
                    runOnUiThread {
                        Toast.makeText(this@MainActivity, "🛡️ Pengalihan iklan diblokir", Toast.LENGTH_SHORT).show()
                    }
                    return true
                }

                // 3. On streaming/video pages, block ANY unexpected cross-origin ad redirect (HTTP 302, script window.location, body clickjack)
                val targetHost = try { Uri.parse(url).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val currentPath = try { Uri.parse(currentUrlStr).path ?: "" } catch (_: Exception) { "" }
                val targetPath = try { Uri.parse(url).path ?: "" } catch (_: Exception) { "" }
                val isSameEmbedCodeMirror = targetPath.startsWith("/e/") && targetPath.length > 4 && targetPath == currentPath
                val isSearchEngineHost = currentHost == "google.com" || currentHost.endsWith(".google.com") ||
                    currentHost.contains(".google.co.") || currentHost.contains("duckduckgo.com") ||
                    currentHost == "bing.com" || currentHost.endsWith(".bing.com") ||
                    currentHost == "yandex.com" || currentHost.endsWith(".yandex.com") ||
                    currentHost == "yandex.ru" || currentHost.endsWith(".yandex.ru") ||
                    currentHost.endsWith(".yahoo.com")
                val isStreamingHost = !isSearchEngineHost && isStreamingOrVideoHost(currentHost)
                val isVideoPage = isStreamingHost
                val isSameSite = currentHost.isNotEmpty() && targetHost.isNotEmpty() && (
                    targetHost == currentHost || targetHost.endsWith(".$currentHost") || currentHost.endsWith(".$targetHost") ||
                    AntiBlockEngine.isSameBrandHost(currentHost, targetHost)
                )
                val isAuthOrCheckoutPath = lowerU.contains("oauth") || lowerU.contains("login") ||
                    lowerU.contains("signin") || lowerU.contains("/auth") || lowerU.contains("/sso") ||
                    lowerU.contains("saml") || lowerU.contains("openid") || lowerU.contains("accounts.") ||
                    lowerU.contains("checkout") || lowerU.contains("payment")
                val hasUserGesture = request?.hasGesture() == true
                val isApprovedClick = (lastApprovedExternalNavUrl == url && (System.currentTimeMillis() - lastApprovedExternalNavMs) < 3000L) ||
                    (hasUserGesture && !ShieldsEngine.isAdOrTracker(url) && !ShieldsEngine.isAffiliateOrAppHijack(url, currentHost) && !isSuspiciousAdRedirectUrl(url))
                val isMainFrame = request?.isForMainFrame ?: true
                if (ShieldsEngine.isEnabled && isVideoPage && (url.startsWith("http://") || url.startsWith("https://"))) {
                    val isServerRedirect = Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && request?.isRedirect == true
                    val isLikelyEmbedOrStreamUrl = isLikelyVideoEmbedOrStreamUrl(url) ||
                        (isServerRedirect && targetPath.isNotEmpty() && targetPath != "/")
                    if (isMainFrame && targetHost.isNotEmpty() && !isSameSite && !isSameEmbedCodeMirror &&
                        !isWhitelistedExternalVideoHost(targetHost) && !isLikelyEmbedOrStreamUrl &&
                        !isDownloadUrl(url) && !isApprovedClick && !isAuthOrCheckoutPath
                    ) {
                        android.util.Log.d("AdenixNav", "Blocked cross-origin video nav url=$url from=$currentUrlStr")
                        ShieldsEngine.onBlock()
                        runOnUiThread {
                            val now = System.currentTimeMillis()
                            if (!isFinishing && !isDestroyed && (now - lastBlockedPopupToastMs) > 8000L) {
                                lastBlockedPopupToastMs = now
                                Toast.makeText(this@MainActivity, "🛡️ Pengalihan iklan diblokir", Toast.LENGTH_SHORT).show()
                            }
                        }
                        return true
                    }
                    // For subframes (embedded video players on any host), only block genuine ad/gambling/tracker subframes;
                    // NEVER kill legitimate third-party video embeds simply for missing from the static whitelist.
                    if (!isMainFrame && targetHost.isNotEmpty() && !isSameSite) {
                        val isExplicitSubframeAd = ShieldsEngine.isAdOrTracker(url) ||
                            ShieldsEngine.isAffiliateOrAppHijack(url, currentHost) ||
                            lowerU.contains("slot88") || lowerU.contains("gacor") ||
                            lowerU.contains("judionline") || lowerU.contains("maxwin") ||
                            lowerU.contains("popads") || lowerU.contains("popcash") ||
                            lowerU.contains("adsterra") || lowerU.contains("ragtagscanella") ||
                            lowerU.contains("famulusgirshes")
                        if (isExplicitSubframeAd) {
                            ShieldsEngine.onBlock()
                            return true
                        }
                    }
                }

                // 4. Direct downloadable file extensions
                if (isDownloadUrl(url)) {
                    val ua = view?.settings?.userAgentString ?: AntiBlockEngine.defaultUserAgent
                    DownloadManagerHelper.download(this@MainActivity, url, ua, null, null, currentUrlStr)
                    return true
                }

                // 5. Block unauthorized external app hijacking (Shopee, Lazada, Tokopedia, Flipkart, Play Store ads)
                if (!ShieldsEngine.isGoogleOfficialIntent(url, currentHost) && (
                        url.startsWith("intent://") || url.startsWith("market://") ||
                        url.startsWith("shopee://") || url.startsWith("lazada://") ||
                        url.startsWith("tokopedia://") || url.startsWith("flipkart://")
                    )
                ) {
                    if (ShieldsEngine.isEnabled) {
                        runOnUiThread {
                            Toast.makeText(this@MainActivity, "🛡️ Pengalihan ke aplikasi iklan diblokir", Toast.LENGTH_SHORT).show()
                        }
                        return true
                    }
                }

                // 6. Check standard web schemes vs custom application URI schemes
                val uri = try { Uri.parse(url) } catch (_: Exception) { null }
                val scheme = uri?.scheme?.lowercase() ?: ""
                val isStandardWeb = scheme == "http" || scheme == "https" || scheme == "file" ||
                                    scheme == "about" || scheme == "data" || scheme == "blob" || scheme == "javascript"

                if (!isStandardWeb && scheme.isNotEmpty()) {
                    // Custom URI scheme or Intent (bstar://, bilibili://, whatsapp://, tel:, intent://, etc.)
                    var parsedIntent: Intent? = null
                    try {
                        parsedIntent = if (url.startsWith("intent://")) {
                            Intent.parseUri(url, Intent.URI_INTENT_SCHEME)
                        } else {
                            Intent(Intent.ACTION_VIEW, Uri.parse(url))
                        }
                        parsedIntent.addCategory(Intent.CATEGORY_BROWSABLE)
                        parsedIntent.component = null
                        parsedIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)

                        startActivity(parsedIntent)
                        if (view != null && (view.url?.contains("search.app.goo.gl") == true || currentHost == "search.app.goo.gl")) {
                            view.post { if (view.canGoBack()) view.goBack() }
                        }
                        return true
                    } catch (_: Exception) {
                        val fallbackUrl = try { parsedIntent?.getStringExtra("browser_fallback_url") } catch (_: Exception) { null }
                        if (!fallbackUrl.isNullOrEmpty() && (fallbackUrl.startsWith("http://") || fallbackUrl.startsWith("https://"))) {
                            view?.loadUrl(fallbackUrl)
                        }
                        return true
                    }
                }
                return false
            }

            override fun shouldOverrideUrlLoading(view: WebView?, request: WebResourceRequest?): Boolean {
                val url = request?.url?.toString() ?: return false
                return handleOverrideUrlLoading(view, url, request)
            }

            @Suppress("DEPRECATION")
            override fun shouldOverrideUrlLoading(view: WebView?, url: String?): Boolean {
                if (url == null) return false
                return handleOverrideUrlLoading(view, url, null)
            }

            override fun onReceivedSslError(view: WebView?, handler: SslErrorHandler?, error: SslError?) {
                val errUrl = error?.url ?: ""
                val host = try { Uri.parse(errUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val primaryErr = error?.primaryError ?: -1
                val looksLikeDnsHijack = primaryErr == android.net.http.SslError.SSL_IDMISMATCH ||
                    primaryErr == android.net.http.SslError.SSL_UNTRUSTED
                if (looksLikeDnsHijack && host.isNotEmpty() && host.contains(".") &&
                    !AntiBlockEngine.isWhitelisted(host) &&
                    !AntiBlockEngine.isBlockedHostOrParent(host) &&
                    !host.matches(Regex("^\\d+\\.\\d+\\.\\d+\\.\\d+$"))
                ) {
                    AntiBlockEngine.markHostBlocked(host)
                    handler?.cancel()
                    view?.post {
                        val cur = view.url ?: ""
                        val sameTopPage = cur.isBlank() || cur.equals(errUrl, ignoreCase = true) || cur.startsWith("about:")
                        if (sameTopPage && errUrl.startsWith("http")) {
                            view.loadUrl(errUrl)
                        } else if (errUrl.equals(cur, ignoreCase = true)) {
                            view.reload()
                        }
                    }
                    return
                }
                // Prevent blank screen on self-signed certs, router configs, intranet, and missing intermediate certs
                handler?.proceed()
            }

            override fun onReceivedError(view: WebView?, request: WebResourceRequest?, error: WebResourceError?) {
                if (view !== tab.webView) return
                val isActive = TabManager.getActiveTab()?.id == tab.id
                if (isActive) binding.swipeRefresh.isRefreshing = false
                val reqUrl = request?.url?.toString() ?: ""
                val host = request?.url?.host?.lowercase() ?: ""
                val isMainFrame = request?.isForMainFrame == true
                val errCode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) error?.errorCode ?: -1 else -1
                val errDesc = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) error?.description?.toString() ?: "" else ""
                val isNetworkBlockOrDnsErr = errCode == ERROR_HOST_LOOKUP || errCode == ERROR_CONNECT ||
                    errCode == ERROR_TIMEOUT || errCode == ERROR_FAILED_SSL_HANDSHAKE || errCode == ERROR_IO
                if (host.isNotEmpty() && !AntiBlockEngine.isWhitelisted(host) && !ShieldsEngine.isAdOrTracker(reqUrl) &&
                    errCode != ERROR_BAD_URL && errCode != ERROR_UNSUPPORTED_SCHEME) {
                    val alreadyMarked = AntiBlockEngine.isBlockedHostOrParent(host)
                    if (isMainFrame && isNetworkBlockOrDnsErr && !alreadyMarked && AntiBlockEngine.isEnabled) {
                        AntiBlockEngine.markHostBlocked(host)
                        view?.post {
                            val cur = view.url ?: ""
                            if (reqUrl.startsWith("http") && !cur.equals(reqUrl, ignoreCase = true)) {
                                view.loadUrl(reqUrl)
                            } else {
                                view.reload()
                            }
                        }
                        return
                    }
                    // ISP DNS sinkholes / DPI drops surface as TIMEOUT / CONNECT / HOST_LOOKUP / SSL_HANDSHAKE / IO;
                    // probe via DoH once and auto-bypass if reachable, otherwise show the error page cleanly.
                    if (!alreadyMarked &&
                        (errCode == ERROR_TIMEOUT || errCode == ERROR_CONNECT || errCode == ERROR_HOST_LOOKUP ||
                         errCode == ERROR_FAILED_SSL_HANDSHAKE || errCode == ERROR_IO) &&
                        autoDohProbedHosts.add(host)
                    ) {
                        bgExecutor.execute {
                            val dohIps = try { AntiBlockEngine.resolveViaDirectDoH(host) } catch (_: Exception) { null }
                            val sysIps = try { java.net.InetAddress.getAllByName(host).mapNotNull { it.hostAddress } } catch (_: Exception) { emptyList() }
                            val sysSinkholed = sysIps.isEmpty() || sysIps.any { AntiBlockEngine.isIspSinkhole(it) }
                            val shouldBypass = !dohIps.isNullOrEmpty() &&
                                (sysSinkholed || errCode == ERROR_TIMEOUT || errCode == ERROR_CONNECT || errCode == ERROR_FAILED_SSL_HANDSHAKE || errCode == ERROR_IO)
                            runOnUiThread {
                                if (isFinishing || isDestroyed || tab.webView !== view) return@runOnUiThread
                                if (shouldBypass) {
                                    AntiBlockEngine.markHostBlocked(host)
                                    // Reload only when main frame failed; subresource failures shouldn't loop-reload healthy pages (e.g. ChatGPT)
                                    if (isMainFrame) {
                                        val cur = view?.url ?: ""
                                        if (reqUrl.startsWith("http") && !cur.equals(reqUrl, ignoreCase = true)) {
                                            view?.loadUrl(reqUrl)
                                        } else {
                                            view?.reload()
                                        }
                                    }
                                } else if (isMainFrame && reqUrl.startsWith("http")) {
                                    showModernErrorPage(view, reqUrl, errCode, errDesc)
                                }
                            }
                        }
                        if (isMainFrame) return
                    }
                }
                if (isMainFrame && reqUrl.startsWith("http")) {
                    showModernErrorPage(view, reqUrl, errCode, errDesc)
                    return
                }
                super.onReceivedError(view, request, error)
            }

            @Suppress("DEPRECATION")
            override fun onReceivedError(view: WebView?, errorCode: Int, description: String?, failingUrl: String?) {
                if (view !== tab.webView) return
                if (TabManager.getActiveTab()?.id == tab.id) binding.swipeRefresh.isRefreshing = false
                val reqUrl = failingUrl ?: ""
                val host = try { Uri.parse(reqUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val isNetworkBlockOrDnsErr = errorCode == ERROR_HOST_LOOKUP || errorCode == ERROR_CONNECT ||
                    errorCode == ERROR_TIMEOUT || errorCode == ERROR_FAILED_SSL_HANDSHAKE || errorCode == ERROR_IO
                if (host.isNotEmpty() && AntiBlockEngine.isEnabled && isNetworkBlockOrDnsErr && !AntiBlockEngine.isWhitelisted(host)) {
                    if (!AntiBlockEngine.isBlockedHostOrParent(host)) {
                        AntiBlockEngine.markHostBlocked(host)
                        view?.post {
                            val cur = view.url ?: ""
                            if (reqUrl.startsWith("http") && !cur.equals(reqUrl, ignoreCase = true)) {
                                view.loadUrl(reqUrl)
                            } else {
                                view.reload()
                            }
                        }
                        return
                    }
                }
                if (reqUrl.startsWith("http")) {
                    showModernErrorPage(view, reqUrl, errorCode, description ?: "")
                    return
                }
                super.onReceivedError(view, errorCode, description, failingUrl)
            }

            override fun onPageStarted(view: WebView?, url: String?, favicon: Bitmap?) {
                if (view !== tab.webView) return
                if (!url.isNullOrBlank() && !url.equals("about:blank", ignoreCase = true)) {
                    tab.isPendingPopupTransport = false
                }
                val isActive = TabManager.getActiveTab()?.id == tab.id
                url?.let {
                    if (it == "about:blank" && tab.url.isNotBlank() && tab.url != "about:blank") {
                        return@let
                    }
                    val prevBase = tab.url.substringBefore("#")
                    val nextBase = it.substringBefore("#")
                    if (prevBase.isNotBlank() && prevBase != nextBase) {
                        tab.lastMediaUrl = null
                    }
                    tab.url = it
                    if (isActive && !binding.etOmnibox.hasFocus()) {
                        updateOmnibox(it)
                    }
                }
                if (isActive) {
                    updateNavButtons()
                    updateFloatingDownloadButton()
                    updateBookmarkButtonState()
                }
                view?.let {
                    injectAdDefuserScript(it)
                    injectYouTubeAdBlocker(it, url)
                    injectBackgroundPlaybackScript(it, url)
                    injectFullscreenHelperScript(it)
                    injectMediaSnifferScript(it)
                }
            }

            override fun onPageFinished(view: WebView?, url: String?) {
                if (view !== tab.webView) return
                val isActive = TabManager.getActiveTab()?.id == tab.id
                if (isActive) {
                    binding.swipeRefresh.isRefreshing = false
                    updateNavButtons()
                    updateFloatingDownloadButton()
                    updateBookmarkButtonState()
                }
                view?.let {
                    injectAdDefuserScript(it)
                    injectYouTubeAdBlocker(it, url)
                    injectBackgroundPlaybackScript(it, url)
                    injectFullscreenHelperScript(it)
                    injectMediaSnifferScript(it)
                }
                if (isActive) {
                    try {
                        val count = ShieldsEngine.blockedCount.get()
                        if (count > 0) {
                            binding.tvShieldsCount.visibility = View.VISIBLE
                            binding.tvShieldsCount.text = count.toString()
                        }
                    } catch (_: Exception) {}
                }

                // Auto-detect ISP HTTP-200 blockpage (e.g. Internet Positif / TrustPositif) and reload via DoH
                val finHost = try { Uri.parse(url ?: "").host?.lowercase() ?: "" } catch (_: Exception) { "" }
                val finTitle = (view?.title ?: "").lowercase()
                if (finHost.isNotEmpty() && !AntiBlockEngine.isWhitelisted(finHost) && !AntiBlockEngine.isBlockedHostOrParent(finHost) &&
                    (finTitle.contains("internet positif") || finTitle.contains("internet sehat") ||
                     finTitle.contains("trustpositif") || finTitle.contains("situs diblokir") ||
                     finTitle.contains("kominfo") || finTitle.contains("aduankonten") ||
                     finTitle.contains("uzone") || finTitle.contains("mercusuar")) &&
                    autoDohProbedHosts.add(finHost)
                ) {
                    AntiBlockEngine.markHostBlocked(finHost)
                    view?.post { view.reload() }
                    return
                }

                // Save to History (strictly for normal tabs, NEVER for incognito/private mode)
                if (!tab.isPrivate && !isCleanIncognitoMode && !url.isNullOrBlank() && (url.startsWith("http://") || url.startsWith("https://"))) {
                    val pageTitle = view?.title?.ifBlank { tab.title } ?: tab.title
                    HistoryManager.addHistory(this@MainActivity, pageTitle, url, isPrivate = false)
                }

                // Capture live thumbnail snapshot after page rendering settles
                view?.postDelayed({
                    if (TabManager.getActiveTab()?.id == tab.id && tab.webView === view) {
                        captureCurrentTabThumbnail()
                    }
                }, 600)
            }

            override fun doUpdateVisitedHistory(view: WebView?, url: String?, isReload: Boolean) {
                super.doUpdateVisitedHistory(view, url, isReload)
                if (view !== tab.webView) return
                if (!url.isNullOrBlank() && !url.equals("about:blank", ignoreCase = true)) {
                    tab.isPendingPopupTransport = false
                }
                val isActive = TabManager.getActiveTab()?.id == tab.id
                if (!url.isNullOrBlank()) {
                    if (url == "about:blank" && tab.url.isNotBlank() && tab.url != "about:blank") {
                        return
                    }
                    val prevBase = tab.url.substringBefore("#")
                    val nextBase = url.substringBefore("#")
                    if (!isReload && prevBase.isNotBlank() && prevBase != nextBase) {
                        tab.lastMediaUrl = null
                        synchronized(tabCapturedMedia) {
                            tabCapturedMedia[tab]?.clear()
                        }
                    }
                    tab.url = url
                    val newYtId = VideoDownloadHelper.extractYouTubeId(url)
                    if (newYtId.isNotBlank() && tab.youtubePoTokenVideoId != null && tab.youtubePoTokenVideoId != newYtId) {
                        tab.youtubePoToken = null
                        tab.youtubePoTokenVideoId = null
                    }
                    val pageTitle = view?.title?.ifBlank { tab.title } ?: tab.title
                    tab.title = pageTitle
                    if (!tab.isPrivate && !isCleanIncognitoMode) {
                        TabManager.saveSession(this@MainActivity)
                    }
                    if (isActive) {
                        if (!binding.etOmnibox.hasFocus()) {
                            updateOmnibox(url)
                        }
                        updateNavButtons()
                        updateFloatingDownloadButton()
                        updateBookmarkButtonState()
                    }
                    view?.let {
                        injectYouTubeAdBlocker(it, url)
                        injectBackgroundPlaybackScript(it, url)
                        injectMediaSnifferScript(it)
                    }
                    if (!tab.isPrivate && !isCleanIncognitoMode && (url.startsWith("http://") || url.startsWith("https://"))) {
                        HistoryManager.addHistory(this@MainActivity, pageTitle, url, isPrivate = false)
                    }
                }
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

                    // Spoof Cloudflare trace so video hosts (provider-removed, etc.) never trigger false VPN/WARP detections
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
                            ByteArrayInputStream(mockTrace.toByteArray(Charsets.UTF_8))
                        )
                    }

                    // Build clean ad-free HTML5/HLS embed player response for upgraded third-party video iframes
                    fun buildCleanEmbedHtmlResponse(streamUrl: String, posterUrl: String?): WebResourceResponse {
                        AntiBlockEngine.markMediaProxyHost(streamUrl)
                        if (tab.url.startsWith("http")) {
                            VideoResolverHelper.registerStreamReferer(streamUrl, tab.url)
                        }
                        tab.lastMediaUrl = streamUrl
                        synchronized(tabCapturedMedia) {
                            val set = tabCapturedMedia.getOrPut(tab) { LinkedHashSet() }
                            if (set.size > 16) set.clear()
                            set.add(streamUrl)
                        }
                        runOnUiThread {
                            if (TabManager.getActiveTab()?.id == tab.id) {
                                updateFloatingDownloadButton()
                            }
                        }
                        val safeSrc = streamUrl.replace("\"", "&quot;").replace("'", "&#39;")
                        val safePoster = (posterUrl ?: "").replace("\"", "&quot;").replace("'", "&#39;")
                        val posterAttr = if (safePoster.startsWith("http")) " poster=\"$safePoster\"" else ""
                        val cleanPlayerHtml = """
                            <!DOCTYPE html>
                            <html>
                            <head>
                                <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
                                <style>
                                    html, body { margin:0; padding:0; width:100%; height:100%; background:#000; overflow:hidden; }
                                    video { width:100%; height:100%; object-fit:contain; background:#000; display:block; }
                                </style>
                                <script src="https://cdn.jsdelivr.net/npm/hls.js@latest"></script>
                                <script>if(!window.Hls){document.write('<script src="https://cdnjs.cloudflare.com/ajax/libs/hls.js/1.5.15/hls.min.js"><\/script>');}</script>
                            </head>
                            <body>
                                <video id="v" controls playsinline webkit-playsinline preload="metadata"$posterAttr></video>
                                <script>
                                    (function() {
                                        var v = document.getElementById('v');
                                        var src = '$safeSrc';
                                        function useNative() {
                                            if (v.src !== src) {
                                                v.src = src;
                                            }
                                        }
                                        if (src.indexOf('.m3u8') !== -1 && window.Hls && Hls.isSupported()) {
                                            var hls = new Hls({ enableWorker: true });
                                            var retries = 0;
                                            hls.loadSource(src);
                                            hls.attachMedia(v);
                                            hls.on(Hls.Events.ERROR, function(ev, data) {
                                                if (!data || !data.fatal) return;
                                                if (retries < 2) {
                                                    retries++;
                                                    if (data.type === Hls.ErrorTypes.NETWORK_ERROR) { hls.startLoad(); return; }
                                                    if (data.type === Hls.ErrorTypes.MEDIA_ERROR) { hls.recoverMediaError(); return; }
                                                }
                                                try { hls.destroy(); } catch(_) {}
                                                useNative();
                                            });
                                        } else {
                                            useNative();
                                        }
                                    })();
                                </script>
                            </body>
                            </html>
                        """.trimIndent()
                        return WebResourceResponse(
                            "text/html",
                            "UTF-8",
                            200,
                            "OK",
                            mapOf("Cache-Control" to "no-store"),
                            ByteArrayInputStream(cleanPlayerHtml.toByteArray(Charsets.UTF_8))
                        )
                    }

                    // Upgrade provider-removed embed iframes directly to a clean, ad-free HTML5 HLS player (bypasses POST /dl redirect & anti-adblock)
                    if (method.equals("GET", ignoreCase = true) &&
                        (lowerUrl.contains("provider-removed.to/e/") || lowerUrl.contains("provider-removed.com/e/"))) {
                        val directHls = VideoResolverHelper.resolveProviderFSync(targetUrl, tab.url, AntiBlockEngine.defaultUserAgent)
                        if (!directHls.isNullOrBlank()) {
                            return buildCleanEmbedHtmlResponse(directHls, null)
                        }
                    }

                    // Upgrade provider-removed (provider-removed.id / rotated mirrors) and provider-removed embed iframes into clean ad-free HLS player
                    val isNonAssetSubframe = !isForMainFrame && method.equals("GET", ignoreCase = true) &&
                        !lowerUrl.contains("/api/") && !lowerUrl.contains("/assets/") &&
                        !lowerUrl.contains("/player/") && !lowerUrl.contains("/js/") &&
                        !lowerUrl.endsWith(".js") && !lowerUrl.endsWith(".css") && !lowerUrl.endsWith(".png") &&
                        !lowerUrl.endsWith(".jpg") && !lowerUrl.endsWith(".jpeg") && !lowerUrl.endsWith(".webp") &&
                        !lowerUrl.endsWith(".svg") && !lowerUrl.endsWith(".woff2") && !lowerUrl.endsWith(".json")
                    if (isNonAssetSubframe && VideoResolverHelper.isProviderAHost(targetUrl)) {
                        val directHls = VideoResolverHelper.resolveProviderASync(targetUrl, tab.url, AntiBlockEngine.defaultUserAgent)
                        if (!directHls.isNullOrBlank()) {
                            return buildCleanEmbedHtmlResponse(directHls, VideoResolverHelper.getCachedPosterUrl(targetUrl))
                        }
                    }
                    if (isNonAssetSubframe && (lowerUrl.contains("provider-removed.to/e/") || lowerUrl.contains("provider-removed.so/e/") || lowerUrl.contains("provider-removed.com/e/"))) {
                        val directHls = VideoResolverHelper.resolveProviderGApiStream(targetUrl, AntiBlockEngine.defaultUserAgent)
                        if (!directHls.isNullOrBlank()) {
                            return buildCleanEmbedHtmlResponse(directHls, null)
                        }
                    }
                    if (isNonAssetSubframe && VideoResolverHelper.isProviderBEmbed(targetUrl)) {
                        val directStream = VideoResolverHelper.resolveProviderBSync(targetUrl, tab.url, AntiBlockEngine.defaultUserAgent)
                        if (!directStream.isNullOrBlank()) {
                            return buildCleanEmbedHtmlResponse(directStream, VideoResolverHelper.getCachedPosterUrl(targetUrl))
                        }
                    }
                    if (isNonAssetSubframe && VideoResolverHelper.isProviderDEmbedUrl(targetUrl)) {
                        val directStream = VideoResolverHelper.resolveProviderDEmbedSync(targetUrl, tab.url, AntiBlockEngine.defaultUserAgent)
                        if (!directStream.isNullOrBlank()) {
                            return buildCleanEmbedHtmlResponse(directStream, VideoResolverHelper.getCachedPosterUrl(targetUrl))
                        }
                    }

                    // 1. Adenix Shields Adblocker (NEVER block main-frame as 0-byte empty text/plain -> blank screen)
                    val tabUrl = tab.url
                    val currentHost = try { Uri.parse(tabUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                    val reqPathOnly = try { Uri.parse(targetUrl).path?.lowercase() ?: "" } catch (_: Exception) { "" }
                    val isProviderBAdInjector = lowerUrl.contains("provider-removed.") &&
                        (reqPathOnly == "/embed" || reqPathOnly == "/embed/")
                    val isProviderCHost = lowerUrl.contains("provider-removed.com/")
                    if (!isForMainFrame && isProviderCHost && ShieldsEngine.isEnabled) {
                        if (reqPathOnly.startsWith("/xhr/vast")) {
                            val emptyVast = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><VAST version=\"3.0\"/>"
                            return WebResourceResponse(
                                "application/xml",
                                "UTF-8",
                                200,
                                "OK",
                                mapOf("Access-Control-Allow-Origin" to "*", "Cache-Control" to "no-store"),
                                ByteArrayInputStream(emptyVast.toByteArray(Charsets.UTF_8))
                            )
                        }
                        if (reqPathOnly.startsWith("/dot/") || reqPathOnly.startsWith("/getape") || reqPathOnly.startsWith("/prepop")) {
                            return WebResourceResponse("text/plain", "UTF-8", ByteArrayInputStream(ByteArray(0)))
                        }
                        if (method.equals("GET", ignoreCase = true) && reqPathOnly.startsWith("/xhr/video/")) {
                            try {
                                val cookieHdr = try { CookieManager.getInstance().getCookie(targetUrl) } catch (_: Exception) { null }
                                val xhrReq = okhttp3.Request.Builder()
                                    .url(targetUrl)
                                    .header("User-Agent", requestHeaders?.entries?.firstOrNull { it.key.equals("user-agent", true) }?.value ?: AntiBlockEngine.defaultUserAgent ?: "Mozilla/5.0")
                                    .header("Referer", requestHeaders?.entries?.firstOrNull { it.key.equals("referer", true) }?.value ?: tabUrl)
                                    .header("X-Requested-With", "XMLHttpRequest")
                                    .header("Accept", "application/json, text/javascript, */*; q=0.01")
                                    .apply { if (!cookieHdr.isNullOrBlank()) header("Cookie", cookieHdr) }
                                    .build()
                                val rawJson = AntiBlockEngine.getClient().newCall(xhrReq).execute().use { resp ->
                                    if (resp.isSuccessful) resp.body?.string() ?: "" else ""
                                }
                                if (rawJson.isNotBlank()) {
                                    val jsonObj = JSONObject(rawJson)
                                    jsonObj.optJSONObject("inplayer")?.let { inp ->
                                        inp.optJSONObject("desktop")?.put("active", false)
                                        inp.optJSONObject("mobile")?.put("active", false)
                                    }
                                    jsonObj.optJSONObject("inplayerLink")?.put("active", false)
                                    jsonObj.optJSONObject("vast")?.let { vObj ->
                                        vObj.put("active", false)
                                        vObj.optJSONObject("postroll")?.put("active", false)
                                    }
                                    val cleanJson = jsonObj.toString()
                                    VideoResolverHelper.extractBestProviderCStreamFromJson(cleanJson, "https://media-host.example/")?.let { bestUrl ->
                                        tab.lastMediaUrl = bestUrl
                                        synchronized(tabCapturedMedia) {
                                            val set = tabCapturedMedia.getOrPut(tab) { LinkedHashSet() }
                                            if (set.size > 16) set.clear()
                                            set.add(bestUrl)
                                        }
                                        runOnUiThread {
                                            if (TabManager.getActiveTab()?.id == tab.id) {
                                                updateFloatingDownloadButton()
                                            }
                                        }
                                    }
                                    return WebResourceResponse(
                                        "application/json",
                                        "UTF-8",
                                        200,
                                        "OK",
                                        mapOf(
                                            "Access-Control-Allow-Origin" to "*",
                                            "Cache-Control" to "no-store"
                                        ),
                                        ByteArrayInputStream(cleanJson.toByteArray(Charsets.UTF_8))
                                    )
                                }
                            } catch (_: Exception) {}
                        }
                    }
                    if (!isForMainFrame && (
                            isProviderBAdInjector ||
                            lowerUrl.contains("/static/admanager") ||
                            lowerUrl.contains("/aclck") ||
                            lowerUrl.contains("ragtagscanella") ||
                            lowerUrl.contains("famulusgirshes") ||
                            ShieldsEngine.isAdOrTracker(targetUrl) ||
                            ShieldsEngine.isAffiliateOrAppHijack(targetUrl, currentHost)
                        )
                    ) {
                        val isYtJsonEndpoint = lowerUrl.contains("youtube.com/") && (
                            lowerUrl.contains("/youtubei/v1/player/ad_break") ||
                            lowerUrl.contains("/get_midroll_info") ||
                            lowerUrl.contains("/api/stats/ads") ||
                            lowerUrl.contains("/ptracking") ||
                            lowerUrl.contains("/ad_status")
                        )
                        if (isYtJsonEndpoint || lowerUrl.endsWith(".json") || lowerUrl.contains(".json?")) {
                            return WebResourceResponse(
                                "application/json",
                                "UTF-8",
                                200,
                                "OK",
                                mapOf("Access-Control-Allow-Origin" to "*"),
                                ByteArrayInputStream("{}".toByteArray(Charsets.UTF_8))
                            )
                        }
                        if (lowerUrl.contains("vast") || reqPathOnly.endsWith(".xml")) {
                            val emptyVast = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><VAST version=\"3.0\"/>"
                            return WebResourceResponse(
                                "application/xml",
                                "UTF-8",
                                200,
                                "OK",
                                mapOf("Access-Control-Allow-Origin" to "*", "Cache-Control" to "no-store"),
                                ByteArrayInputStream(emptyVast.toByteArray(Charsets.UTF_8))
                            )
                        }
                        if (reqPathOnly.endsWith(".js")) {
                            val jsStub = if (lowerUrl.contains("adsbygoogle")) {
                                "window.adsbygoogle=window.adsbygoogle||[];window.adsbygoogle.loaded=true;"
                            } else {
                                "/* blocked */"
                            }
                            return WebResourceResponse(
                                "application/javascript",
                                "UTF-8",
                                200,
                                "OK",
                                mapOf("Access-Control-Allow-Origin" to "*"),
                                ByteArrayInputStream(jsStub.toByteArray(Charsets.UTF_8))
                            )
                        }
                        return WebResourceResponse("text/plain", "UTF-8", ByteArrayInputStream(ByteArray(0)))
                    }

                    // 2. Capture live YouTube PO Token (pot) from videoplayback requests for HD downloads
                    if (lowerUrl.contains("googlevideo.com/videoplayback")) {
                        try {
                            val pot = Uri.parse(targetUrl).getQueryParameter("pot")
                            if (!pot.isNullOrBlank()) {
                                val ytId = VideoDownloadHelper.extractYouTubeId(tabUrl)
                                tab.youtubePoToken = pot
                                if (ytId.isNotBlank()) tab.youtubePoTokenVideoId = ytId
                            }
                        } catch (_: Exception) {}
                    }

                    // 3. High-Precision Media Stream Sniffing (Native Clean Player & Downloader)
                    val isRangeStream = requestHeaders?.any { (k, v) ->
                        k.equals("range", ignoreCase = true) && v.startsWith("bytes=", ignoreCase = true)
                    } == true
                    val isStatic = lowerUrl.endsWith(".js") || lowerUrl.endsWith(".css") ||
                                   lowerUrl.endsWith(".png") || lowerUrl.endsWith(".jpg") ||
                                   lowerUrl.endsWith(".jpeg") || lowerUrl.endsWith(".gif") ||
                                   lowerUrl.endsWith(".svg") || lowerUrl.endsWith(".woff") ||
                                   lowerUrl.endsWith(".woff2") || lowerUrl.endsWith(".json")
                    val isYouTubeSabrChunk = lowerUrl.contains("googlevideo.com/videoplayback") &&
                                             (lowerUrl.contains("ump=1") || lowerUrl.contains("srfvp=1"))

                    val acceptHeader = requestHeaders?.entries?.firstOrNull { it.key.equals("accept", ignoreCase = true) }?.value?.lowercase() ?: ""
                    val isMainFrameHtmlDoc = isForMainFrame && acceptHeader.contains("text/html") && !isRangeStream
                    if (!isMainFrameHtmlDoc && !lowerUrl.contains("/pagead/") && !lowerUrl.contains("googleads") &&
                        !isYouTubeSabrChunk && !VideoResolverHelper.isAdOrPreviewVideoUrl(targetUrl)) {
                        val pathOnlyMedia = lowerUrl.substringBefore("?").substringBefore("#")
                        val isChunkSegment = pathOnlyMedia.endsWith(".ts") || pathOnlyMedia.endsWith(".m4s")
                        val existingMedia = (tab.lastMediaUrl ?: "").lowercase()
                        val hasManifestOrVideo = existingMedia.contains(".m3u8") || existingMedia.contains(".mpd") ||
                            existingMedia.contains(".mp4") || existingMedia.contains(".mkv")
                        if (!isChunkSegment && (VideoResolverHelper.isDirectMediaStream(targetUrl) ||
                                (isRangeStream && !isStatic))) {
                            val reqRef = requestHeaders?.entries?.firstOrNull { it.key.equals("referer", ignoreCase = true) }?.value
                                ?: requestHeaders?.entries?.firstOrNull { it.key.equals("origin", ignoreCase = true) }?.value
                            if (!reqRef.isNullOrBlank()) {
                                VideoResolverHelper.registerStreamReferer(targetUrl, reqRef)
                            }
                            tab.lastMediaUrl = targetUrl
                            synchronized(tabCapturedMedia) {
                                val set = tabCapturedMedia.getOrPut(tab) { LinkedHashSet() }
                                if (set.size > 16) set.clear()
                                set.add(targetUrl)
                            }
                            runOnUiThread {
                                if (TabManager.getActiveTab()?.id == tab.id) {
                                    updateFloatingDownloadButton()
                                }
                            }
                        } else if (lowerUrl.contains("provider.example/v/") || lowerUrl.contains("mumustream.com/v/") || lowerUrl.contains("provider.example/e/")) {
                            if (tab.lastMediaUrl.isNullOrBlank()) {
                                tab.lastMediaUrl = targetUrl
                            }
                            synchronized(tabCapturedMedia) {
                                tabCapturedMedia.getOrPut(tab) { LinkedHashSet() }.add(targetUrl)
                            }
                            runOnUiThread {
                                if (TabManager.getActiveTab()?.id == tab.id) {
                                    updateFloatingDownloadButton()
                                }
                            }
                        }
                    }

                    // 4. Bypass ISP DNS/SNI blocks when Anti-Blokir is active, host is blocked, or streaming CDN requires Referer / DoH
                    val reqHost = try { Uri.parse(targetUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
                    val cleanMediaPath = lowerUrl.substringBefore("?").substringBefore("#")
                    val isDirectBinaryMedia = cleanMediaPath.endsWith(".mp4") || cleanMediaPath.endsWith(".m3u8") ||
                        cleanMediaPath.endsWith(".mpd") || cleanMediaPath.endsWith(".ts") || cleanMediaPath.endsWith(".m4s") ||
                        cleanMediaPath.endsWith(".webm") || cleanMediaPath.endsWith(".mkv") ||
                        reqHost.contains("provider-removed.") ||
                        lowerUrl.contains("googlevideo.com/videoplayback")
                    val isBlockedContext = AntiBlockEngine.isBlockedHostOrParent(currentHost)
                    val isMediaProxyFallback = AntiBlockEngine.isMediaProxyHost(reqHost)
                    val isMirrorOrProxyCdn = VideoResolverHelper.isMirrorCdnStream(targetUrl) ||
                        VideoResolverHelper.isMirrorHost(reqHost) ||
                        reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.")
                    val isRefererProtectedCdn = isMediaProxyFallback ||
                        isMirrorOrProxyCdn ||
                        VideoResolverHelper.isRefererProtectedCdnStream(targetUrl) ||
                        (reqHost.contains("provider-removed.") && lowerUrl.contains("/raw/")) ||
                        reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.") ||
                        reqHost.contains("provider.example") || reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.")
                    val forceCdnBypass = isMediaProxyFallback || isMirrorOrProxyCdn || (isRefererProtectedCdn &&
                        (isBlockedContext ||
                         (AntiBlockEngine.isEnabled && AntiBlockEngine.detectBlockedHostFast(reqHost)) ||
                         (reqHost.contains("provider-removed.") && lowerUrl.contains("/raw/")) ||
                         reqHost.contains("provider.example") ||
                         reqHost.contains("provider-removed.") || reqHost.contains("provider-removed.") ||
                         requestHeaders?.keys?.none { it.equals("referer", ignoreCase = true) } != false))
                    val isHostBlocked = AntiBlockEngine.isBlockedHostOrParent(reqHost)
                    // Answer CORS preflight OPTIONS directly for ISP-blocked media/API hosts so XHR/HLS players never stall on sinkholes
                    if (!isForMainFrame && method.equals("OPTIONS", ignoreCase = true) &&
                        (isHostBlocked || isBlockedContext || isMediaProxyFallback)
                    ) {
                        val reqOrigin = requestHeaders?.entries?.firstOrNull { it.key.equals("origin", true) }?.value
                        val corsHdrs = mutableMapOf(
                            "Access-Control-Allow-Origin" to (reqOrigin?.takeIf { it.isNotBlank() } ?: "*"),
                            "Access-Control-Allow-Methods" to "GET, HEAD, POST, OPTIONS",
                            "Access-Control-Allow-Headers" to "*",
                            "Access-Control-Max-Age" to "86400"
                        )
                        if (!reqOrigin.isNullOrBlank()) corsHdrs["Access-Control-Allow-Credentials"] = "true"
                        return WebResourceResponse("text/plain", "UTF-8", 204, "No Content", corsHdrs, ByteArrayInputStream(ByteArray(0)))
                    }
                    val isAntiBotChallengePath = lowerUrl.contains("/hcdn-cgi/") ||
                        lowerUrl.contains("/cdn-cgi/challenge-platform") ||
                        lowerUrl.contains("/cdn-cgi/bm/")
                    val shouldBypassNonBlockedHost = !isHostBlocked && !isAntiBotChallengePath &&
                        (AntiBlockEngine.isEnabled || isBlockedContext) && !isRangeStream && !isDirectBinaryMedia &&
                        AntiBlockEngine.detectBlockedHostFast(reqHost)
                    val isEmbedInBlockedContext = isBlockedContext && !isForMainFrame && !isStatic &&
                        !isRangeStream && !isDirectBinaryMedia &&
                        !ShieldsEngine.isAdOrTracker(targetUrl) &&
                        !ShieldsEngine.isAffiliateOrAppHijack(targetUrl, currentHost) &&
                        (VideoResolverHelper.isProviderAHost(targetUrl) ||
                         isLikelyVideoEmbedOrStreamUrl(targetUrl) ||
                         VideoResolverHelper.isProviderBEmbed(targetUrl) ||
                         VideoResolverHelper.isProviderDEmbedUrl(targetUrl) ||
                         reqHost.contains("provider-removed.") ||
                         reqHost.contains("provider-removed.") ||
                         reqHost.contains("provider-removed.") ||
                         reqHost.contains("provider-removed.") ||
                         acceptHeader.contains("text/html"))
                    if (isEmbedInBlockedContext && !isHostBlocked && reqHost.isNotEmpty() && !AntiBlockEngine.isWhitelisted(reqHost)) {
                        AntiBlockEngine.markHostBlocked(reqHost)
                    }
                    if (reqHost.isNotEmpty() &&
                        method.equals("GET", ignoreCase = true) &&
                        !AntiBlockEngine.isWhitelisted(reqHost) &&
                        (!isAntiBotChallengePath || isHostBlocked) &&
                        (isHostBlocked ||
                         forceCdnBypass ||
                         shouldBypassNonBlockedHost ||
                         isEmbedInBlockedContext ||
                         (isBlockedContext && !isRangeStream && !isDirectBinaryMedia && reqHost == currentHost))
                    ) {
                        val effectiveHdrs = LinkedHashMap<String, String>().apply {
                            if (requestHeaders != null) putAll(requestHeaders)
                            if (isRefererProtectedCdn) {
                                if (VideoResolverHelper.isNoRefererStream(targetUrl)) {
                                    remove("Referer")
                                    remove("referer")
                                    remove("Origin")
                                    remove("origin")
                                } else {
                                    val effRef = VideoResolverHelper.getEffectiveReferer(targetUrl, tabUrl)
                                    if (effRef.isNotBlank()) put("Referer", effRef)
                                }
                            }
                        }
                        AntiBlockEngine.fetchSecurely(
                            targetUrl,
                            method,
                            effectiveHdrs,
                            isForMainFrame,
                            forceBypass = isBlockedContext || forceCdnBypass
                        )?.let { return it }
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

            override fun onRenderProcessGone(view: WebView?, detail: RenderProcessGoneDetail?): Boolean {
                val isCrash = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    detail?.didCrash() ?: false
                } else false
                android.util.Log.w("MainActivity", "WebView render process gone (didCrash=$isCrash)")

                val deadWv = view ?: return true
                clearDocStartScripts(deadWv)
                TabManager.tabs.forEach { t ->
                    if (t.webView == deadWv) {
                        t.webView = null
                        synchronized(tabCapturedMedia) { tabCapturedMedia.remove(t) }
                    }
                }
                TabManager.destroyWebViewSafely(deadWv)

                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    exitFullscreenVideo()
                    val activeTab = TabManager.getActiveTab()
                    if (isActivityForeground && activeTab != null && activeTab.webView == null) {
                        switchToTab(activeTab)
                    } else if (!isActivityForeground) {
                        binding.webContainer.removeAllViews()
                    }
                    restoreVisibleBrowserChrome()
                }
                return true
            }
        }

        // NexaFetch Mobile Downloader Listener (always asks user confirmation before downloading)
        webView.setDownloadListener { url, userAgent, contentDisposition, mimetype, _ ->
            confirmAndDownloadFromWeb(url, userAgent, contentDisposition, mimetype, webView.url)
        }

        webView.addJavascriptInterface(AdenixWebAppInterface(tab), "AdenixApp")

        // Track last touch point (never consumes the event) so long-press can detect video players
        webView.setOnTouchListener { _, ev ->
            if (ev.actionMasked == MotionEvent.ACTION_DOWN) {
                lastWebTouchX = ev.x
                lastWebTouchY = ev.y
            }
            false
        }

        // Long-Press Context Menu for Links & Images (Open in new tab, incognito, copy, share, download)
        webView.setOnLongClickListener { v ->
            val wv = v as? WebView ?: return@setOnLongClickListener false
            val hit = wv.hitTestResult
            val type = hit.type
            val extra = hit.extra

            if (type == WebView.HitTestResult.SRC_IMAGE_ANCHOR_TYPE) {
                val hrefHandler = Handler(Looper.getMainLooper()) { msg ->
                    val linkUrl = msg.data?.getString("url")?.trim()
                    val imgUrl = msg.data?.getString("src")?.trim()?.takeIf { it.isNotBlank() } ?: extra
                    if (!linkUrl.isNullOrBlank()) {
                        showLinkContextMenu(linkUrl, tab.isPrivate, imgUrl)
                    } else if (!imgUrl.isNullOrBlank()) {
                        showImageContextMenu(imgUrl, tab.isPrivate)
                    }
                    true
                }
                wv.requestFocusNodeHref(hrefHandler.obtainMessage())
                return@setOnLongClickListener true
            } else if (type == WebView.HitTestResult.SRC_ANCHOR_TYPE) {
                if (!extra.isNullOrBlank()) {
                    showLinkContextMenu(extra, tab.isPrivate)
                    return@setOnLongClickListener true
                }
            } else if (type == WebView.HitTestResult.IMAGE_TYPE) {
                if (!extra.isNullOrBlank()) {
                    showImageContextMenu(extra, tab.isPrivate)
                    return@setOnLongClickListener true
                }
            } else if (type == WebView.HitTestResult.UNKNOWN_TYPE) {
                // Long-press on a video / embedded player -> video menu (async; text selection elsewhere unaffected)
                detectVideoAtTouchAndShowMenu(wv)
            }
            false
        }

        return webView
    }

    private fun updateOmnibox(url: String) {
        if (url.isBlank() || url == "adenix://newtab" || url == "about:blank" || url.startsWith("file:///android_asset/pages/newtab.html")) {
            binding.etOmnibox.setText("")
            binding.btnClearUrl.visibility = View.GONE
        } else {
            binding.etOmnibox.setText(url)
            binding.btnClearUrl.visibility = View.VISIBLE
        }
    }

    private fun updateNavButtons() {
        val tab = TabManager.getActiveTab() ?: return
        val canBack = tab.webView?.canGoBack() ?: false
        val canForward = tab.webView?.canGoForward() ?: false

        binding.btnBack.alpha = if (canBack) 1.0f else 0.4f
        binding.btnForward.alpha = if (canForward) 1.0f else 0.4f
    }

    private fun updateFloatingDownloadButton() {
        val prefs = ProfileManager.getProfilePrefs(this)
        val isPlayEnabled = prefs.getBoolean("pref_floating_play_btn", true)
        val isDlEnabled = prefs.getBoolean("pref_floating_dl_btn", true)

        if (!isPlayEnabled && !isDlEnabled) {
            binding.layoutFloatingVideoDl.visibility = View.GONE
            return
        }

        val tab = TabManager.getActiveTab() ?: return
        val url = tab.url.lowercase()
        val isYouTube = url.contains("youtube.com") || url.contains("youtu.be")
        val hasCapturedMedia = synchronized(tabCapturedMedia) { tabCapturedMedia[tab]?.isNotEmpty() == true }
        val isVideoSite = isYouTube ||
                          url.contains("tiktok.com") || url.contains("instagram.com") ||
                          url.contains("facebook.com") || url.contains("twitter.com") ||
                          url.contains("x.com") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") || url.contains("d000") ||
                          url.contains("stream") || url.contains("provider-removed") ||
                          url.contains("simontokku") || url.contains("/watch") ||
                          url.contains("otaku") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("anime") || url.contains("nonton") ||
                          url.contains("movie") || url.contains("film") ||
                          url.contains("drama") || url.contains("video") ||
                          url.contains("bilibili") || url.contains("bstation") ||
                          url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") || url.contains("provider-removed") ||
                          url.contains("provider-removed") || url.contains("provider-removed") || url.contains("provider-removed") || url.contains("provider-removed") || url.contains("provider.example") || url.contains("provider.example") || url.contains("provider.example") || url.contains("provider-removed.com/video-") || url.contains("provider-removed.com/hd-porn/") || url.contains("gofile.io") ||
                          url.contains("provider-removed") || url.contains("animesail") ||
                          url.contains("pixeldrain") || url.contains("yourupload") ||
                          url.contains("filemoon") || url.contains("mixdrop") ||
                          url.contains("streamtape") || url.contains("dailymotion") ||
                          url.contains("vimeo") || url.contains("rumble") ||
                          tab.lastMediaUrl != null || hasCapturedMedia

        if (isVideoSite && !url.startsWith("adenix://") && !url.startsWith("file:///")) {
            val showPlay = isPlayEnabled && !isYouTube
            val showDl = isDlEnabled

            if (!showPlay && !showDl) {
                binding.layoutFloatingVideoDl.visibility = View.GONE
                return
            }

            binding.btnFloatingPlayVideo.visibility = if (showPlay) View.VISIBLE else View.GONE
            binding.btnFloatingDownloadVideo.visibility = if (showDl) View.VISIBLE else View.GONE
            binding.dividerFloatingVideo.visibility = if (showPlay && showDl) View.VISIBLE else View.GONE

            binding.layoutFloatingVideoDl.visibility = View.VISIBLE

            // Restore position if previously saved by drag
            val savedX = prefs.getFloat("pref_floating_video_x", -1f)
            val savedY = prefs.getFloat("pref_floating_video_y", -1f)
            if (savedX >= 0 && savedY >= 0) {
                binding.layoutFloatingVideoDl.x = savedX
                binding.layoutFloatingVideoDl.y = savedY
            }
        } else {
            binding.layoutFloatingVideoDl.visibility = View.GONE
        }
    }

    data class DetectedMediaSource(
        val title: String,
        val url: String,
        val type: String
    )

    private fun extractPageMediaSources(wv: WebView, callback: (pageTitle: String, pageUrl: String, sources: List<DetectedMediaSource>) -> Unit) {
        val activeTab = TabManager.getActiveTab()
        val fallbackUrl = wv.url ?: activeTab?.url ?: ""
        val fallbackTitle = wv.title ?: activeTab?.title ?: ""

        val script = """
            (function() {
                var results = [];
                var seenUrls = {};

                function addSource(title, url, type) {
                    if (!url || typeof url !== 'string') return;
                    url = url.trim();
                    if (!url || url.startsWith('blob:') || url.startsWith('javascript:')) return;
                    if (url.startsWith('//')) url = window.location.protocol + url;
                    else if (url.startsWith('/')) url = window.location.origin + url;

                    if (seenUrls[url]) return;
                    seenUrls[url] = true;

                    title = (title || 'Video Server').replace(/[\r\n\t]+/g, ' ').trim();
                    results.push({ title: title, url: url, type: type || 'video' });
                }

                var curHostLower = (window.location.hostname || '').toLowerCase();
                var isGofilePage = curHostLower.indexOf('gofile.io') !== -1;

                if (isGofilePage) {
                    try {
                        var gfTok = localStorage.getItem('accountToken');
                        if (gfTok && document.cookie.indexOf('accountToken=') === -1) {
                            document.cookie = 'accountToken=' + encodeURIComponent(gfTok) + '; domain=.gofile.io; path=/; SameSite=Lax';
                        }
                    } catch(_) {}
                }

                function stripMediaHash(u) {
                    if (!u || typeof u !== 'string') return '';
                    var hIdx = u.indexOf('#');
                    if (hIdx === -1) return u.trim();
                    var frag = u.substring(hIdx).toLowerCase();
                    if (frag === '#' || frag.indexOf('#t=') === 0) return u.substring(0, hIdx).trim();
                    return u.trim();
                }

                function addYupSources(rawUrl, prefixLabel) {
                    if (!rawUrl || rawUrl.toLowerCase().indexOf('/uploads/yup/') === -1) return false;
                    try {
                        var parsed = new URL(rawUrl, window.location.href);
                        var qMap = [
                            { k: 'data4', label: '720p' },
                            { k: 'data3', label: '480p' },
                            { k: 'data2', label: '360p' },
                            { k: 'data', label: '240p' }
                        ];
                        var addedAny = false;
                        for (var qi = 0; qi < qMap.length; qi++) {
                            var vid = (parsed.searchParams.get(qMap[qi].k) || '').trim();
                            if (vid && vid !== '-' && vid.length >= 4) {
                                addSource((prefixLabel || 'YUP Server') + ' ' + qMap[qi].label, 'https://www.yourupload.com/embed/' + vid, 'direct');
                                addedAny = true;
                            }
                        }
                        return addedAny;
                    } catch(_) {}
                    return false;
                }

                function unwrapMirrorUrl(rawUrl) {
                    if (!rawUrl) return '';
                    var u = rawUrl.replace(/&amp;/g, '&').replace(/v1\.animesail\.xyz/gi, 'provider-removed.com').trim();
                    if (u.startsWith('//')) u = window.location.protocol + u;
                    else if (u.startsWith('/')) u = window.location.origin + u;
                    try {
                        var lowU = u.toLowerCase();
                        if (lowU.indexOf('/utils/player/popup/') !== -1) {
                            var inner = new URL(u, window.location.href).searchParams.get('url');
                            if (inner) return inner.replace(/v1\.animesail\.xyz/gi, 'provider-removed.com').trim();
                        }
                        if (lowU.indexOf('/utils/player/framezilla/') !== -1) {
                            var bsrc = new URL(u, window.location.href).searchParams.get('bsrc');
                            if (bsrc) {
                                var decB = atob(bsrc).replace(/v1\.animesail\.xyz/gi, 'provider-removed.com').trim();
                                if (decB.startsWith('//')) decB = window.location.protocol + decB;
                                return decB;
                            }
                        }
                    } catch(_) {}
                    return u;
                }

                var html = document.documentElement.innerHTML || '';

                // 0. Helper to reject pre-roll / VAST / promo ad streams
                function isAdStreamUrl(u) {
                    if (!u) return true;
                    var l = String(u).toLowerCase();
                    return l.indexOf('preroll') !== -1 || l.indexOf('/vast') !== -1 ||
                           l.indexOf('vast?') !== -1 || l.indexOf('vpaid') !== -1 ||
                           l.indexOf('doubleclick') !== -1 || l.indexOf('googlesyndication') !== -1 ||
                           l.indexOf('googleads') !== -1 || l.indexOf('/pagead/') !== -1 ||
                           l.indexOf('exoclick') !== -1 || l.indexOf('tsyndicate') !== -1 ||
                           l.indexOf('trafficjunky') !== -1 || l.indexOf('realsrv') !== -1 ||
                           l.indexOf('/ads/') !== -1 || l.indexOf('ad-delivery') !== -1 ||
                           l.indexOf('sponsor') !== -1 || l.indexOf('slot88') !== -1 ||
                           l.indexOf('judi') !== -1 || l.indexOf('gacor') !== -1 ||
                           l.indexOf('banner') !== -1 || l.indexOf('sawer') !== -1 ||
                           l.indexOf('provider.example/a/') !== -1 || l.indexOf('unauthpreroll') !== -1 ||
                           l.indexOf('universal_mobile') !== -1 || l.indexOf('vowajafonijove') !== -1 ||
                           l.indexOf('ts_ad') !== -1 || l.indexOf('spot_id=') !== -1 ||
                           l.indexOf('/models/v1st') !== -1 ||
                           l.indexOf('provider-removed') !== -1 || l.indexOf('provider-removed') !== -1 ||
                           l.indexOf('video.instant.message') !== -1 || l.indexOf('/lv/esnk/') !== -1 ||
                           (l.indexOf('.t.mp4') !== -1 && l.indexOf('thumb') !== -1);
                }

                // 0b. Extract provider-removed / provider-removed / html5player real streams BEFORE pre-roll <video> scan
                var hasHtml5Player = false;
                var mXvHls = html.match(/html5player\.setVideoHLS\s*\(\s*['"]([^'"]+)['"]\s*\)/i);
                if (mXvHls && mXvHls[1] && !isAdStreamUrl(mXvHls[1])) {
                    addSource('HLS Stream (Auto / HD)', mXvHls[1], 'direct');
                    hasHtml5Player = true;
                }
                var mXvHigh = html.match(/html5player\.setVideoUrlHigh\s*\(\s*['"]([^'"]+)['"]\s*\)/i);
                if (mXvHigh && mXvHigh[1] && !isAdStreamUrl(mXvHigh[1])) {
                    addSource('Video HD (MP4)', mXvHigh[1], 'direct');
                    hasHtml5Player = true;
                }
                var mXvLow = html.match(/html5player\.setVideoUrlLow\s*\(\s*['"]([^'"]+)['"]\s*\)/i);
                if (mXvLow && mXvLow[1] && !isAdStreamUrl(mXvLow[1])) {
                    addSource('Video SD (MP4)', mXvLow[1], 'direct');
                    hasHtml5Player = true;
                }

                // 0c. Extract provider-removed real streams BEFORE pre-roll <video> scan
                try {
                    function decodeXhHex(hex) {
                        if (!hex || typeof hex !== 'string' || hex.length < 12 || (hex.length % 2 !== 0)) return null;
                        try {
                            var bytes = [];
                            for (var s = 0; s < hex.length; s += 2) bytes.push(parseInt(hex.substr(s, 2), 16));
                            if (bytes.length < 5) return null;
                            var algo = bytes[0];
                            if (algo < 1 || algo > 7) return null;
                            var seed = bytes[1] | (bytes[2] << 8) | (bytes[3] << 16) | (bytes[4] << 24);
                            var prng = (function(e, t) {
                                var i = 0 | t;
                                if (1 === e) return function() { return 255 & (i = Math.imul(i, 1664525) + 0x3c6ef35f | 0); };
                                if (2 === e) return function() { return i |= 0, i ^= i << 13, i ^= i >>> 17, i ^= i << 5, 255 & (i |= 0); };
                                if (3 === e) return function() { var e = i = i + 0x9e3779b9 | 0; return e ^= e >>> 16, e = 0 | Math.imul(e, 0x85ebca77), e ^= e >>> 13, e = 0 | Math.imul(e, 0xc2b2ae3d), 255 & (e ^= e >>> 16); };
                                if (4 === e) return function() { var e = (i = i + 0x6d2b79f5 | 0) << 7 | i >>> 25; return e = e + 0x9e3779b9 | 0, e ^= e >>> 11, 255 & (e = 0 | Math.imul(e, 0x27d4eb2d)); };
                                if (5 === e) return function() { var e = (i = i + 0x7feb352d | 0) ^ i >>> 15; return e = 0 | Math.imul(e, 0x846ca68b), e ^= e >>> 12, 255 & (e = 0 | Math.imul(e, 0x435c243f)); };
                                if (6 === e) return function() { var e = i = i + 0x85157af5 | 0; return e = 0 | Math.imul(e ^ e >>> 16, 0x471d4911), e = 0 | Math.imul(e ^ e >>> 15, 0x6e8e5033), 255 & (e ^= e >>> 16); };
                                if (7 === e) return function() { var e = i = i + 0x6a09e667 | 0; return e = 0 | Math.imul(e ^ e >>> 17, 0xbb67ae85), e = 0 | Math.imul(e ^ e >>> 13, 0x3c6ef372), 255 & (e ^= e >>> 16); };
                                return null;
                            })(algo, seed);
                            if (!prng) return null;
                            var out = [];
                            for (var o = 5; o < bytes.length; o++) out.push((bytes[o] ^ prng()) & 255);
                            var enc = '';
                            for (var j = 0; j < out.length; j++) {
                                var hexByte = out[j].toString(16);
                                if (hexByte.length < 2) hexByte = '0' + hexByte;
                                enc += '%' + hexByte;
                            }
                            try { return decodeURIComponent(enc); } catch (_) {
                                var raw = '';
                                for (var k = 0; k < out.length; k++) raw += String.fromCharCode(out[k]);
                                return raw;
                            }
                        } catch (_) { return null; }
                    }
                    var initObj = window.initials;
                    if (initObj && initObj.xplayerSettings && initObj.xplayerSettings.sources) {
                        var xSources = initObj.xplayerSettings.sources;
                        var hlsHex = xSources.hls && xSources.hls.h264 ? xSources.hls.h264.url : '';
                        if (hlsHex) {
                            var decHls = decodeXhHex(hlsHex);
                            if (decHls && !isAdStreamUrl(decHls)) {
                                addSource('provider-removed HLS (Auto / HD)', decHls, 'direct');
                            }
                        }
                        if (xSources.standard && xSources.standard.h264 && xSources.standard.h264.length) {
                            for (var si = xSources.standard.h264.length - 1; si >= 0; si--) {
                                var sItem = xSources.standard.h264[si];
                                if (sItem && sItem.url) {
                                    var decStd = decodeXhHex(sItem.url);
                                    if (decStd && !isAdStreamUrl(decStd)) {
                                        var qLbl = sItem.label || sItem.quality || 'MP4';
                                        addSource('provider-removed ' + qLbl, decStd, 'direct');
                                    }
                                }
                            }
                        }
                    }
                } catch(_) {}

                // 1. Scan Next.js / provider-removed dynamic episodeId
                var mEp = html.match(/["']episodeId["']\s*:\s*(\d+)/);
                if (mEp && mEp[1]) {
                    var epId = mEp[1];
                    var baseOrigin = window.location.origin;
                    addSource('provider-removed 1080p (Full HD)', baseOrigin + '/api/video-mirrors/?e=' + epId + '#1080p', 'video');
                    addSource('provider-removed 720p (HD)', baseOrigin + '/api/video-mirrors/?e=' + epId + '#720p', 'video');
                    addSource('provider-removed 480p (SD)', baseOrigin + '/api/video-mirrors/?e=' + epId + '#480p', 'video');
                }

                // 2. Scan provider-removed mirrors and embed links (#allmiror, .vmiror a, [data-video])
                var portalMirrors = document.querySelectorAll('#allmiror, .vmiror a, [data-video]');
                for (var am = 0; am < portalMirrors.length; am++) {
                    var amEl = portalMirrors[am];
                    var vData = amEl.getAttribute('data-video') || amEl.getAttribute('data-src') || amEl.getAttribute('data-url') || '';
                    if (vData) {
                        var mLabel = (amEl.textContent || amEl.innerText || '').trim();
                        var pNode = amEl.parentElement;
                        var pText = pNode ? (pNode.textContent || '').replace(mLabel, '').replace(/[|\s]+/g, ' ').trim() : '';
                        var fullLabel = pText ? (pText + ' (' + mLabel + ')') : ('Server ' + mLabel);
                        if (addYupSources(vData, fullLabel.indexOf('YUP') !== -1 ? 'YUP' : fullLabel)) {
                            continue;
                        }
                        if (vData.indexOf('provider-removed') !== -1 || vData.indexOf('url=') !== -1) {
                            var mTok = vData.match(/url=([^&]+)/);
                            if (mTok && mTok[1]) {
                                addSource(fullLabel, 'https://www.blogger.com/video.g?token=' + mTok[1], 'embed');
                                continue;
                            }
                        }
                        addSource(fullLabel, vData, 'embed');
                    }
                }

                // 2b. Scan AnimeSail <select class="mirror"> base64 data-em options (and #pembed[data-default])
                var mirrorTier1 = [];
                var mirrorTier2 = [];
                var mirrorOpts = document.querySelectorAll('select.mirror option[data-em], select[name="mirror"] option[data-em]');
                for (var mo = 0; mo < mirrorOpts.length; mo++) {
                    var opt = mirrorOpts[mo];
                    var emB64 = (opt.getAttribute('data-em') || '').trim();
                    if (!emB64) continue;
                    var optName = (opt.textContent || opt.innerText || '').trim() || ('Mirror ' + (mo + 1));
                    try {
                        var decHtml = atob(emB64).replace(/v1\.animesail\.xyz/gi, 'provider-removed.com');
                        var mOptSrc = decHtml.match(/src=["']([^"']+)["']/i);
                        if (mOptSrc && mOptSrc[1]) {
                            var resolvedSrc = unwrapMirrorUrl(mOptSrc[1]);
                            var lowSrc = resolvedSrc.toLowerCase();
                            var isDirectCapable = lowSrc.indexOf('provider-removed.co') !== -1 ||
                                lowSrc.indexOf('miiiixdrop') !== -1 || lowSrc.indexOf('provider-removed') !== -1 ||
                                lowSrc.indexOf('pixeldrain.com') !== -1 || lowSrc.indexOf('mp4upload.com') !== -1 ||
                                lowSrc.indexOf('dropbox.com') !== -1 || lowSrc.indexOf('yourupload.com') !== -1;
                            var isTier1 = isDirectCapable || lowSrc.indexOf('154999000.xyz') !== -1 ||
                                lowSrc.indexOf('provider-removed') !== -1 || lowSrc.indexOf('provider-removed') !== -1 ||
                                lowSrc.indexOf('acefile') !== -1;
                            var entry = { title: optName, url: resolvedSrc, type: isDirectCapable ? 'direct' : 'embed' };
                            if (isTier1) mirrorTier1.push(entry);
                            else mirrorTier2.push(entry);
                        }
                    } catch(_) {}
                }
                for (var t1 = 0; t1 < mirrorTier1.length; t1++) {
                    addSource(mirrorTier1[t1].title, mirrorTier1[t1].url, mirrorTier1[t1].type);
                }
                for (var t2 = 0; t2 < mirrorTier2.length; t2++) {
                    addSource(mirrorTier2[t2].title, mirrorTier2[t2].url, mirrorTier2[t2].type);
                }

                // 3. Scan player server tabs/buttons (provider-removedID, provider-removed, Otakudesu, Indoxxi, etc.)
                var serverBtns = document.querySelectorAll(
                    '.provider-removed_player_option, .serverplayer, .tabchs, .tabs1 li, [data-post][data-nume], .player-server-btn, .east_player_option, [data-embed], [data-url], #server li div, .server-item, .mirror-item, .play-btn, .mirrorstream li a, #select-server option'
                );
                for (var i = 0; i < serverBtns.length; i++) {
                    var btn = serverBtns[i];
                    if (btn.classList && (btn.classList.contains('disabled') || btn.style.pointerEvents === 'none')) continue;

                    var name = (btn.textContent || btn.innerText || '').trim();
                    if (!name) name = btn.getAttribute('data-type') || btn.getAttribute('title') || ('Server ' + (results.length + 1));

                    var embed = btn.getAttribute('data-embed') || '';
                    if (embed) {
                        // Check base64 encoded embed
                        if (/^[A-Za-z0-9+/=]{20,}$/.test(embed)) {
                            try {
                                var decoded = atob(embed);
                                var mDec = decoded.match(/src=["']([^"']+)["']/i) || decoded.match(/https?:\/\/[^\s"']+/i);
                                if (mDec && mDec[1]) {
                                    addSource(name, mDec[1], 'embed');
                                    continue;
                                }
                            } catch(_) {}
                        }
                        var mIfr = embed.match(/src=["']([^"']+)["']/i);
                        if (mIfr && mIfr[1]) {
                            addSource(name, mIfr[1], 'embed');
                            continue;
                        }
                    }

                    var dUrl = btn.getAttribute('data-video') || btn.getAttribute('data-url') || btn.getAttribute('data-src') || btn.getAttribute('value') || btn.getAttribute('href') || '';
                    if (dUrl && !dUrl.startsWith('#') && !dUrl.startsWith('javascript:')) {
                        if (addYupSources(dUrl, name)) {
                            continue;
                        }
                        if (dUrl.indexOf('provider-removed') !== -1 || dUrl.indexOf('url=') !== -1) {
                            var mTok2 = dUrl.match(/url=([^&]+)/);
                            if (mTok2 && mTok2[1]) {
                                addSource(name, 'https://www.blogger.com/video.g?token=' + mTok2[1], 'embed');
                                continue;
                            }
                        }
                        addSource(name, dUrl, 'embed');
                        continue;
                    }

                    // Dynamic AJAX buttons (e.g. provider-removedID .provider-removed_player_option)
                    if (btn.hasAttribute('data-post') || btn.classList.contains('provider-removed_player_option') || btn.classList.contains('serverplayer') || btn.classList.contains('tabchs')) {
                        addSource(name, 'dynamic_click:' + i, 'dynamic_click');
                    }
                }

                // Helper to check if an element is inside a floating banner or gambling promo container
                function isInsideAdContainer(el) {
                    if (!el) return false;
                    var cur = el;
                    while (cur && cur !== document.body && cur !== document.documentElement) {
                        var cls = ((cur.className || '') + ' ' + (cur.id || '')).toLowerCase();
                        // Never discard legitimate media player containers
                        if (cls.indexOf('player') !== -1 || cls.indexOf('video') !== -1 ||
                            cls.indexOf('embed') !== -1 || cls.indexOf('pembed') !== -1 ||
                            cls.indexOf('provider-removed') !== -1 || cls.indexOf('stream') !== -1) {
                            return false;
                        }
                        if (cls.indexOf('floatbanner') !== -1 || cls.indexOf('floating_banner') !== -1 ||
                            cls.indexOf('idmuvi') !== -1 || cls.indexOf('slot') !== -1 ||
                            cls.indexOf('judi') !== -1 || cls.indexOf('gacor') !== -1 ||
                            cls.indexOf('sawer') !== -1) {
                            return true;
                        }
                        cur = cur.parentElement;
                    }
                    return false;
                }

                // 4. Scan active/nested player iframes (plus <template> lazy facades such as #video-iframe-template)
                function inspectPlayerIframe(ifr, domAnchorEl) {
                    if (!ifr || isInsideAdContainer(domAnchorEl || ifr)) return;

                    var src = ifr.src || ifr.getAttribute('src') || ifr.getAttribute('data-src') || ifr.getAttribute('data-litespeed-src') || '';
                    try {
                        if (src && !src.startsWith('about:') && !src.startsWith('chrome:') && !src.startsWith('http://') && !src.startsWith('https://')) {
                            src = new URL(src, window.location.href).href;
                        }
                    } catch(_) {}
                    if (src && !src.startsWith('about:') && !src.startsWith('chrome:')) {
                        src = unwrapMirrorUrl(src);
                        var sLower = src.toLowerCase();
                        var ifrId = (ifr.id || '').toLowerCase();
                        var ifrTitleAttr = (ifr.title || '').toLowerCase();

                        // Skip ad and gambling iframes
                        if (ifrId.indexOf('ad') !== -1 || ifrTitleAttr.indexOf('ad') !== -1 ||
                            sLower.indexOf('slot') !== -1 || sLower.indexOf('judi') !== -1 ||
                            sLower.indexOf('gacor') !== -1 || sLower.indexOf('banner') !== -1 ||
                            sLower.indexOf('googleads') !== -1 || sLower.indexOf('doubleclick') !== -1 ||
                            sLower.indexOf('recaptcha') !== -1 || sLower.indexOf('sawer') !== -1 ||
                            sLower.indexOf('bauval') !== -1 || sLower.indexOf('decafeligiblyhad') !== -1) {
                            return;
                        }

                        // Dimension check: skip small ad banners
                        if (ifr.offsetWidth > 0 && ifr.offsetHeight > 0 && (ifr.offsetHeight < 120 || ifr.offsetWidth < 200)) {
                            return;
                        }

                        if (addYupSources(src, 'YUP')) {
                            return;
                        }

                        var ifrTitle = 'Pemutar Web Bersih';
                        if (sLower.indexOf('blogger') !== -1 || sLower.indexOf('provider-removed') !== -1) {
                            ifrTitle = 'Blogspot HD';
                            if (src.indexOf('url=') !== -1) {
                                var mTok3 = src.match(/url=([^&]+)/);
                                if (mTok3 && mTok3[1]) {
                                    src = 'https://www.blogger.com/video.g?token=' + mTok3[1];
                                }
                            }
                        }
                        else if (sLower.indexOf('provider-removed.') !== -1) ifrTitle = 'provider-removed Player';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('mega.nz') !== -1) ifrTitle = 'Mega Server';
                        else if (sLower.indexOf('youtube') !== -1) ifrTitle = 'YouTube';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'Embed Stream';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('ip129') !== -1 || sLower.indexOf('stream.php') !== -1) ifrTitle = 'provider-removed / provider-removed Server';
                        else if (sLower.indexOf('filemoon') !== -1) ifrTitle = 'Filemoon Server';
                        else if (sLower.indexOf('streamtape') !== -1) ifrTitle = 'Streamtape Server';
                        else if (sLower.indexOf('dailymotion') !== -1) ifrTitle = 'Dailymotion';
                        else if (sLower.indexOf('vimeo') !== -1) ifrTitle = 'Vimeo';
                        else if (sLower.indexOf('rumble') !== -1) ifrTitle = 'Rumble';
                        else if (sLower.indexOf('mp4upload') !== -1) ifrTitle = 'MP4Upload Server';
                        else if (sLower.indexOf('yourupload') !== -1) ifrTitle = 'YourUpload Server';
                        else if (sLower.indexOf('miiiixdrop') !== -1 || sLower.indexOf('provider-removed') !== -1) ifrTitle = 'Mixdrop Server';
                        else if (sLower.indexOf('pixeldrain') !== -1) ifrTitle = 'Pixeldrain Server';
                        else if (sLower.indexOf('dropbox.com') !== -1) ifrTitle = 'Dropbox Server';
                        else if (sLower.indexOf('154999000') !== -1 || sLower.indexOf('kturbo') !== -1) ifrTitle = 'Kamado Server';
                        else if (sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 ||
                                 sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 ||
                                 sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('d000') !== -1 ||
                                 sLower.indexOf('provider.example') !== -1) ifrTitle = 'provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Stream';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed / provider-removed Server';
                        else if (sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1 || sLower.indexOf('provider-removed') !== -1) ifrTitle = 'provider-removed Stream';
                        else if (sLower.indexOf('provider.example/embed/') !== -1) ifrTitle = 'provider-removed / provider-removed Stream';
                        addSource(ifrTitle, src, 'embed');
                    }
                }

                var iframes = document.querySelectorAll('#videoku iframe, #pembed iframe, .player_embed iframe, #player iframe, .player-area iframe, #embed-holder iframe, iframe');
                for (var j = 0; j < iframes.length; j++) {
                    inspectPlayerIframe(iframes[j], iframes[j]);
                }

                var templates = document.querySelectorAll('template');
                for (var tp = 0; tp < templates.length; tp++) {
                    var tpl = templates[tp];
                    if (tpl.content) {
                        var tplIframes = tpl.content.querySelectorAll('iframe');
                        for (var tj = 0; tj < tplIframes.length; tj++) {
                            inspectPlayerIframe(tplIframes[tj], tpl);
                        }
                    }
                }

                // 5. Scan HTML5 <video> and <source>
                function guessVideoCardTitle(videoEl, mediaUrl) {
                    if (isGofilePage) {
                        try {
                            var anc = videoEl.parentElement;
                            for (var step = 0; step < 6 && anc && anc !== document.body; step++) {
                                var txt = (anc.innerText || '');
                                var lines = txt.split(/\r?\n/);
                                var fname = '';
                                var fsize = '';
                                for (var li = 0; li < lines.length; li++) {
                                    var ln = lines[li].trim();
                                    if (!fname && /\.(mp4|mkv|webm|mov|m4v|3gp|avi)$/i.test(ln)) {
                                        fname = ln;
                                    }
                                    var mSz = ln.match(/\b(\d+(?:\.\d+)?\s*(?:KB|MB|GB|TB))\b/i);
                                    if (!fsize && mSz) {
                                        fsize = mSz[1];
                                    }
                                }
                                if (fname) {
                                    return fsize ? (fname + ' [' + fsize + ']') : fname;
                                }
                                anc = anc.parentElement;
                            }
                        } catch(_) {}
                    }
                    try {
                        var uObj = new URL(mediaUrl, window.location.href);
                        var seg = decodeURIComponent((uObj.pathname || '').split('/').pop() || '').trim();
                        if (seg && /\.(mp4|mkv|webm|mov|m4v|3gp|avi)$/i.test(seg) && seg.toLowerCase() !== 'video.mp4') {
                            return seg;
                        }
                    } catch(_) {}
                    return 'Direct Stream';
                }

                var videos = document.querySelectorAll('video');
                for (var k = 0; k < videos.length; k++) {
                    var v = videos[k];
                    if (isInsideAdContainer(v)) continue;

                    var vSrcRaw = v.currentSrc || v.src || v.getAttribute('data-src') || '';
                    var vSrc = stripMediaHash(vSrcRaw);
                    var vLower = (vSrc || '').toLowerCase();
                    if (vSrc && isAdStreamUrl(vLower)) {
                        continue;
                    }
                    if (hasHtml5Player && v.duration && isFinite(v.duration) && v.duration > 0 && v.duration <= 25) {
                        continue;
                    }
                    if (!isGofilePage && v.offsetWidth > 0 && v.offsetHeight > 0 && (v.offsetHeight < 120 || v.offsetWidth < 200)) {
                        continue;
                    }

                    if (vSrc && !vSrc.startsWith('blob:')) {
                        addSource(guessVideoCardTitle(v, vSrc), vSrc, 'direct');
                    }
                    var sources = v.querySelectorAll('source');
                    for (var s = 0; s < sources.length; s++) {
                        var sSrcRaw = sources[s].src || sources[s].getAttribute('src') || sources[s].getAttribute('data-src') || '';
                        var sSrc = stripMediaHash(sSrcRaw);
                        var sLower2 = (sSrc || '').toLowerCase();
                        if (!sSrc || sSrc.startsWith('blob:')) continue;
                        if (isAdStreamUrl(sLower2)) continue;
                        if (hasHtml5Player && v.duration && isFinite(v.duration) && v.duration > 0 && v.duration <= 25) continue;
                        var sLabel = sources[s].getAttribute('label') || sources[s].getAttribute('title') || guessVideoCardTitle(v, sSrc);
                        addSource(sLabel, sSrc, 'direct');
                    }
                }

                // 6. Scan download links on page (Gofile, MP4Upload, Mirrored, MediaFire, Mega, GDrive, provider-removed, provider-removed)
                var dlLinks = document.querySelectorAll(
                    '#download_area a, .listlink a, .download-links a, .dl-box a, a[href*="gofile.io"], a[href*="mp4upload.com"], a[href*="mirrored.to"], a[href*="mediafire.com"], a[href*="mega.nz"], a[href*="drive.google.com"], .soraurlx a'
                );
                for (var d = 0; d < dlLinks.length; d++) {
                    var dlA = dlLinks[d];
                    var dlHref = dlA.href || '';
                    var dlText = (dlA.textContent || dlA.innerText || '').trim();
                    if (dlHref && !dlHref.startsWith('#') && !dlHref.startsWith('javascript:')) {
                        var dlHost = '';
                        try { dlHost = new URL(dlHref).hostname.replace('www.', ''); } catch(_) {}
                        var dlTitle = dlText ? ('Unduh ' + dlText + (dlHost ? (' [' + dlHost + ']') : '')) : ('Unduh ' + (dlHost || ('Mirror ' + (d + 1))));
                        addSource(dlTitle, dlHref, 'download');
                    }
                }

                // 7. Dynamic Click-to-Play buttons (if no stream found yet)
                if (results.length === 0) {
                    var clickToPlayBtns = document.querySelectorAll(
                        'button[aria-label*="Play" i], button.rounded-full, .play-btn, .play-button, .vjs-big-play-button, #video-facade, [onclick*="loadVideo" i]'
                    );
                    for (var cp = 0; cp < clickToPlayBtns.length; cp++) {
                        var cpb = clickToPlayBtns[cp];
                        if (cpb.offsetParent !== null) {
                            addSource('Putar Video di Pemutar Bersih', 'dynamic_click_play', 'dynamic_click');
                            break;
                        }
                    }
                }

                // 8. Scan script variables (provider-removed var SRC, playerPath), SSR streamUrl arrays, & data-embed attributes
                var embedEls = document.querySelectorAll('[data-embed]');
                for (var ee = 0; ee < embedEls.length; ee++) {
                    try {
                        var rawEmb = embedEls[ee].getAttribute('data-embed') || '';
                        var mEmbSrc = rawEmb.match(/src\s*=\s*["']([^"']+)["']/i);
                        if (mEmbSrc && mEmbSrc[1] && mEmbSrc[1].startsWith('http')) {
                            var embTitle = (embedEls[ee].textContent || '').trim() || 'Server Embed';
                            addSource(embTitle, mEmbSrc[1], 'embed');
                        }
                    } catch(_) {}
                }
                var mSrc = html.match(/var\s+SRC\s*=\s*['"]([^'"]+)['"]/);
                if (mSrc && mSrc[1]) {
                    var cleanSrcVar = mSrc[1].replace(/\\u0026/gi, '&').replace(/\\\//g, '/').replace(/&amp;/g, '&').trim();
                    var fullSrc = cleanSrcVar.startsWith('http') ? cleanSrcVar : (window.location.origin + (cleanSrcVar.startsWith('/') ? '' : '/') + cleanSrcVar);
                    addSource('provider-removed / provider-removed Stream', fullSrc, 'embed');
                }
                var mPath = html.match(/playerPath\s*=\s*['"]([^'"]+)['"]/);
                if (mPath && mPath[1]) {
                    var cleanPathVar = mPath[1].replace(/\\u0026/gi, '&').replace(/\\\//g, '/').replace(/&amp;/g, '&').trim();
                    var fullPath = cleanPathVar.startsWith('http') ? cleanPathVar : (window.location.origin + (cleanPathVar.startsWith('/') ? '' : '/') + cleanPathVar);
                    addSource('provider-removed / provider-removed Stream', fullPath, 'embed');
                }
                var mPrefetch = html.match(/rel=["']prefetch["'][^>]+href=["']([^"']*stream\.php[^"']+)["']/i);
                if (mPrefetch && mPrefetch[1]) {
                    var cleanPre = mPrefetch[1].replace(/&amp;/g, '&').trim();
                    addSource('provider-removed Direct Embed', cleanPre, 'embed');
                }
                try {
                    var mStreamArr = html.match(/streamUrl\s*:\s*\[([^\]]+)\]/);
                    if (mStreamArr && mStreamArr[1]) {
                        var itemRe = /source\s*:\s*["']([^"']+)["']\s*,\s*url\s*:\s*["']([^"']+)["']/g;
                        var sm;
                        while ((sm = itemRe.exec(mStreamArr[1])) !== null) {
                            if (sm[2] && sm[2].startsWith('http')) {
                                addSource(sm[1] || 'Stream Server', sm[2], 'embed');
                            }
                        }
                    }
                } catch(_) {}

                var resolvedPageUrl = window.location.href;
                try {
                    var shareAttr = (document.body && document.body.getAttribute('data-share')) || '';
                    if (!shareAttr) {
                        var cmidNode = document.querySelector('[data-cmid]');
                        var cmidVal = cmidNode ? (cmidNode.getAttribute('data-cmid') || '').trim() : '';
                        if (cmidVal) shareAttr = window.location.origin + '/d/' + cmidVal;
                    }
                    if (shareAttr && shareAttr.indexOf('http') === 0 && (window.location.pathname || '').toLowerCase() === '/convert') {
                        resolvedPageUrl = shareAttr;
                    }
                } catch(_) {}

                return JSON.stringify({
                    pageUrl: resolvedPageUrl,
                    pageTitle: document.title || '',
                    sources: results
                });
            })()
        """.trimIndent()

        wv.evaluateJavascript(script) { result ->
            var finalUrl = fallbackUrl
            var finalTitle = fallbackTitle
            val sources = mutableListOf<DetectedMediaSource>()

            try {
                if (!result.isNullOrBlank() && result != "null") {
                    val clean = if (result.startsWith("\"") && result.endsWith("\"")) {
                        org.json.JSONTokener(result).nextValue() as? String ?: result
                    } else result
                    val json = JSONObject(clean)
                    val jsUrl = json.optString("pageUrl", "").trim()
                    val jsTitle = json.optString("pageTitle", "").trim()
                    if (jsUrl.isNotBlank()) finalUrl = jsUrl
                    if (jsTitle.isNotBlank()) finalTitle = jsTitle

                    val arr = json.optJSONArray("sources")
                    if (arr != null) {
                        for (i in 0 until arr.length()) {
                            val obj = arr.optJSONObject(i) ?: continue
                            val t = obj.optString("title", "Server ${i + 1}").trim()
                            val u = obj.optString("url", "").trim()
                            val type = obj.optString("type", "video").trim()
                            if (u.isNotBlank()) {
                                sources.add(DetectedMediaSource(t, u, type))
                            }
                        }
                    }
                }
            } catch (_: Exception) {}

            // Prepend / merge network-captured direct streams for this tab so extensionless or obfuscated JS players work universally
            val seenUrls = sources.map { it.url }.toMutableSet()
            val capturedDirect = mutableListOf<DetectedMediaSource>()
            synchronized(tabCapturedMedia) {
                activeTab?.let { t ->
                    tabCapturedMedia[t]?.forEach { cu ->
                        if (cu.isNotBlank() && seenUrls.add(cu) && !VideoResolverHelper.isAdOrPreviewVideoUrl(cu)) {
                            val label = when {
                                cu.contains(".m3u8", true) -> "HLS Stream Terdeteksi"
                                cu.contains(".mpd", true) -> "DASH Stream Terdeteksi"
                                cu.contains(".mp4", true) || cu.contains("provider-removed.", true) -> "Video HD Terdeteksi"
                                else -> "Stream Terdeteksi"
                            }
                            capturedDirect.add(DetectedMediaSource(label, cu, "direct"))
                        }
                    }
                }
            }
            val lastMedia = activeTab?.lastMediaUrl
            if (!lastMedia.isNullOrBlank() && seenUrls.add(lastMedia) && !VideoResolverHelper.isAdOrPreviewVideoUrl(lastMedia)) {
                val isDirect = VideoResolverHelper.isDirectMediaStream(lastMedia)
                if (isDirect || sources.isEmpty()) {
                    capturedDirect.add(DetectedMediaSource("Stream Terdeteksi", lastMedia, if (isDirect) "direct" else "embed"))
                }
            }
            if (capturedDirect.isNotEmpty()) {
                val hasCapturedProviderDDirect = capturedDirect.any {
                    it.url.contains("provider.example/api/public-", ignoreCase = true) ||
                    it.url.contains("player.provider.example/", ignoreCase = true)
                }
                val filteredSources = if (hasCapturedProviderDDirect) {
                    sources.filterNot { VideoResolverHelper.isProviderDEmbedUrl(it.url) }
                } else {
                    sources
                }
                val merged = ArrayList<DetectedMediaSource>(capturedDirect.size + filteredSources.size)
                merged.addAll(capturedDirect)
                merged.addAll(filteredSources)
                sources.clear()
                sources.addAll(merged)
            }

            callback(finalTitle, finalUrl, sources)
        }
    }

    private fun playChosenMediaSource(targetUrl: String, title: String, pageUrl: String) {
        val tab = TabManager.getActiveTab()
        tab?.webView?.evaluateJavascript("try { document.querySelectorAll('video').forEach(v => v.pause()); } catch(_) {}", null)

        if (targetUrl == "dynamic_click_play") {
            val tabWv = tab?.webView ?: return
            Toast.makeText(this, "⏳ Memuat pemutar bersih...", Toast.LENGTH_SHORT).show()
            val clickJs = """
                (function() {
                    var btn = document.querySelector('button[aria-label*="Play" i], button.rounded-full, .play-btn, .play-button, .vjs-big-play-button, #video-facade, [onclick*="loadVideo" i]');
                    if (btn) {
                        btn.click();
                        return 'clicked';
                    }
                    return 'not_found';
                })();
            """.trimIndent()
            tabWv.evaluateJavascript(clickJs) {
                var attempts = 0
                val handler = Handler(Looper.getMainLooper())
                val checkRunnable = object : Runnable {
                    override fun run() {
                        attempts++
                        tabWv.evaluateJavascript("""
                            (function() {
                                function isBadSrc(s) {
                                    var l = (s || '').toLowerCase();
                                    return !l || l.indexOf('about:blank') === 0 || l.indexOf('doubleclick') !== -1 ||
                                           l.indexOf('googleads') !== -1 || l.indexOf('adsterra') !== -1 ||
                                           l.indexOf('exoclick') !== -1 || l.indexOf('recaptcha') !== -1 ||
                                           l.indexOf('hcaptcha') !== -1 || l.indexOf('preroll') !== -1 || l.indexOf('/vast') !== -1;
                                }
                                var ifrs = document.querySelectorAll('#videoku iframe, #pembed iframe, .player_embed iframe, #player iframe, .player-area iframe, #embed-holder iframe, iframe[src*="embed" i], iframe[src*="player" i], iframe[src*="stream" i]');
                                for (var ii = 0; ii < ifrs.length; ii++) {
                                    var f = ifrs[ii];
                                    var s = f.src || f.getAttribute('src') || f.getAttribute('data-src') || '';
                                    if (!isBadSrc(s)) {
                                        var r = f.getBoundingClientRect();
                                        if (r.width >= 120 && r.height >= 80) return s;
                                    }
                                }
                                var vids = document.querySelectorAll('video');
                                var best = null;
                                for (var vi = 0; vi < vids.length; vi++) {
                                    var v = vids[vi];
                                    var vs = v.currentSrc || v.src || '';
                                    if (isBadSrc(vs)) continue;
                                    if (!best || (v.duration && isFinite(v.duration) && v.duration > (best.duration || 0))) best = v;
                                }
                                if (best && (best.currentSrc || best.src)) return best.currentSrc || best.src;
                                return '';
                            })();
                        """.trimIndent()) { streamSrcRaw ->
                            val cleanSrc = streamSrcRaw?.replace("\"", "")?.trim() ?: ""
                            if (cleanSrc.isNotBlank() && (cleanSrc.startsWith("http://") || cleanSrc.startsWith("https://"))) {
                                val defaultUa = tabWv.settings?.userAgentString
                                VideoResolverHelper.resolveAsync(cleanSrc, pageUrl, defaultUa) { resolvedUrl, _ ->
                                    VideoPlayerActivity.start(
                                        this@MainActivity,
                                        resolvedUrl,
                                        title,
                                        pageUrl,
                                        isPrivate = tab?.isPrivate == true || isCleanIncognitoMode
                                    )
                                }
                            } else if (attempts < 8) {
                                handler.postDelayed(this, 500)
                            } else {
                                VideoPlayerActivity.start(
                                    this@MainActivity,
                                    pageUrl,
                                    title,
                                    pageUrl,
                                    isPrivate = tab?.isPrivate == true || isCleanIncognitoMode
                                )
                            }
                        }
                    }
                }
                handler.postDelayed(checkRunnable, 600)
            }
            return
        }

        if (targetUrl.startsWith("dynamic_click:")) {
            val clickIdx = targetUrl.substringAfter("dynamic_click:").toIntOrNull() ?: 0
            val tabWv = tab?.webView ?: return
            Toast.makeText(this, "⏳ Menghubungkan ke $title...", Toast.LENGTH_SHORT).show()
            val clickJs = """
                (function() {
                    var tabs = document.querySelectorAll(
                        '.provider-removed_player_option, .serverplayer, .tabchs, .tabs1 li, [data-post][data-nume], .player-server-btn, .east_player_option, [data-embed], [data-url], #server li div, .server-item, .mirror-item, .play-btn, .mirrorstream li a, #select-server option'
                    );
                    if (tabs && tabs[$clickIdx]) {
                        tabs[$clickIdx].click();
                        return 'clicked';
                    }
                    return 'not_found';
                })();
            """.trimIndent()
            tabWv.evaluateJavascript(clickJs) {
                var attempts = 0
                val handler = Handler(Looper.getMainLooper())
                val checkIframeRunnable = object : Runnable {
                    override fun run() {
                        attempts++
                        tabWv.evaluateJavascript("""
                            (function() {
                                function isBadSrc(s) {
                                    var l = (s || '').toLowerCase();
                                    return !l || l.indexOf('about:blank') === 0 || l.indexOf('doubleclick') !== -1 ||
                                           l.indexOf('googleads') !== -1 || l.indexOf('adsterra') !== -1 ||
                                           l.indexOf('exoclick') !== -1 || l.indexOf('recaptcha') !== -1 ||
                                           l.indexOf('hcaptcha') !== -1 || l.indexOf('preroll') !== -1 || l.indexOf('/vast') !== -1;
                                }
                                var ifrs = document.querySelectorAll('#videoku iframe, #pembed iframe, .player_embed iframe, #player iframe, .player-area iframe, #embed-holder iframe, .provider-removedanime_player iframe, #playerku iframe, iframe[src*="embed" i], iframe[src*="player" i], iframe[src*="stream" i]');
                                for (var ii = 0; ii < ifrs.length; ii++) {
                                    var f = ifrs[ii];
                                    var s = f.src || f.getAttribute('src') || f.getAttribute('data-src') || f.getAttribute('data-litespeed-src') || '';
                                    if (!isBadSrc(s)) {
                                        var r = f.getBoundingClientRect();
                                        if (r.width >= 120 && r.height >= 80) return s;
                                    }
                                }
                                var vids = document.querySelectorAll('video');
                                var best = null;
                                for (var vi = 0; vi < vids.length; vi++) {
                                    var v = vids[vi];
                                    var vs = v.currentSrc || v.src || '';
                                    if (isBadSrc(vs)) continue;
                                    if (!best || (v.duration && isFinite(v.duration) && v.duration > (best.duration || 0))) best = v;
                                }
                                if (best && (best.currentSrc || best.src)) return best.currentSrc || best.src;
                                return '';
                            })();
                        """.trimIndent()) { iframeSrcRaw ->
                            val cleanSrc = iframeSrcRaw?.replace("\"", "")?.trim() ?: ""
                            if (cleanSrc.isNotBlank() && (cleanSrc.startsWith("http://") || cleanSrc.startsWith("https://"))) {
                                val defaultUa = tabWv.settings?.userAgentString
                                VideoResolverHelper.resolveAsync(cleanSrc, pageUrl, defaultUa) { resolvedUrl, _ ->
                                    VideoPlayerActivity.start(
                                        this@MainActivity,
                                        resolvedUrl,
                                        title,
                                        pageUrl,
                                        isPrivate = tab?.isPrivate == true || isCleanIncognitoMode
                                    )
                                }
                            } else if (attempts < 10) {
                                handler.postDelayed(this, 500)
                            } else {
                                VideoPlayerActivity.start(
                                    this@MainActivity,
                                    pageUrl,
                                    title,
                                    pageUrl,
                                    isPrivate = tab?.isPrivate == true || isCleanIncognitoMode
                                )
                            }
                        }
                    }
                }
                handler.postDelayed(checkIframeRunnable, 600)
            }
            return
        }

        if (VideoResolverHelper.isEmbedPlayerUrl(targetUrl)) {
            VideoPlayerActivity.start(
                this,
                targetUrl,
                title,
                pageUrl,
                isPrivate = tab?.isPrivate == true || isCleanIncognitoMode
            )
        } else {
            Toast.makeText(this, "Menyiapkan Pemutar Bersih Adenix...", Toast.LENGTH_SHORT).show()
            val defaultUa = tab?.webView?.settings?.userAgentString
            VideoResolverHelper.resolvePlayableAsync(targetUrl, pageUrl, defaultUa) { resolvedUrl, _, _ ->
                VideoPlayerActivity.start(
                    this,
                    resolvedUrl,
                    title,
                    pageUrl,
                    isPrivate = tab?.isPrivate == true || isCleanIncognitoMode
                )
            }
        }
    }

    private fun downloadChosenMediaSource(targetUrl: String, title: String, pageUrl: String) {
        val tab = TabManager.getActiveTab()
        val isYouTube = pageUrl.contains("youtube.com", ignoreCase = true) || pageUrl.contains("youtu.be", ignoreCase = true) ||
                        targetUrl.contains("youtube.com", ignoreCase = true) || targetUrl.contains("youtu.be", ignoreCase = true)
        if (isYouTube) {
            val videoId = VideoDownloadHelper.extractYouTubeId(pageUrl)
                .ifEmpty { VideoDownloadHelper.extractYouTubeId(targetUrl) }
            fetchAndShowYouTubeQualities(videoId, title, pageUrl, tab?.lastMediaUrl)
            return
        }

        if (targetUrl == "dynamic_click_play") {
            val tabWv = tab?.webView ?: return
            Toast.makeText(this, "⏳ Memeriksa media unduhan...", Toast.LENGTH_SHORT).show()
            val clickJs = """
                (function() {
                    var btn = document.querySelector('button[aria-label*="Play" i], button.rounded-full, .play-btn, .play-button, .vjs-big-play-button, #video-facade, [onclick*="loadVideo" i]');
                    if (btn) {
                        btn.click();
                        return 'clicked';
                    }
                    return 'not_found';
                })();
            """.trimIndent()
            tabWv.evaluateJavascript(clickJs) {
                var attempts = 0
                val handler = Handler(Looper.getMainLooper())
                val checkRunnable = object : Runnable {
                    override fun run() {
                        attempts++
                        tabWv.evaluateJavascript("""
                            (function() {
                                var ifr = document.querySelector('#videoku iframe, #pembed iframe, .player_embed iframe, #player iframe, .player-area iframe, #embed-holder iframe');
                                if (ifr) {
                                    var s = ifr.src || ifr.getAttribute('src') || ifr.getAttribute('data-src') || '';
                                    if (s && s.indexOf('about:blank') === -1) return new URL(s, window.location.href).href;
                                }
                                var v = document.querySelector('video');
                                if (v && (v.currentSrc || v.src)) return new URL(v.currentSrc || v.src, window.location.href).href;
                                return '';
                            })();
                        """.trimIndent()) { streamSrcRaw ->
                            val cleanRaw = streamSrcRaw?.replace("\"", "")?.trim() ?: ""
                            val clean = VideoResolverHelper.resolveAbsoluteUrl(cleanRaw, pageUrl)
                            if (clean.isNotBlank() && (clean.startsWith("http://") || clean.startsWith("https://"))) {
                                downloadChosenMediaSource(clean, title, pageUrl)
                            } else if (attempts < 8) {
                                handler.postDelayed(this, 500)
                            } else {
                                Toast.makeText(this@MainActivity, "Gagal mengambil tautan unduhan server", Toast.LENGTH_SHORT).show()
                            }
                        }
                    }
                }
                handler.postDelayed(checkRunnable, 600)
            }
            return
        }

        if (targetUrl.startsWith("dynamic_click:")) {
            val clickIdx = targetUrl.substringAfter("dynamic_click:").toIntOrNull() ?: 0
            val tabWv = tab?.webView ?: return
            Toast.makeText(this, "⏳ Memeriksa server unduhan $title...", Toast.LENGTH_SHORT).show()
            val clickJs = """
                (function() {
                    var tabs = document.querySelectorAll(
                        '.provider-removed_player_option, .serverplayer, .tabchs, .tabs1 li, [data-post][data-nume], .player-server-btn, .east_player_option, #server li div, .server-item, .mirror-item, .play-btn, .mirrorstream li a, #select-server option'
                    );
                    if (tabs && tabs[$clickIdx]) {
                        tabs[$clickIdx].click();
                        return 'clicked';
                    }
                    return 'not_found';
                })();
            """.trimIndent()
            tabWv.evaluateJavascript(clickJs) {
                var attempts = 0
                val handler = Handler(Looper.getMainLooper())
                val checkRunnable = object : Runnable {
                    override fun run() {
                        attempts++
                        tabWv.evaluateJavascript("""
                            (function() {
                                var ifr = document.querySelector('#videoku iframe, #pembed iframe, .player_embed iframe, #player iframe, .player-area iframe, #embed-holder iframe');
                                if (ifr) {
                                    var s = ifr.src || ifr.getAttribute('src') || ifr.getAttribute('data-src') || '';
                                    if (s && s.indexOf('about:blank') === -1) return new URL(s, window.location.href).href;
                                }
                                var v = document.querySelector('video');
                                if (v && (v.currentSrc || v.src)) {
                                    return new URL(v.currentSrc || v.src, window.location.href).href;
                                }
                                return '';
                            })();
                        """.trimIndent()) { streamSrcRaw ->
                            val cleanRaw = streamSrcRaw?.replace("\"", "")?.trim() ?: ""
                            val clean = VideoResolverHelper.resolveAbsoluteUrl(cleanRaw, pageUrl)
                            if (clean.isNotBlank() && (clean.startsWith("http://") || clean.startsWith("https://"))) {
                                downloadChosenMediaSource(clean, title, pageUrl)
                            } else if (attempts < 10) {
                                handler.postDelayed(this, 500)
                            } else {
                                Toast.makeText(this@MainActivity, "Gagal mengambil tautan unduhan server", Toast.LENGTH_SHORT).show()
                            }
                        }
                    }
                }
                handler.postDelayed(checkRunnable, 600)
            }
            return
        }

        val normalizedTarget = VideoResolverHelper.resolveAbsoluteUrl(targetUrl, pageUrl)
        val lowerTarget = normalizedTarget.lowercase()
        val isConfirmedDirectCdn = VideoResolverHelper.isDirectMediaStream(normalizedTarget) &&
            (lowerTarget.contains("googlevideo.com") || lowerTarget.contains("provider.example") || lowerTarget.contains("cdn.provider-removed.com"))
        if (isConfirmedDirectCdn) {
            showVideoDownloadDialog(normalizedTarget, pageUrl, title)
        } else {
            Toast.makeText(this, "Memeriksa tautan unduhan...", Toast.LENGTH_SHORT).show()
            val defaultUa = tab?.webView?.settings?.userAgentString
            VideoResolverHelper.resolvePlayableAsync(normalizedTarget, pageUrl, defaultUa) { resolvedRaw, _, isDirect ->
                val resolvedUrl = VideoResolverHelper.resolveAbsoluteUrl(resolvedRaw, pageUrl)
                if (isDirect) {
                    showVideoDownloadDialog(resolvedUrl, pageUrl, title)
                } else if (!tab?.lastMediaUrl.isNullOrBlank() && VideoResolverHelper.isDirectMediaStream(tab!!.lastMediaUrl!!)) {
                    showVideoDownloadDialog(tab.lastMediaUrl!!, pageUrl, title)
                } else if (isDownloadUrl(resolvedUrl)) {
                    val effectiveReferer = VideoResolverHelper.getEffectiveReferer(resolvedUrl, pageUrl)
                    DownloadManagerHelper.download(this, resolvedUrl, defaultUa, null, null, effectiveReferer)
                    Toast.makeText(this, "⬇️ Memulai unduhan...", Toast.LENGTH_SHORT).show()
                } else if (resolvedUrl == pageUrl || (!resolvedUrl.startsWith("http://") && !resolvedUrl.startsWith("https://"))) {
                    Toast.makeText(this, "Sumber stream video belum terdeteksi. Putar video di pemutar sejenak lalu klik Unduh lagi.", Toast.LENGTH_LONG).show()
                } else {
                    Toast.makeText(this, "Sumber video langsung belum ditemukan. Putar video di pemutar sejenak lalu coba unduh lagi.", Toast.LENGTH_LONG).show()
                }
            }
        }
    }

    private fun showBrowserMenu(anchor: View) {
        val view = LayoutInflater.from(this).inflate(R.layout.dialog_browser_menu, null)
        val dm = resources.displayMetrics
        val popupWidth = (290 * dm.density).toInt()

        val popup = PopupWindow(
            view,
            popupWidth,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            true
        )
        popup.elevation = 24f
        popup.isOutsideTouchable = true
        popup.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))

        // Top action bar buttons
        val btnBack = view.findViewById<ImageButton>(R.id.btnMenuBack)
        val btnForward = view.findViewById<ImageButton>(R.id.btnMenuForward)
        val btnBookmark = view.findViewById<ImageButton>(R.id.btnMenuBookmark)
        val btnDownload = view.findViewById<ImageButton>(R.id.btnMenuDownload)
        val btnRefresh = view.findViewById<ImageButton>(R.id.btnMenuRefresh)

        val activeTab = TabManager.getActiveTab()
        val webView = activeTab?.webView

        btnBack.alpha = if (webView?.canGoBack() == true) 1.0f else 0.4f
        btnForward.alpha = if (webView?.canGoForward() == true) 1.0f else 0.4f

        btnBack.setOnClickListener {
            popup.dismiss()
            if (webView?.canGoBack() == true) webView.goBack() else onBackPressedDispatcher.onBackPressed()
        }

        btnForward.setOnClickListener {
            popup.dismiss()
            if (webView?.canGoForward() == true) webView.goForward()
        }

        val curMenuUrl = activeTab?.url ?: webView?.url ?: ""
        val isCurrentBookmarked = BookmarkManager.isBookmarked(this, curMenuUrl)
        btnBookmark.setImageResource(if (isCurrentBookmarked) R.drawable.ic_star_filled else R.drawable.ic_bookmark)
        btnBookmark.setOnClickListener {
            popup.dismiss()
            val url = activeTab?.url ?: webView?.url ?: ""
            if (url.isNotBlank() && !url.startsWith("adenix://") && !url.startsWith("about:") && !url.startsWith("file:///")) {
                val title = webView?.title?.ifBlank { url } ?: url
                val isSaved = BookmarkManager.isBookmarked(this, url)
                if (isSaved) {
                    BookmarkManager.removeBookmark(this, url)
                    Toast.makeText(this, "Dihapus dari Markah", Toast.LENGTH_SHORT).show()
                } else {
                    BookmarkManager.addBookmark(this, title, url)
                    Toast.makeText(this, "Ditambahkan ke Markah: $title", Toast.LENGTH_SHORT).show()
                }
                updateBookmarkButtonState()
            } else {
                Toast.makeText(this, "Halaman ini tidak dapat disimpan ke markah", Toast.LENGTH_SHORT).show()
            }
        }

        btnDownload.setOnClickListener {
            popup.dismiss()
            showDownloadsDialog()
        }

        btnRefresh.setOnClickListener {
            popup.dismiss()
            webView?.reload()
        }

        // List Items
        view.findViewById<View>(R.id.itemMenuNewTab).setOnClickListener {
            popup.dismiss()
            val newTab = TabManager.createTab("adenix://newtab")
            switchToTab(newTab)
        }

        view.findViewById<View>(R.id.itemMenuNewPrivateTab).setOnClickListener {
            popup.dismiss()
            val newTab = TabManager.createTab("adenix://newtab", isPrivate = true)
            switchToTab(newTab)
            Toast.makeText(this, "Mode Privat Aktif", Toast.LENGTH_SHORT).show()
        }

        view.findViewById<View>(R.id.itemMenuCleanIncognito)?.setOnClickListener {
            popup.dismiss()
            openCleanIncognito()
        }

        val itemProfiles = view.findViewById<View>(R.id.itemMenuProfiles)
        val tvProfileBadge = view.findViewById<TextView>(R.id.tvMenuProfileBadge)
        if (isCleanIncognitoMode) {
            itemProfiles?.visibility = View.GONE
        } else {
            val activeProfile = ProfileManager.getActiveProfile(this)
            val displayName = ProfileManager.getDisplayName(this, activeProfile)
            val lockMark = if (activeProfile.isLocked) " 🔒" else ""
            tvProfileBadge?.text = "${activeProfile.avatarEmoji} $displayName$lockMark"
            itemProfiles?.setOnClickListener {
                popup.dismiss()
                showProfilesDialog()
            }
        }

        val cbAntiBlock = view.findViewById<CheckBox>(R.id.cbMenuAntiBlock)
        cbAntiBlock.isChecked = AntiBlockEngine.isEnabled
        view.findViewById<View>(R.id.itemMenuAntiBlock).setOnClickListener {
            val newState = !AntiBlockEngine.isEnabled
            AntiBlockEngine.setEnabled(newState)
            cbAntiBlock.isChecked = newState
            updateAntiBlockUi()
            webView?.reload()
        }

        val cbShields = view.findViewById<CheckBox>(R.id.cbMenuShields)
        cbShields.isChecked = ShieldsEngine.isEnabled
        view.findViewById<View>(R.id.itemMenuShields).setOnClickListener {
            val newState = !ShieldsEngine.isEnabled
            ShieldsEngine.setEnabled(newState)
            syncAllTabsYouTubeDocStartScripts()
            cbShields.isChecked = newState
            webView?.reload()
        }

        view.findViewById<View>(R.id.itemMenuHistory).setOnClickListener {
            popup.dismiss()
            showHistoryDialog()
        }

        view.findViewById<View>(R.id.itemMenuVideoHistory)?.setOnClickListener {
            popup.dismiss()
            showVideoHistoryDialog()
        }

        view.findViewById<View>(R.id.itemMenuClearData).setOnClickListener {
            popup.dismiss()
            AlertDialog.Builder(this)
                .setTitle("Bersihkan Data Menjelajah")
                .setMessage("Hapus riwayat penjelajahan, kuki situs, dan cache memori?")
                .setPositiveButton("Bersihkan Semua") { _, _ ->
                    if (isCleanIncognitoMode) {
                        wipeCleanIncognitoStorage(true)
                        Toast.makeText(this, getString(R.string.clean_incognito_cleared_toast), Toast.LENGTH_SHORT).show()
                    } else {
                        CookieManager.getInstance().removeAllCookies(null)
                        WebStorage.getInstance().deleteAllData()
                        activeTab?.webView?.clearCache(true)
                        HistoryManager.clearAll(this)
                        Toast.makeText(this, "Riwayat, kuki & cache telah dibersihkan!", Toast.LENGTH_SHORT).show()
                    }
                }
                .setNegativeButton("Batal", null)
                .show()
        }

        val itemCleanPlayer = view.findViewById<View>(R.id.itemMenuCleanPlayer)
        val hasMediaUrl = !activeTab?.lastMediaUrl.isNullOrBlank()
        itemCleanPlayer.visibility = if (hasMediaUrl) View.VISIBLE else View.GONE
        itemCleanPlayer.setOnClickListener {
            popup.dismiss()
            val mediaUrl = activeTab?.lastMediaUrl
            if (!mediaUrl.isNullOrBlank()) {
                webView?.evaluateJavascript("try { document.querySelectorAll('video').forEach(v => v.pause()); } catch(_) {}", null)
                VideoPlayerActivity.start(
                    this,
                    mediaUrl,
                    activeTab?.title,
                    activeTab?.url,
                    isPrivate = activeTab?.isPrivate == true || isCleanIncognitoMode
                )
            }
        }

        view.findViewById<View>(R.id.itemMenuDownloads).setOnClickListener {
            popup.dismiss()
            showDownloadsDialog()
        }

        view.findViewById<View>(R.id.itemMenuBookmarks).setOnClickListener {
            popup.dismiss()
            showBookmarksDialog()
        }

        view.findViewById<View>(R.id.itemMenuShare).setOnClickListener {
            popup.dismiss()
            val curUrl = webView?.url ?: activeTab?.url ?: ""
            if (curUrl.isNotBlank() && !curUrl.startsWith("adenix://") && !curUrl.startsWith("file:///")) {
                val shareIntent = Intent(Intent.ACTION_SEND).apply {
                    type = "text/plain"
                    putExtra(Intent.EXTRA_TEXT, curUrl)
                }
                startActivity(Intent.createChooser(shareIntent, "Bagikan Tautan"))
            } else {
                Toast.makeText(this, "Tidak ada tautan untuk dibagikan", Toast.LENGTH_SHORT).show()
            }
        }

        view.findViewById<View>(R.id.itemMenuFindInPage).setOnClickListener {
            popup.dismiss()
            showFindInPageDialog()
        }

        view.findViewById<View>(R.id.itemMenuReaderMode)?.setOnClickListener {
            popup.dismiss()
            toggleReaderMode()
        }

        view.findViewById<View>(R.id.itemMenuTranslate)?.setOnClickListener {
            popup.dismiss()
            showTranslatePageDialog()
        }

        val prefs = ProfileManager.getProfilePrefs(this)
        val cbMenuBgPlayback = view.findViewById<CheckBox>(R.id.cbMenuBgPlayback)
        var isBg = prefs.getBoolean("pref_background_playback", true)
        cbMenuBgPlayback.isChecked = isBg
        view.findViewById<View>(R.id.itemMenuBgPlayback).setOnClickListener {
            isBg = !isBg
            cbMenuBgPlayback.isChecked = isBg
            prefs.edit().putBoolean("pref_background_playback", isBg).apply()
            Toast.makeText(this, if (isBg) "Putar di latar belakang AKTIF" else "Putar di latar belakang NONAKTIF", Toast.LENGTH_SHORT).show()
            if (isBg) {
                activeTab?.webView?.let { injectBackgroundPlaybackScript(it) }
            }
        }

        val cbMenuOpenNewTab = view.findViewById<CheckBox>(R.id.cbMenuOpenNewTab)
        var isOpenNewTab = prefs.getBoolean("pref_allow_open_new_tab", true)
        cbMenuOpenNewTab.isChecked = isOpenNewTab
        view.findViewById<View>(R.id.itemMenuOpenNewTab).setOnClickListener {
            isOpenNewTab = !isOpenNewTab
            cbMenuOpenNewTab.isChecked = isOpenNewTab
            prefs.edit().putBoolean("pref_allow_open_new_tab", isOpenNewTab).apply()
            TabManager.tabs.forEach { t ->
                t.webView?.let { injectAdDefuserScript(it) }
            }
            Toast.makeText(this, if (isOpenNewTab) "Buka di tab baru AKTIF" else "Buka di tab baru NONAKTIF (buka di tab ini)", Toast.LENGTH_SHORT).show()
        }

        val cbDesktopSite = view.findViewById<CheckBox>(R.id.cbMenuDesktopSite)
        cbDesktopSite.isChecked = isDesktopMode
        view.findViewById<View>(R.id.itemMenuDesktopSite).setOnClickListener {
            isDesktopMode = !isDesktopMode
            cbDesktopSite.isChecked = isDesktopMode
            activeTab?.let { tab ->
                tab.webView?.settings?.let { s ->
                    s.userAgentString = if (isDesktopMode) {
                        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36"
                    } else {
                        null
                    }
                }
                tab.webView?.reload()
            }
        }

        view.findViewById<View>(R.id.itemMenuSettings).setOnClickListener {
            popup.dismiss()
            startActivity(Intent(this, SettingsActivity::class.java))
        }

        view.findViewById<View>(R.id.itemMenuAbout).setOnClickListener {
            popup.dismiss()
            AlertDialog.Builder(this)
                .setTitle("Tentang Adenix Browser")
                .setMessage("Adenix Browser Mobile v${BuildConfig.VERSION_NAME}\n\nPengembang: Adenix\nSitus Web Resmi: https://adenix.biz.id\n\nBrowser Cepat, Irit RAM, Bebas Iklan & Anti-Blokir untuk Android.")
                .setPositiveButton("Periksa Pembaruan") { _, _ ->
                    AppUpdateManager.checkUpdate(this, isManual = true)
                }
                .setNeutralButton("Kunjungi Website") { _, _ ->
                    loadQueryOrUrl("https://adenix.biz.id")
                }
                .setNegativeButton("Tutup", null)
                .show()
        }

        val xOffset = (12 * dm.density).toInt()
        val yOffset = (62 * dm.density).toInt()
        popup.showAtLocation(binding.root, Gravity.BOTTOM or Gravity.END, xOffset, yOffset)
    }

    private fun showFindInPageDialog() {
        val activeTab = TabManager.getActiveTab() ?: return
        val webView = activeTab.webView ?: return
        val input = EditText(this).apply {
            hint = "Ketik teks untuk dicari di halaman..."
            setTextColor(ContextCompat.getColor(this@MainActivity, R.color.text_primary_dark))
            setHintTextColor(ContextCompat.getColor(this@MainActivity, R.color.text_secondary_dark))
            setSingleLine(true)
            imeOptions = EditorInfo.IME_ACTION_SEARCH
        }
        val container = android.widget.FrameLayout(this).apply {
            setPadding((16 * resources.displayMetrics.density).toInt(), 0, (16 * resources.displayMetrics.density).toInt(), 0)
            addView(input)
        }

        val dialog = AlertDialog.Builder(this)
            .setTitle("Cari di Halaman")
            .setView(container)
            .setPositiveButton("Cari") { _, _ ->
                val query = input.text.toString().trim()
                if (query.isNotEmpty()) {
                    webView.findAllAsync(query)
                }
            }
            .setNeutralButton("Berikutnya") { _, _ ->
                webView.findNext(true)
            }
            .setNegativeButton("Selesai") { _, _ ->
                webView.clearMatches()
            }
            .create()

        input.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                val q = s?.toString()?.trim() ?: ""
                if (q.isNotEmpty()) webView.findAllAsync(q) else webView.clearMatches()
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        dialog.show()
    }

    private fun toggleReaderMode() {
        val activeTab = TabManager.getActiveTab() ?: return
        val webView = activeTab.webView ?: return
        val curUrl = webView.url ?: activeTab.url
        if (curUrl.isBlank() || curUrl.startsWith("adenix://") || curUrl.startsWith("file:///")) {
            Toast.makeText(this, "Buka artikel web terlebih dahulu", Toast.LENGTH_SHORT).show()
            return
        }
        try {
            val js = assets.open("reader_mode.js").bufferedReader().use { it.readText() }
            webView.evaluateJavascript(js) { res ->
                if (res != null && res.contains("no_article")) {
                    runOnUiThread {
                        Toast.makeText(this, "Konten artikel tidak mencukupi untuk Mode Baca", Toast.LENGTH_SHORT).show()
                    }
                }
            }
        } catch (e: Exception) {
            Toast.makeText(this, "Gagal memuat Mode Baca", Toast.LENGTH_SHORT).show()
        }
    }

    private fun showTranslatePageDialog() {
        val activeTab = TabManager.getActiveTab() ?: return
        val webView = activeTab.webView ?: return
        val curUrl = webView.url ?: activeTab.url
        if (curUrl.isBlank() || curUrl.startsWith("adenix://") || curUrl.startsWith("file:///")) {
            Toast.makeText(this, "Buka halaman web terlebih dahulu", Toast.LENGTH_SHORT).show()
            return
        }
        val labels = arrayOf(
            "🇮🇩 Bahasa Indonesia",
            "🇬🇧 English",
            "🇯🇵 日本語 (Japanese)",
            "🇨🇳 简体中文 (Chinese)",
            "🇸🇦 العربية (Arabic)",
            "🇪🇸 Español (Spanish)",
            "🇰🇷 한국어 (Korean)",
            "↺ Tampilkan Bahasa Asli (Reload)"
        )
        val codes = arrayOf("id", "en", "ja", "zh-CN", "ar", "es", "ko", "__restore__")
        AlertDialog.Builder(this)
            .setTitle("🌐 Terjemahkan Halaman")
            .setItems(labels) { _, which ->
                val target = codes[which]
                if (target == "__restore__") {
                    webView.reload()
                } else {
                    val safeLang = target.replace("'", "")
                    val translateJs = """
                        (function() {
                          try {
                            document.cookie = 'googtrans=/auto/$safeLang; path=/';
                            if (!document.getElementById('adenix_gt_elem')) {
                              var d = document.createElement('div');
                              d.id = 'adenix_gt_elem';
                              d.style.display = 'none';
                              document.body.appendChild(d);
                              window.__adenixGtCb = function() {
                                try {
                                  new google.translate.TranslateElement({pageLanguage:'auto',includedLanguages:'$safeLang',autoDisplay:false}, 'adenix_gt_elem');
                                  setTimeout(function(){
                                    var sel = document.querySelector('#adenix_gt_elem select');
                                    if (sel) { sel.value = '$safeLang'; sel.dispatchEvent(new Event('change')); }
                                  }, 450);
                                } catch(_) {}
                              };
                              var s = document.createElement('script');
                              s.src = 'https://translate.google.com/translate_a/element.js?cb=__adenixGtCb';
                              document.head.appendChild(s);
                            } else {
                              var sel = document.querySelector('#adenix_gt_elem select');
                              if (sel) { sel.value = '$safeLang'; sel.dispatchEvent(new Event('change')); }
                            }
                          } catch(e) {}
                        })();
                    """.trimIndent()
                    webView.evaluateJavascript(translateJs, null)
                }
            }
            .setNegativeButton("Batal", null)
            .show()
    }

    private fun showDownloadsDialog() {
        val dialogView = LayoutInflater.from(this).inflate(R.layout.dialog_downloads, null)
        val etSearch = dialogView.findViewById<EditText>(R.id.etDownloadsSearch)
        val lvDownloads = dialogView.findViewById<ListView>(R.id.lvDownloads)
        val tvEmpty = dialogView.findViewById<TextView>(R.id.tvEmptyDownloads)
        val btnClear = dialogView.findViewById<TextView>(R.id.btnClearDownloads)
        val btnClose = dialogView.findViewById<ImageView>(R.id.btnCloseDownloads)

        val dialog = AlertDialog.Builder(this)
            .setView(dialogView)
            .create()

        dialog.window?.setBackgroundDrawableResource(android.R.color.transparent)

        val rowsList = mutableListOf<Any>() // DownloadTask (active) or DownloadHistoryItem (completed)

        class DownloadsAdapter : BaseAdapter() {
            override fun getCount(): Int = rowsList.size
            override fun getItem(position: Int): Any = rowsList[position]
            override fun getItemId(position: Int): Long = when (val row = rowsList[position]) {
                is DownloadTask -> -row.id.toLong()
                is DownloadHistoryItem -> row.id
                else -> position.toLong()
            }

            override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
                val view = convertView ?: LayoutInflater.from(parent?.context)
                    .inflate(R.layout.item_download, parent, false)
                val row = rowsList[position]

                val tvFilename = view.findViewById<TextView>(R.id.tvDownloadFilename)
                val tvDetails = view.findViewById<TextView>(R.id.tvDownloadDetails)
                val pbProgress = view.findViewById<android.widget.ProgressBar>(R.id.pbDownloadProgress)
                val tvUrl = view.findViewById<TextView>(R.id.tvDownloadUrl)
                val btnShare = view.findViewById<ImageView>(R.id.btnShareDownload)
                val btnDelete = view.findViewById<ImageView>(R.id.btnDeleteDownload)

                if (row is DownloadTask) {
                    tvFilename.text = row.filename
                    val pct = row.progressPercent
                    val dlStr = DownloadManagerHelper.formatBytes(row.downloadedBytes)
                    val totStr = if (row.totalBytes > 0L) DownloadManagerHelper.formatBytes(row.totalBytes) else ""
                    val pctPart = if (pct >= 0) "$pct%" else "..."
                    val sizePart = if (totStr.isNotEmpty()) "$dlStr / $totStr" else dlStr
                    tvDetails.text = "${row.statusText} • $pctPart ($sizePart)"
                    tvDetails.setTextColor(ContextCompat.getColor(this@MainActivity, R.color.accent))
                    pbProgress.visibility = View.VISIBLE
                    if (pct >= 0) {
                        pbProgress.isIndeterminate = false
                        pbProgress.progress = pct.coerceIn(0, 100)
                    } else {
                        pbProgress.isIndeterminate = true
                    }
                    tvUrl.text = row.url
                    btnShare.visibility = View.GONE
                    btnDelete.setImageResource(R.drawable.ic_close)
                    btnDelete.contentDescription = "Batalkan unduhan"
                    view.setOnClickListener(null)
                    btnShare.setOnClickListener(null)
                    btnDelete.setOnClickListener {
                        DownloadManagerHelper.cancelDownload(this@MainActivity, row.id)
                        rowsList.remove(row)
                        notifyDataSetChanged()
                        tvEmpty.visibility = if (rowsList.isEmpty()) View.VISIBLE else View.GONE
                        lvDownloads.visibility = if (rowsList.isEmpty()) View.GONE else View.VISIBLE
                    }
                } else if (row is DownloadHistoryItem) {
                    tvFilename.text = row.filename
                    val sizeStr = DownloadManagerHelper.formatBytes(row.fileSize)
                    val timeStr = HistoryManager.formatTime(row.timestamp)
                    tvDetails.text = "$sizeStr • $timeStr"
                    tvDetails.setTextColor(ContextCompat.getColor(this@MainActivity, R.color.text_secondary_dark))
                    pbProgress.visibility = View.GONE
                    tvUrl.text = row.url
                    btnShare.visibility = View.VISIBLE
                    btnDelete.setImageResource(R.drawable.ic_trash)
                    btnDelete.contentDescription = "Hapus riwayat unduhan"

                    view.setOnClickListener {
                        openDownloadedItem(row)
                    }

                    btnShare.setOnClickListener {
                        shareDownloadedItem(row)
                    }

                    btnDelete.setOnClickListener {
                        AlertDialog.Builder(this@MainActivity)
                            .setTitle("Hapus Unduhan")
                            .setMessage("Hapus '${row.filename}' dari riwayat unduhan?")
                            .setPositiveButton("Hapus") { _, _ ->
                                Thread {
                                    DownloadHistoryManager.deleteDownload(this@MainActivity, row.id, false)
                                    val refreshed = DownloadHistoryManager.getDownloads(this@MainActivity, etSearch.text?.toString())
                                    val active = DownloadManagerHelper.getActiveTasks()
                                    runOnUiThread {
                                        rowsList.clear()
                                        rowsList.addAll(active)
                                        rowsList.addAll(refreshed)
                                        notifyDataSetChanged()
                                        tvEmpty.visibility = if (rowsList.isEmpty()) View.VISIBLE else View.GONE
                                        lvDownloads.visibility = if (rowsList.isEmpty()) View.GONE else View.VISIBLE
                                        btnClear.visibility = if (refreshed.isEmpty()) View.GONE else View.VISIBLE
                                    }
                                }.start()
                            }
                            .setNeutralButton("Hapus Beserta Berkas") { _, _ ->
                                Thread {
                                    DownloadHistoryManager.deleteDownload(this@MainActivity, row.id, true)
                                    val refreshed = DownloadHistoryManager.getDownloads(this@MainActivity, etSearch.text?.toString())
                                    val active = DownloadManagerHelper.getActiveTasks()
                                    runOnUiThread {
                                        rowsList.clear()
                                        rowsList.addAll(active)
                                        rowsList.addAll(refreshed)
                                        notifyDataSetChanged()
                                        tvEmpty.visibility = if (rowsList.isEmpty()) View.VISIBLE else View.GONE
                                        lvDownloads.visibility = if (rowsList.isEmpty()) View.GONE else View.VISIBLE
                                        btnClear.visibility = if (refreshed.isEmpty()) View.GONE else View.VISIBLE
                                    }
                                }.start()
                            }
                            .setNegativeButton("Batal", null)
                            .show()
                    }
                }

                return view
            }
        }

        val adapter = DownloadsAdapter()
        lvDownloads.adapter = adapter
        var lastActiveIds: List<Int> = emptyList()

        fun refreshList(query: String? = null) {
            Thread {
                val q = query?.trim() ?: ""
                val active = DownloadManagerHelper.getActiveTasks().filter {
                    q.isEmpty() || it.filename.contains(q, ignoreCase = true) || it.url.contains(q, ignoreCase = true)
                }
                val data = DownloadHistoryManager.getDownloads(this, query)
                runOnUiThread {
                    lastActiveIds = active.map { it.id }
                    rowsList.clear()
                    rowsList.addAll(active)
                    rowsList.addAll(data)
                    if (rowsList.isEmpty()) {
                        tvEmpty.visibility = View.VISIBLE
                        lvDownloads.visibility = View.GONE
                        btnClear.visibility = View.GONE
                    } else {
                        tvEmpty.visibility = View.GONE
                        lvDownloads.visibility = View.VISIBLE
                        btnClear.visibility = if (data.isEmpty()) View.GONE else View.VISIBLE
                    }
                    adapter.notifyDataSetChanged()
                }
            }.start()
        }

        refreshList()

        val progressHandler = Handler(Looper.getMainLooper())
        val progressTicker = object : Runnable {
            override fun run() {
                if (!dialog.isShowing) return
                val q = etSearch.text?.toString()?.trim() ?: ""
                val currentActive = DownloadManagerHelper.getActiveTasks().filter {
                    q.isEmpty() || it.filename.contains(q, ignoreCase = true) || it.url.contains(q, ignoreCase = true)
                }
                val currentIds = currentActive.map { it.id }
                if (currentIds != lastActiveIds) {
                    refreshList(etSearch.text?.toString())
                } else if (currentActive.isNotEmpty()) {
                    adapter.notifyDataSetChanged()
                }
                progressHandler.postDelayed(this, 400L)
            }
        }
        progressHandler.postDelayed(progressTicker, 400L)

        dialog.setOnDismissListener {
            progressHandler.removeCallbacks(progressTicker)
        }

        etSearch.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                refreshList(s?.toString())
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        btnClear.setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle("Hapus Semua Riwayat Unduhan")
                .setMessage("Kosongkan semua daftar riwayat unduhan?")
                .setPositiveButton("Hapus Semua") { _, _ ->
                    Thread {
                        DownloadHistoryManager.clearAll(this)
                        runOnUiThread { refreshList(etSearch.text?.toString()) }
                    }.start()
                }
                .setNegativeButton("Batal", null)
                .show()
        }

        btnClose.setOnClickListener {
            dialog.dismiss()
        }

        dialog.show()
    }

    private fun openDownloadedItem(item: DownloadHistoryItem) {
        try {
            val targetUri = if (item.filePath.startsWith("content://")) {
                Uri.parse(item.filePath)
            } else {
                val file = File(item.filePath)
                if (!file.exists()) {
                    Toast.makeText(this, "Berkas tidak ditemukan atau telah dipindahkan", Toast.LENGTH_SHORT).show()
                    return
                }
                FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
            }

            val intent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(targetUri, item.mimeType)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            startActivity(intent)
        } catch (e: Exception) {
            Toast.makeText(this, "Tidak ada aplikasi untuk membuka berkas ini", Toast.LENGTH_SHORT).show()
        }
    }

    private fun shareDownloadedItem(item: DownloadHistoryItem) {
        try {
            val targetUri = if (item.filePath.startsWith("content://")) {
                Uri.parse(item.filePath)
            } else {
                val file = File(item.filePath)
                FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
            }
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = item.mimeType
                putExtra(Intent.EXTRA_STREAM, targetUri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            startActivity(Intent.createChooser(intent, "Bagikan Berkas"))
        } catch (e: Exception) {
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = "text/plain"
                putExtra(Intent.EXTRA_TEXT, item.url)
            }
            startActivity(Intent.createChooser(intent, "Bagikan Tautan Unduhan"))
        }
    }

    private fun updateBookmarkButtonState() {
        val activeTab = TabManager.getActiveTab()
        val url = activeTab?.url ?: activeTab?.webView?.url ?: ""
        val isSaved = BookmarkManager.isBookmarked(this, url)
        if (isSaved) {
            binding.ivBookmarkStar.setImageResource(R.drawable.ic_star_filled)
        } else {
            binding.ivBookmarkStar.setImageResource(R.drawable.ic_star_outline)
        }
    }

    private fun showBookmarksDialog() {
        val dialogView = LayoutInflater.from(this).inflate(R.layout.dialog_bookmarks, null)
        val etSearch = dialogView.findViewById<EditText>(R.id.etBookmarkSearch)
        val lvBookmarks = dialogView.findViewById<ListView>(R.id.lvBookmarks)
        val tvEmpty = dialogView.findViewById<TextView>(R.id.tvEmptyBookmarks)
        val btnClear = dialogView.findViewById<TextView>(R.id.btnClearBookmarks)
        val btnClose = dialogView.findViewById<ImageView>(R.id.btnCloseBookmarks)

        val dialog = AlertDialog.Builder(this)
            .setView(dialogView)
            .create()

        dialog.window?.setBackgroundDrawableResource(android.R.color.transparent)

        val allBookmarks = BookmarkManager.getAllBookmarks(this).toMutableList()
        val bookmarksList = allBookmarks.toMutableList()

        fun refreshBookmarkVisibility() {
            val q = etSearch?.text?.toString()?.trim().orEmpty()
            tvEmpty.text = if (allBookmarks.isNotEmpty() && q.isNotEmpty()) {
                getString(R.string.empty_bookmarks_no_match, q)
            } else {
                getString(R.string.empty_bookmarks_detail)
            }
            tvEmpty.visibility = if (bookmarksList.isEmpty()) View.VISIBLE else View.GONE
            lvBookmarks.visibility = if (bookmarksList.isEmpty()) View.GONE else View.VISIBLE
            btnClear.visibility = if (allBookmarks.isEmpty()) View.GONE else View.VISIBLE
        }

        class BookmarkAdapter : BaseAdapter() {
            override fun getCount(): Int = bookmarksList.size
            override fun getItem(position: Int): Any = bookmarksList[position]
            override fun getItemId(position: Int): Long = position.toLong()

            override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
                val row = convertView ?: LayoutInflater.from(parent?.context).inflate(R.layout.item_bookmark, parent, false)
                val item = bookmarksList[position]

                val tvTitle = row.findViewById<TextView>(R.id.tvBookmarkTitle)
                val tvUrl = row.findViewById<TextView>(R.id.tvBookmarkUrl)
                val btnDelete = row.findViewById<ImageView>(R.id.btnDeleteBookmark)

                tvTitle.text = item.title
                tvUrl.text = item.url

                row.setOnClickListener {
                    loadQueryOrUrl(item.url)
                    dialog.dismiss()
                }

                btnDelete.setOnClickListener {
                    BookmarkManager.removeById(this@MainActivity, item.id)
                    allBookmarks.removeAll { it.id == item.id }
                    bookmarksList.removeAll { it.id == item.id }
                    notifyDataSetChanged()
                    refreshBookmarkVisibility()
                    updateBookmarkButtonState()
                    Toast.makeText(this@MainActivity, getString(R.string.bookmark_deleted), Toast.LENGTH_SHORT).show()
                }
                return row
            }
        }

        val adapter = BookmarkAdapter()
        lvBookmarks.adapter = adapter
        refreshBookmarkVisibility()

        etSearch?.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                val q = s?.toString()?.trim().orEmpty()
                bookmarksList.clear()
                if (q.isEmpty()) {
                    bookmarksList.addAll(allBookmarks)
                } else {
                    bookmarksList.addAll(
                        allBookmarks.filter {
                            it.title.contains(q, ignoreCase = true) ||
                                it.url.contains(q, ignoreCase = true)
                        }
                    )
                }
                adapter.notifyDataSetChanged()
                refreshBookmarkVisibility()
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        btnClear.setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle(getString(R.string.bookmarks_clear_title))
                .setMessage(getString(R.string.bookmarks_clear_msg))
                .setPositiveButton(getString(R.string.bookmarks_clear_confirm)) { _, _ ->
                    BookmarkManager.clearAll(this)
                    allBookmarks.clear()
                    bookmarksList.clear()
                    adapter.notifyDataSetChanged()
                    refreshBookmarkVisibility()
                    updateBookmarkButtonState()
                    Toast.makeText(this, getString(R.string.bookmarks_cleared), Toast.LENGTH_SHORT).show()
                }
                .setNegativeButton(getString(R.string.profile_cancel), null)
                .show()
        }

        btnClose.setOnClickListener {
            dialog.dismiss()
        }

        dialog.show()
    }

    private fun promptVerifyPasswordDialog(
        profile: BrowserProfile,
        title: String,
        message: String? = null,
        onVerified: () -> Unit
    ) {
        val container = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            val pad = (20 * resources.displayMetrics.density).toInt()
            setPadding(pad, pad / 2, pad, 0)
        }
        val etPassword = EditText(this).apply {
            hint = getString(R.string.profile_enter_password_hint)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
            setSingleLine(true)
        }
        container.addView(etPassword)

        val dlg = AlertDialog.Builder(this)
            .setTitle(title)
            .apply { if (!message.isNullOrBlank()) setMessage(message) }
            .setView(container)
            .setPositiveButton(getString(R.string.profile_verify_btn), null)
            .setNegativeButton(getString(R.string.profile_cancel), null)
            .create()

        dlg.setOnShowListener {
            dlg.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val input = etPassword.text?.toString().orEmpty()
                if (ProfileManager.verifyPassword(this, profile.id, input)) {
                    dlg.dismiss()
                    onVerified()
                } else {
                    etPassword.error = getString(R.string.profile_wrong_password)
                    Toast.makeText(this, getString(R.string.profile_wrong_password), Toast.LENGTH_SHORT).show()
                }
            }
        }
        dlg.show()
    }

    private fun showProfileUnlockDialog(
        profile: BrowserProfile,
        isStartupLock: Boolean = true,
        onUnlocked: (() -> Unit)? = null
    ) {
        if (isUnlockDialogVisible) return
        isUnlockDialogVisible = true

        val container = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            val pad = (20 * resources.displayMetrics.density).toInt()
            setPadding(pad, pad / 2, pad, 0)
        }
        val etPassword = EditText(this).apply {
            hint = getString(R.string.profile_enter_password_hint)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
            setSingleLine(true)
        }
        container.addView(etPassword)

        val displayName = ProfileManager.getDisplayName(this, profile)
        val builder = AlertDialog.Builder(this)
            .setTitle("🔒 ${profile.avatarEmoji} $displayName")
            .setMessage(getString(R.string.profile_unlock_msg))
            .setView(container)
            .setCancelable(!isStartupLock)
            .setPositiveButton(getString(R.string.profile_unlock_btn), null)

        if (isStartupLock) {
            builder.setNeutralButton(getString(R.string.profile_switch_btn), null)
        } else {
            builder.setNegativeButton(getString(R.string.profile_cancel), null)
        }

        val dlg = builder.create()
        dlg.setOnDismissListener {
            isUnlockDialogVisible = false
        }
        if (isStartupLock) {
            dlg.setOnKeyListener { _, keyCode, event ->
                if (keyCode == android.view.KeyEvent.KEYCODE_BACK && event.action == android.view.KeyEvent.ACTION_UP) {
                    dlg.dismiss()
                    finishAffinity()
                    true
                } else {
                    false
                }
            }
        }
        dlg.setOnShowListener {
            dlg.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val input = etPassword.text?.toString().orEmpty()
                if (ProfileManager.verifyPassword(this, profile.id, input)) {
                    isProfileUnlocked = true
                    dlg.dismiss()
                    if (isStartupLock) {
                        binding.webContainer.visibility = View.VISIBLE
                        binding.topBar.visibility = View.VISIBLE
                        binding.bottomBar.visibility = View.VISIBLE
                        pendingInitialTab?.let { tab ->
                            pendingInitialTab = null
                            switchToTab(tab)
                        }
                        binding.tvTabCount.text = TabManager.tabs.size.toString()
                    }
                    onUnlocked?.invoke()
                } else {
                    etPassword.error = getString(R.string.profile_wrong_password)
                    Toast.makeText(this, getString(R.string.profile_wrong_password), Toast.LENGTH_SHORT).show()
                }
            }
            if (isStartupLock) {
                dlg.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener {
                    dlg.dismiss()
                    showProfilesDialog(fromLockScreen = true)
                }
            }
        }
        dlg.show()
    }

    private fun lockActiveProfileNow() {
        val activeProfile = ProfileManager.getActiveProfile(this)
        if (!activeProfile.isLocked) return
        isProfileUnlocked = false
        binding.webContainer.visibility = View.INVISIBLE
        binding.topBar.visibility = View.INVISIBLE
        binding.bottomBar.visibility = View.INVISIBLE
        showProfileUnlockDialog(activeProfile, isStartupLock = true)
    }

    private fun showProfilesDialog(fromLockScreen: Boolean = false) {
        val dialogView = LayoutInflater.from(this).inflate(R.layout.dialog_profiles, null)
        val lvProfiles = dialogView.findViewById<ListView>(R.id.lvProfiles)
        val btnCreate = dialogView.findViewById<TextView>(R.id.btnCreateProfile)
        val btnClose = dialogView.findViewById<ImageView>(R.id.btnCloseProfiles)
        val btnLockNow = dialogView.findViewById<TextView>(R.id.btnLockActiveProfileNow)

        val dialog = AlertDialog.Builder(this)
            .setView(dialogView)
            .create()
        dialog.window?.setBackgroundDrawableResource(android.R.color.transparent)
        if (fromLockScreen) {
            dialog.setCancelable(false)
        }

        val profilesList = mutableListOf<BrowserProfile>()
        var activeId = ProfileManager.getActiveProfileId(this)

        lateinit var adapter: BaseAdapter
        fun reloadProfiles() {
            profilesList.clear()
            profilesList.addAll(ProfileManager.getAllProfiles(this))
            activeId = ProfileManager.getActiveProfileId(this)
            val curProfile = profilesList.firstOrNull { it.id == activeId }
            btnLockNow.visibility = if (!fromLockScreen && curProfile?.isLocked == true) View.VISIBLE else View.GONE
            adapter.notifyDataSetChanged()
        }

        fun attemptSwitchTo(target: BrowserProfile) {
            if (target.id == activeId && !fromLockScreen) {
                dialog.dismiss()
                return
            }
            if (target.isLocked) {
                val targetName = "${target.avatarEmoji} ${ProfileManager.getDisplayName(this, target)}"
                promptVerifyPasswordDialog(
                    target,
                    title = getString(R.string.profile_switch_unlock_title, targetName),
                    message = getString(R.string.profile_switch_unlock_msg)
                ) {
                    dialog.dismiss()
                    ProfileManager.markPendingUnlock(this, target.id)
                    ProfileManager.switchProfileAndRestart(this, target.id)
                }
            } else {
                dialog.dismiss()
                ProfileManager.switchProfileAndRestart(this, target.id)
            }
        }

        adapter = object : BaseAdapter() {
            override fun getCount(): Int = profilesList.size
            override fun getItem(position: Int): Any = profilesList[position]
            override fun getItemId(position: Int): Long = position.toLong()

            override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
                val row = convertView ?: LayoutInflater.from(parent?.context).inflate(R.layout.item_profile, parent, false)
                val item = profilesList[position]

                val tvAvatar = row.findViewById<TextView>(R.id.tvProfileAvatar)
                val tvName = row.findViewById<TextView>(R.id.tvProfileName)
                val tvLock = row.findViewById<TextView>(R.id.tvProfileLockIcon)
                val tvStatus = row.findViewById<TextView>(R.id.tvProfileStatus)
                val btnManage = row.findViewById<ImageView>(R.id.btnManageProfile)

                tvAvatar.text = item.avatarEmoji
                tvName.text = ProfileManager.getDisplayName(this@MainActivity, item)
                tvLock.visibility = if (item.isLocked) View.VISIBLE else View.GONE
                val isActive = item.id == activeId
                tvStatus.text = when {
                    isActive && item.isLocked -> getString(R.string.profile_status_active_locked)
                    isActive -> getString(R.string.profile_status_active)
                    item.isLocked -> getString(R.string.profile_status_locked)
                    else -> getString(R.string.profile_status_switch)
                }
                tvStatus.setTextColor(
                    ContextCompat.getColor(
                        this@MainActivity,
                        if (isActive) R.color.accent else R.color.text_secondary_dark
                    )
                )

                row.setOnClickListener {
                    attemptSwitchTo(item)
                }

                btnManage.visibility = if (fromLockScreen) View.GONE else View.VISIBLE
                btnManage.setOnClickListener {
                    showProfileOptionsDialog(item) { reloadProfiles() }
                }

                return row
            }
        }

        lvProfiles.adapter = adapter
        reloadProfiles()

        btnCreate.setOnClickListener {
            showCreateProfileDialog {
                reloadProfiles()
            }
        }

        btnLockNow.setOnClickListener {
            dialog.dismiss()
            lockActiveProfileNow()
        }

        btnClose.setOnClickListener {
            dialog.dismiss()
            if (fromLockScreen && !isProfileUnlocked) {
                showProfileUnlockDialog(ProfileManager.getActiveProfile(this), isStartupLock = true)
            }
        }

        dialog.show()
    }

    private fun showCreateProfileDialog(onCreated: () -> Unit) {
        val density = resources.displayMetrics.density
        val pad = (18 * density).toInt()
        val container = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            setPadding(pad, pad / 2, pad, 0)
        }

        val emojis = arrayOf("👤", "💼", "🎮", "📚", "🛡️", "🌟")
        var selectedEmoji = emojis[0]
        val emojiRow = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.HORIZONTAL
            setPadding(0, 0, 0, (10 * density).toInt())
        }
        val emojiViews = mutableListOf<TextView>()
        emojis.forEach { em ->
            val tv = TextView(this).apply {
                text = em
                textSize = 20f
                setPadding((10 * density).toInt(), (6 * density).toInt(), (10 * density).toInt(), (6 * density).toInt())
                setOnClickListener {
                    selectedEmoji = em
                    emojiViews.forEach { v ->
                        v.setBackgroundColor(if (v.text == selectedEmoji) 0x3306B6D4 else 0x00000000)
                    }
                }
            }
            if (em == selectedEmoji) tv.setBackgroundColor(0x3306B6D4)
            emojiViews.add(tv)
            emojiRow.addView(tv)
        }
        container.addView(emojiRow)

        val etName = EditText(this).apply {
            hint = getString(R.string.profile_name_hint)
            setSingleLine(true)
        }
        val etPassword = EditText(this).apply {
            hint = getString(R.string.profile_password_optional_hint)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
            setSingleLine(true)
        }
        container.addView(etName)
        container.addView(etPassword)

        val dlg = AlertDialog.Builder(this)
            .setTitle(getString(R.string.profile_create_title))
            .setView(container)
            .setPositiveButton(getString(R.string.profile_save), null)
            .setNegativeButton(getString(R.string.profile_cancel), null)
            .create()

        dlg.setOnShowListener {
            dlg.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val name = etName.text?.toString()?.trim().orEmpty()
                if (name.isEmpty()) {
                    etName.error = getString(R.string.profile_name_required)
                    return@setOnClickListener
                }
                val pwd = etPassword.text?.toString()?.takeIf { it.isNotBlank() }
                val created = ProfileManager.createProfile(this, name, selectedEmoji, pwd)
                dlg.dismiss()
                onCreated()
                val label = "${created.avatarEmoji} ${created.name}"
                AlertDialog.Builder(this)
                    .setTitle(getString(R.string.profile_created_title))
                    .setMessage(getString(R.string.profile_created_msg, label))
                    .setPositiveButton(getString(R.string.profile_switch_now)) { _, _ ->
                        if (created.isLocked) {
                            ProfileManager.markPendingUnlock(this, created.id)
                        }
                        ProfileManager.switchProfileAndRestart(this, created.id)
                    }
                    .setNegativeButton(getString(R.string.profile_later), null)
                    .show()
            }
        }
        dlg.show()
    }

    private fun showProfileOptionsDialog(profile: BrowserProfile, onUpdated: () -> Unit) {
        val optSwitch = getString(R.string.profile_opt_switch)
        val optPwd = if (profile.isLocked) getString(R.string.profile_opt_change_pwd) else getString(R.string.profile_opt_set_pwd)
        val optRename = getString(R.string.profile_opt_rename)
        val optDelete = getString(R.string.profile_opt_delete)

        val opts = mutableListOf<String>()
        val isActive = profile.id == ProfileManager.getActiveProfileId(this)
        if (!isActive) opts.add(optSwitch)
        opts.add(optPwd)
        opts.add(optRename)
        if (profile.id != ProfileManager.DEFAULT_PROFILE_ID && !isActive) {
            opts.add(optDelete)
        }

        val displayName = ProfileManager.getDisplayName(this, profile)
        val items = opts.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle("${profile.avatarEmoji} $displayName")
            .setItems(items) { _, idx ->
                when (items[idx]) {
                    optSwitch -> {
                        if (profile.isLocked) {
                            promptVerifyPasswordDialog(
                                profile,
                                title = getString(R.string.profile_switch_unlock_title, "${profile.avatarEmoji} $displayName"),
                                message = getString(R.string.profile_switch_unlock_msg)
                            ) {
                                ProfileManager.markPendingUnlock(this, profile.id)
                                ProfileManager.switchProfileAndRestart(this, profile.id)
                            }
                        } else {
                            ProfileManager.switchProfileAndRestart(this, profile.id)
                        }
                    }
                    optPwd -> {
                        if (profile.isLocked) {
                            promptVerifyPasswordDialog(
                                profile,
                                title = getString(R.string.profile_verify_old_pwd_title),
                                message = getString(R.string.profile_verify_old_pwd_msg)
                            ) {
                                showSetOrChangePasswordDialog(profile, onUpdated)
                            }
                        } else {
                            showSetOrChangePasswordDialog(profile, onUpdated)
                        }
                    }
                    optRename -> {
                        showRenameProfileDialog(profile, onUpdated)
                    }
                    optDelete -> {
                        val confirmDelete = {
                            AlertDialog.Builder(this)
                                .setTitle(getString(R.string.profile_delete_title))
                                .setMessage(getString(R.string.profile_delete_msg, displayName))
                                .setPositiveButton(getString(R.string.bookmarks_clear_confirm)) { _, _ ->
                                    ProfileManager.deleteProfile(this, profile.id)
                                    onUpdated()
                                    Toast.makeText(this, getString(R.string.profile_deleted_toast, displayName), Toast.LENGTH_SHORT).show()
                                }
                                .setNegativeButton(getString(R.string.profile_cancel), null)
                                .show()
                        }
                        if (profile.isLocked) {
                            promptVerifyPasswordDialog(
                                profile,
                                title = getString(R.string.profile_delete_verify_title),
                                message = getString(R.string.profile_delete_verify_msg)
                            ) { confirmDelete() }
                        } else {
                            confirmDelete()
                        }
                    }
                }
            }
            .setNegativeButton(getString(R.string.profile_close), null)
            .show()
    }

    private fun showSetOrChangePasswordDialog(profile: BrowserProfile, onUpdated: () -> Unit) {
        val pad = (20 * resources.displayMetrics.density).toInt()
        val container = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            setPadding(pad, pad / 2, pad, 0)
        }
        val etNew = EditText(this).apply {
            hint = getString(R.string.profile_pwd_new_hint)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
            setSingleLine(true)
        }
        val etConfirm = EditText(this).apply {
            hint = getString(R.string.profile_pwd_confirm_hint)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
            setSingleLine(true)
        }
        container.addView(etNew)
        container.addView(etConfirm)

        val builder = AlertDialog.Builder(this)
            .setTitle(if (profile.isLocked) getString(R.string.profile_pwd_change_title) else getString(R.string.profile_pwd_set_title))
            .setView(container)
            .setPositiveButton(getString(R.string.profile_save), null)
            .setNegativeButton(getString(R.string.profile_cancel), null)

        if (profile.isLocked) {
            builder.setNeutralButton(getString(R.string.profile_pwd_remove_btn)) { _, _ ->
                ProfileManager.setPassword(this, profile.id, null)
                onUpdated()
                Toast.makeText(this, getString(R.string.profile_pwd_removed_toast), Toast.LENGTH_SHORT).show()
            }
        }

        val dlg = builder.create()
        dlg.setOnShowListener {
            dlg.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val p1 = etNew.text?.toString().orEmpty()
                val p2 = etConfirm.text?.toString().orEmpty()
                if (p1.length < 3) {
                    etNew.error = getString(R.string.profile_pwd_min_len)
                    return@setOnClickListener
                }
                if (p1 != p2) {
                    etConfirm.error = getString(R.string.profile_pwd_mismatch)
                    return@setOnClickListener
                }
                ProfileManager.setPassword(this, profile.id, p1)
                dlg.dismiss()
                onUpdated()
                Toast.makeText(this, getString(R.string.profile_pwd_saved_toast), Toast.LENGTH_SHORT).show()
            }
        }
        dlg.show()
    }

    private fun showRenameProfileDialog(profile: BrowserProfile, onUpdated: () -> Unit) {
        val pad = (20 * resources.displayMetrics.density).toInt()
        val container = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            setPadding(pad, pad / 2, pad, 0)
        }
        val currentName = ProfileManager.getDisplayName(this, profile)
        val etName = EditText(this).apply {
            setText(currentName)
            setSelection(currentName.length)
            setSingleLine(true)
        }
        container.addView(etName)

        AlertDialog.Builder(this)
            .setTitle(getString(R.string.profile_rename_title))
            .setView(container)
            .setPositiveButton(getString(R.string.profile_save)) { _, _ ->
                val n = etName.text?.toString()?.trim().orEmpty()
                if (n.isNotEmpty()) {
                    ProfileManager.renameProfile(this, profile.id, n)
                    onUpdated()
                }
            }
            .setNegativeButton(getString(R.string.profile_cancel), null)
            .show()
    }

    private fun isStreamingOrVideoHost(host: String): Boolean {
        return host.contains("provider-removed") || host.contains("jav") || host.contains("porn") ||
            host.contains("xxx") || host.contains("hentai") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider.example") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("stream") ||
            host.contains("provider-removed") || host.contains("otaku") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("winbu") || host.contains("nimegami") || host.contains("nekopoi") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("mp4upload") || host.contains("yourupload") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("filelions") || host.contains("filemoon") || host.contains("mixdrop") ||
            host.contains("streamtape") || host.contains("voe.") || host.contains("dailymotion") ||
            host.contains("vimeo") || host.contains("rumble") || host.contains("bitchute") ||
            host.contains("odysee") || host.contains("bioskop") || host.contains("anime") ||
            host.contains("nonton") || host.contains("lk21") || host.contains("drakor") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider.example") || host.contains("provider-removed") || host.contains("provider.example") ||
            host.contains("provider.example") || host.contains("provider-removed.com") || host.contains("provider-removed") ||
            host.contains("animesail") || host.contains("gofile") || host.contains("miiiixdrop") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("fileq") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("154999000") || host.contains("pixeldrain") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider.example") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") || host.contains("kr21.") ||
            host.contains("sprintcdn") || host.contains("r66nv9ed") ||
            host.contains("sfile") || host.contains("mediafire") || host.contains("terabox") ||
            host.contains("safelink") || host.contains("linkcoli") || host.contains("kurakura")
    }

    private fun isWhitelistedExternalVideoHost(host: String): Boolean {
        return host.contains("youtube.com") || host.contains("youtu.be") || host.contains("googlevideo.com") ||
            host.contains("accounts.google.com") || host.contains("blogger.com") ||
            host.contains("mega.nz") || host.contains("mega.co.nz") || host.contains("mega.io") ||
            host.contains("mediafire.com") || host.contains("gofile.io") || host.contains("pixeldrain.com") ||
            host.contains("krakenfiles.com") || host.contains("mp4upload.com") || host.contains("yourupload.com") ||
            host.contains("provider-removed.co") || host.contains("acefile") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("filelions") || host.contains("filemoon") || host.contains("mixdrop") ||
            host.contains("streamtape") || host.contains("voe.") || host.contains("dailymotion") ||
            host.contains("vimeo") || host.contains("rumble") || host.contains("bitchute") || host.contains("odysee") ||
            host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("terabox") || host.contains("mirrored.to") || host.contains("drive.google.com") ||
            host.contains("twitter.com") || host.contains("x.com") || host.contains("github.com") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider.example") || host.contains("provider-removed") || host.contains("provider.example") ||
            host.contains("provider.example") || host.contains("provider-removed.com") || host.contains("provider-removed") || host.contains("animesail") ||
            host.contains("miiiixdrop") || host.contains("provider-removed") || host.contains("mxcontent") ||
            host.contains("provider-removed") || host.contains("iamcdn") || host.contains("provider-removed") ||
            host.contains("fileq") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider.example") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider.example") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("154999000") || host.contains("dropbox") ||
            host.contains("vidcache") || host.contains("vikingfile") || host.contains("buzzheavier") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider.example") || host.contains("provider-removed") ||
            host.contains("provider-removed") || host.contains("provider-removed") || host.contains("provider-removed") || host.contains("kr21.") ||
            host.contains("sprintcdn") || host.contains("r66nv9ed")
    }

    private fun isLikelyVideoEmbedOrStreamUrl(url: String): Boolean {
        if (VideoResolverHelper.isDirectMediaStream(url)) return true
        val path = try { Uri.parse(url).path?.lowercase() ?: "" } catch (_: Exception) { "" }
        return path.startsWith("/e/") || path.startsWith("/v/") || path.startsWith("/d/") ||
            path.startsWith("/f/") || path.startsWith("/s/") ||
            path.startsWith("/embed") || path.startsWith("/player") || path.startsWith("/watch") ||
            path.startsWith("/stream") || path.startsWith("/file/") || path.startsWith("/view/") ||
            path.startsWith("/media/") || path.startsWith("/clip/") || path.startsWith("/vid/") ||
            path.startsWith("/hd/") || path == "/convert"
    }

    private fun isSuspiciousAdRedirectUrl(url: String): Boolean {
        val l = url.lowercase()
        return l.contains("slot88") || l.contains("gacor") || l.contains("judionline") ||
            l.contains("maxwin") || l.contains("togel") || l.contains("popads") ||
            l.contains("popcash") || l.contains("adsterra") || l.contains("monetag") ||
            l.contains("propeller") || l.contains("onclickmega") || l.contains("exoclick") ||
            l.contains("juicyads") || l.contains("tsyndicate") || l.contains("magsrv") ||
            l.contains("betteradsystem") || l.contains("ragtagscanella") || l.contains("famulusgirshes") ||
            l.contains("wpadmngr") || l.contains("/aclck") || l.contains("/p/pop/") ||
            l.contains("highcpm") || l.contains("clickadu") || l.contains("trafficjunky")
    }

    private fun syncAllTabsYouTubeDocStartScripts() {
        TabManager.tabs.forEach { tab ->
            tab.webView?.let { syncAllDocStartScripts(it) }
        }
    }

    private fun syncAllDocStartScripts(webView: WebView?) {
        syncAntiBlockDocStartScript(webView)
        syncYouTubeDocStartScript(webView)
        syncShieldsDocStartScript(webView)
    }

    private fun clearDocStartScripts(webView: WebView?) {
        val wv = webView ?: return
        antiBlockDocStartHandlers.remove(wv)?.remove()
        antiBlockDocStartStates.remove(wv)
        youtubeDocStartHandlers.remove(wv)?.remove()
        youtubeDocStartStates.remove(wv)
        shieldsDocStartHandlers.remove(wv)?.remove()
        shieldsDocStartStates.remove(wv)
    }

    private fun syncAntiBlockDocStartScript(webView: WebView?) {
        val wv = webView ?: return
        if (antiBlockDocStartStates[wv] == true) return
        try {
            antiBlockDocStartHandlers.remove(wv)?.remove()
            if (WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)) {
                antiBlockDocStartHandlers[wv] = WebViewCompat.addDocumentStartJavaScript(
                    wv,
                    buildAntiBlockHttpBridgeScript(),
                    setOf("*")
                )
            }
            antiBlockDocStartStates[wv] = true
        } catch (_: Throwable) {}
    }

    private fun syncShieldsDocStartScript(webView: WebView?) {
        val wv = webView ?: return
        val enabled = ShieldsEngine.isEnabled
        if (shieldsDocStartStates[wv] == enabled) return
        try {
            shieldsDocStartHandlers.remove(wv)?.remove()
            if (enabled && WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)) {
                val allowNewTab = ProfileManager.getProfilePrefs(this).getBoolean("pref_allow_open_new_tab", true)
                shieldsDocStartHandlers[wv] = WebViewCompat.addDocumentStartJavaScript(
                    wv,
                    buildUniversalShieldsDocStartScript(allowNewTabDefault = allowNewTab, isPlayerFallback = false),
                    setOf("*")
                )
            }
            shieldsDocStartStates[wv] = enabled
        } catch (_: Throwable) {}
    }

    private fun syncYouTubeDocStartScript(webView: WebView?) {
        val wv = webView ?: return
        val enabled = ShieldsEngine.isEnabled
        if (youtubeDocStartStates[wv] == enabled) return
        try {
            youtubeDocStartHandlers.remove(wv)?.remove()
            if (enabled && WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)) {
                val origins = setOf(
                    "https://*.youtube.com",
                    "https://youtube.com",
                    "https://youtu.be",
                    "https://*.youtube-nocookie.com"
                )
                youtubeDocStartHandlers[wv] = WebViewCompat.addDocumentStartJavaScript(
                    wv,
                    buildYouTubeDocStartScript(),
                    origins
                )
            }
            youtubeDocStartStates[wv] = enabled
        } catch (_: Throwable) {}
    }

    /**
     * Runs before any page script executes on YouTube origins to strip in-stream ad pods,
     * Shorts ads, anti-adblock enforcement prompts, and sponsored feed slots at the data layer
     * without interfering with organic streamingData, playbackTracking, or BotGuard PO tokens.
     */
    private fun buildYouTubeDocStartScript(): String {
        return """
            (function() {
                var host = (window.location && window.location.hostname) ? window.location.hostname.toLowerCase() : '';
                var isYt = (
                    host === 'youtube.com' || (host.length > 12 && host.slice(-12) === '.youtube.com') ||
                    host === 'youtu.be' || (host.length > 9 && host.slice(-9) === '.youtu.be') ||
                    host === 'youtube-nocookie.com' || (host.length > 21 && host.slice(-21) === '.youtube-nocookie.com')
                );
                if (!isYt) return;
                if (window._adenix_yt_docstart_installed) return;
                window._adenix_yt_docstart_installed = true;

                var cleanedSet = (typeof WeakSet !== 'undefined') ? new WeakSet() : null;

                var AD_CARD_KEYS = [
                    'adSlotRenderer', 'promotedSparklesWebRenderer', 'promotedSparklesTextSearchRenderer',
                    'promotedVideoRenderer', 'compactPromotedVideoRenderer', 'compactPromotedItemRenderer',
                    'inFeedAdLayoutRenderer', 'brandVideoSingletonRenderer', 'brandVideoShelfRenderer',
                    'bannerPromoRenderer', 'statementBannerRenderer', 'displayAdRenderer', 'searchPyvRenderer'
                ];

                var SKIP_WALK_KEYS = {
                    trackingParams: 1, clickTrackingParams: 1, thumbnail: 1, thumbnails: 1,
                    accessibility: 1, loggingContext: 1, responseContext: 1, frameworkUpdates: 1,
                    runs: 1, microformat: 1, colorInfo: 1, onClick: 1, navigationEndpoint: 1,
                    command: 1, serviceEndpoint: 1, playbackTracking: 1, streamingData: 1,
                    storyboards: 1, captions: 1, videoDetails: 1, autoplay: 1, endScreen: 1
                };

                function cleanPlayerObj(o) {
                    if (!o || typeof o !== 'object') return;
                    if ('adPlacements' in o) { try { delete o.adPlacements; } catch(_) { o.adPlacements = undefined; } }
                    if ('playerAds' in o) { try { delete o.playerAds; } catch(_) { o.playerAds = undefined; } }
                    if ('adSlots' in o) { try { delete o.adSlots; } catch(_) { o.adSlots = undefined; } }
                    if ('adBreakHeartbeatParams' in o) { try { delete o.adBreakHeartbeatParams; } catch(_) { o.adBreakHeartbeatParams = undefined; } }
                    if ('adReasons' in o) { try { delete o.adReasons; } catch(_) { o.adReasons = undefined; } }
                    if (o.overlay && typeof o.overlay === 'object' && 'shortsAdsRenderer' in o.overlay) {
                        try { delete o.overlay.shortsAdsRenderer; } catch(_) {}
                    }
                    if (o.auxiliaryUi && o.auxiliaryUi.messageRenderers && o.auxiliaryUi.messageRenderers.bkaEnforcementMessageViewModel) {
                        try { delete o.auxiliaryUi.messageRenderers.bkaEnforcementMessageViewModel; } catch(_) {}
                    }
                    if (o.args && typeof o.args === 'object' && typeof o.args.raw_player_response === 'object') {
                        cleanPlayerObj(o.args.raw_player_response);
                    }
                }

                function isAdCard(item) {
                    if (!item || typeof item !== 'object' || Array.isArray(item)) return false;
                    for (var k = 0; k < AD_CARD_KEYS.length; k++) {
                        if (AD_CARD_KEYS[k] in item) return true;
                    }
                    if (item.richItemRenderer && item.richItemRenderer.content && isAdCard(item.richItemRenderer.content)) return true;
                    if (item.richSectionRenderer && item.richSectionRenderer.content && isAdCard(item.richSectionRenderer.content)) return true;
                    if (item.feedEntryRenderer && item.feedEntryRenderer.item && isAdCard(item.feedEntryRenderer.item)) return true;
                    if (item.command && item.command.reelWatchEndpoint && item.command.reelWatchEndpoint.adClientParams) return true;
                    return false;
                }

                function cleanFeedNode(node, depth) {
                    if (!node || typeof node !== 'object' || depth > 12) return;
                    if (Array.isArray(node)) {
                        var writeIdx = 0;
                        for (var i = 0; i < node.length; i++) {
                            var el = node[i];
                            if (isAdCard(el)) continue;
                            if (el && typeof el === 'object') cleanFeedNode(el, depth + 1);
                            node[writeIdx++] = el;
                        }
                        if (writeIdx !== node.length) node.length = writeIdx;
                        return;
                    }
                    if (node.playerResponse && typeof node.playerResponse === 'object') {
                        cleanPlayerObj(node.playerResponse);
                    }
                    var keys = Object.keys(node);
                    for (var j = 0; j < keys.length; j++) {
                        var key = keys[j];
                        if (SKIP_WALK_KEYS[key]) continue;
                        var child = node[key];
                        if (child && typeof child === 'object') {
                            cleanFeedNode(child, depth + 1);
                        }
                    }
                }

                function cleanYtPayload(val, forceWalk) {
                    if (!val || typeof val !== 'object') return val;
                    if (cleanedSet && cleanedSet.has(val)) return val;
                    if (Array.isArray(val)) {
                        if (val.length <= 24) {
                            if (cleanedSet) cleanedSet.add(val);
                            for (var i = 0; i < val.length; i++) {
                                if (val[i] && typeof val[i] === 'object') cleanYtPayload(val[i], forceWalk);
                            }
                        }
                        return val;
                    }
                    var mightBeYt = forceWalk || (
                        'adPlacements' in val || 'playerAds' in val || 'adSlots' in val ||
                        'adBreakHeartbeatParams' in val || 'adReasons' in val || 'playerResponse' in val ||
                        'watchNextResponse' in val || 'streamingData' in val ||
                        ('overlay' in val && val.overlay && 'shortsAdsRenderer' in val.overlay) ||
                        ('responseContext' in val && (
                            'contents' in val || 'onResponseReceivedActions' in val ||
                            'onResponseReceivedEndpoints' in val || 'entries' in val ||
                            'continuationContents' in val || 'continuationItems' in val || 'engagementPanels' in val
                        ))
                    );
                    if (!mightBeYt) return val;
                    if (cleanedSet) cleanedSet.add(val);
                    cleanPlayerObj(val);
                    if (val.playerResponse && typeof val.playerResponse === 'object') {
                        cleanPlayerObj(val.playerResponse);
                    }
                    if (val.watchNextResponse && typeof val.watchNextResponse === 'object') {
                        cleanYtPayload(val.watchNextResponse, true);
                    }
                    if ('contents' in val || 'onResponseReceivedActions' in val || 'onResponseReceivedEndpoints' in val ||
                        'entries' in val || 'continuationContents' in val || 'continuationItems' in val || 'engagementPanels' in val) {
                        cleanFeedNode(val, 0);
                    }
                    return val;
                }

                window._adenix_clean_yt_payload = cleanPlayerObj;

                function defineInitialVar(name) {
                    try {
                        var currentVal = window[name];
                        if (currentVal && typeof currentVal === 'object') cleanYtPayload(currentVal, false);
                        Object.defineProperty(window, name, {
                            configurable: true,
                            enumerable: true,
                            get: function() { return currentVal; },
                            set: function(v) {
                                try { currentVal = (v && typeof v === 'object') ? cleanYtPayload(v, false) : v; }
                                catch(_) { currentVal = v; }
                            }
                        });
                    } catch(_) {}
                }

                defineInitialVar('ytInitialPlayerResponse');
                defineInitialVar('ytInitialData');
                defineInitialVar('ytInitialReelWatchSequenceResponse');

                try {
                    var origParse = JSON.parse;
                    JSON.parse = function() {
                        var res = origParse.apply(JSON, arguments);
                        try {
                            if (res && typeof res === 'object') return cleanYtPayload(res, false);
                        } catch(_) {}
                        return res;
                    };
                } catch(_) {}

                try {
                    if (typeof Response !== 'undefined' && Response.prototype && Response.prototype.json) {
                        var origRespJson = Response.prototype.json;
                        Response.prototype.json = function() {
                            return origRespJson.apply(this, arguments).then(function(data) {
                                try {
                                    if (data && typeof data === 'object') return cleanYtPayload(data, false);
                                } catch(_) {}
                                return data;
                            });
                        };
                    }
                } catch(_) {}

                try {
                    if (typeof window.fetch === 'function') {
                        var origYtFetch = window.fetch;
                        window.fetch = function(input, init) {
                            try {
                                var u = (typeof input === 'string') ? input : (input && input.url ? input.url : '');
                                if (u && (u.indexOf('/youtubei/v1/player/ad_break') !== -1 ||
                                          u.indexOf('/get_midroll_info') !== -1 ||
                                          u.indexOf('/api/stats/ads') !== -1 ||
                                          u.indexOf('/ptracking') !== -1 ||
                                          u.indexOf('/pagead/') !== -1 ||
                                          u.indexOf('/pcs/activeview') !== -1 ||
                                          u.indexOf('doubleclick.net') !== -1 ||
                                          u.indexOf('googlesyndication.com') !== -1 ||
                                          u.indexOf('googleadservices.com') !== -1)) {
                                    return Promise.resolve(new Response('{}', {
                                        status: 200,
                                        headers: { 'Content-Type': 'application/json' }
                                    }));
                                }
                            } catch(_) {}
                            return origYtFetch.apply(this, arguments);
                        };
                    }
                } catch(_) {}

                try {
                    if (typeof XMLHttpRequest !== 'undefined' && XMLHttpRequest.prototype) {
                        var origXhrOpen = XMLHttpRequest.prototype.open;
                        XMLHttpRequest.prototype.open = function(method, url) {
                            try { this._adenix_xhr_url = typeof url === 'string' ? url : ''; } catch(_) {}
                            return origXhrOpen.apply(this, arguments);
                        };
                        var respDesc = Object.getOwnPropertyDescriptor(XMLHttpRequest.prototype, 'response');
                        if (respDesc && respDesc.get) {
                            var origRespGet = respDesc.get;
                            Object.defineProperty(XMLHttpRequest.prototype, 'response', {
                                configurable: true,
                                enumerable: respDesc.enumerable,
                                get: function() {
                                    var raw = origRespGet.call(this);
                                    try {
                                        if (this.responseType === 'json' && raw && typeof raw === 'object' &&
                                            this._adenix_xhr_url && this._adenix_xhr_url.indexOf('youtube') !== -1) {
                                            return cleanYtPayload(raw, false);
                                        }
                                    } catch(_) {}
                                    return raw;
                                }
                            });
                        }
                    }
                } catch(_) {}
            })();
        """.trimIndent()
    }

    private fun injectYouTubeAdBlocker(webView: WebView, targetUrl: String? = null) {
        val effectiveUrl = targetUrl ?: webView.url ?: TabManager.getActiveTab()?.url ?: ""
        val host = try { Uri.parse(effectiveUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
        if (!host.contains("youtube.com") && !host.contains("youtu.be")) return

        val shieldsFlag = if (ShieldsEngine.isEnabled) "true" else "false"
        val script = """
            (function() {
                window._adenix_yt_shields_on = $shieldsFlag;

                // 0. Lightweight YouTube PO-Token (pot) sniffer for full-resolution downloads
                if (!window._adenix_yt_pot_hooked) {
                    window._adenix_yt_pot_hooked = true;
                    function reportPot(potVal) {
                        try {
                            if (!potVal || typeof potVal !== 'string' || potVal.length < 8) return;
                            var m = window.location.href.match(/[?&]v=([a-zA-Z0-9_-]{11})/) ||
                                    window.location.href.match(/\/shorts\/([a-zA-Z0-9_-]{11})/);
                            var vid = m ? m[1] : '';
                            if (window.AdenixApp && window.AdenixApp.onYoutubePoToken) {
                                window.AdenixApp.onYoutubePoToken(vid, potVal);
                            }
                        } catch(_) {}
                    }
                    function scanUrlForPot(u) {
                        if (!u || typeof u !== 'string') return;
                        if (u.indexOf('googlevideo.com/videoplayback') !== -1 && u.indexOf('pot=') !== -1) {
                            try {
                                var p = new URL(u, window.location.href).searchParams.get('pot');
                                if (p) reportPot(p);
                            } catch(_) {}
                        }
                    }
                    try {
                        var _origFetch = window.fetch;
                        window.fetch = function(input, init) {
                            var u = (typeof input === 'string') ? input : (input && input.url ? input.url : '');
                            scanUrlForPot(u);
                            if (u && u.indexOf('youtubei/v1/player') !== -1 && init && typeof init.body === 'string') {
                                try {
                                    var b = JSON.parse(init.body);
                                    var p = b && b.serviceIntegrityDimensions && b.serviceIntegrityDimensions.poToken;
                                    if (p) reportPot(p);
                                } catch(_) {}
                            }
                            return _origFetch.apply(this, arguments);
                        };
                    } catch(_) {}
                    try {
                        var _origXhrOpen = XMLHttpRequest.prototype.open;
                        XMLHttpRequest.prototype.open = function(method, url) {
                            scanUrlForPot(url);
                            return _origXhrOpen.apply(this, arguments);
                        };
                    } catch(_) {}
                }

                // 1. Reactive CSS rules to hide all YouTube mobile/desktop ad banners and overlays
                function syncYouTubeCss() {
                    try {
                        var styleId = '_adenix_yt_blocker_css';
                        var existing = document.getElementById(styleId);
                        if (!window._adenix_yt_shields_on) {
                            if (existing) existing.remove();
                            return;
                        }
                        if (existing) return;
                        var styleRoot = document.head || document.documentElement || document.body;
                        if (!styleRoot) return;
                        var style = document.createElement('style');
                        style.id = styleId;
                        style.textContent = `
                            .video-ads,
                            .ytp-ad-overlay-container,
                            .ytp-ad-message-container,
                            .ytp-ad-player-overlay,
                            .ytp-ad-player-overlay-layout,
                            .ytp-ad-progress-list,
                            .ytp-ad-preview-container,
                            .ytp-ad-action-interstitial,
                            ytm-promoted-sparkles-web-renderer,
                            ytm-companion-ad-renderer,
                            ytm-companion-slot,
                            ytm-promoted-video-renderer,
                            ytm-ad-preview-renderer,
                            ytm-compact-promoted-item-renderer,
                            .ytm-promoted-sparkles-web-renderer,
                            ytm-brand-banner-renderer,
                            ytm-statement-banner-renderer,
                            ytm-mealbar-promo-renderer,
                            ytm-item-section-renderer[data-ad="true"],
                            ad-slot-renderer,
                            #masthead-ad,
                            .ytd-in-feed-ad-layout-renderer,
                            ytd-in-feed-ad-layout-renderer,
                            ytd-banner-promo-renderer,
                            ytd-ad-slot-renderer,
                            ytd-promoted-sparkles-web-renderer,
                            ytd-compact-promoted-video-renderer,
                            ytd-companion-slot-renderer,
                            ytd-display-ad-renderer,
                            ytd-video-masthead-ad-v3-renderer,
                            ytd-statement-banner-renderer,
                            #player-ads,
                            .ytm-ad-overlay {
                                display: none !important;
                                visibility: hidden !important;
                                height: 0 !important;
                                opacity: 0 !important;
                                pointer-events: none !important;
                            }
                        `;
                        styleRoot.appendChild(style);
                    } catch(_) {}
                }
                syncYouTubeCss();
                if (window._adenix_yt_shields_on && document.readyState === 'loading') {
                    document.addEventListener('DOMContentLoaded', syncYouTubeCss, { once: true });
                }

                // Clean any residual global player response objects as backup
                if (window._adenix_yt_shields_on && typeof window._adenix_clean_yt_payload === 'function') {
                    try {
                        if (window.ytInitialPlayerResponse) window._adenix_clean_yt_payload(window.ytInitialPlayerResponse);
                        if (window.ytplayer && window.ytplayer.bootstrapPlayerResponse) {
                            window._adenix_clean_yt_payload(window.ytplayer.bootstrapPlayerResponse);
                        }
                    } catch(_) {}
                }

                if (window._adenix_yt_blocker_active) return;
                window._adenix_yt_blocker_active = true;

                var observedPlayer = null;
                var playerObserver = null;

                // 2. Fail-safe multi-vector auto-skip engine for both mobile player-plasma and desktop movie_player
                function skipYouTubeAds() {
                    try {
                        if (!window._adenix_yt_shields_on) return;
                        syncYouTubeCss();

                        // Dismiss overlay banner close buttons (non-interruptive)
                        var closeBtns = document.querySelectorAll('.ytp-ad-overlay-close-button');
                        for (var c = 0; c < closeBtns.length; c++) {
                            try { closeBtns[c].click(); } catch(_) {}
                        }

                        var player = document.getElementById('movie_player') || document.querySelector('.html5-video-player');
                        if (player && typeof player.getPlayerResponse === 'function' && typeof window._adenix_clean_yt_payload === 'function') {
                            try { window._adenix_clean_yt_payload(player.getPlayerResponse()); } catch(_) {}
                        }

                        // Attach lightweight MutationObserver to react immediately on player ad transitions
                        if (player && player !== observedPlayer && typeof MutationObserver !== 'undefined') {
                            observedPlayer = player;
                            try {
                                if (playerObserver) playerObserver.disconnect();
                                playerObserver = new MutationObserver(skipYouTubeAds);
                                playerObserver.observe(player, {
                                    attributes: true,
                                    attributeFilter: ['class'],
                                    childList: true,
                                    subtree: true
                                });
                            } catch(_) {}
                        }

                        var hasAdActive = !!(player && (
                            player.classList.contains('ad-showing') ||
                            player.classList.contains('ad-interrupting') ||
                            player.classList.contains('ytp-ad-showing')
                        ));

                        if (!hasAdActive && player) {
                            var adUi = player.querySelector(
                                '.ytp-ad-player-overlay, .ytp-ad-player-overlay-layout, .ytp-ad-preview-container, ' +
                                '.ytp-ad-preview-slot, .ytp-ad-badge, .ytp-ad-simple-ad-badge, .ytp-ad-duration-remaining, ' +
                                '.ytp-skip-ad-button, .ytp-ad-skip-button, .ytp-ad-skip-button-modern, ' +
                                '.ytp-ad-skip-button-container, #videoAdUiSkipContainer, .ytp-visit-advertiser-link, ' +
                                '.ytp-ad-visit-advertiser-button, .ytp-ad-action-interstitial, ytm-ad-preview-renderer'
                            );
                            if (adUi) {
                                hasAdActive = true;
                            } else {
                                var va = player.querySelector('.video-ads');
                                if (va && va.children && va.children.length > 0 && !va.querySelector('.ytp-ad-overlay-container')) {
                                    if ((va.textContent || '').trim().length > 0) {
                                        hasAdActive = true;
                                    }
                                }
                            }
                        }

                        if (!hasAdActive) {
                            hasAdActive = document.querySelector(
                                '.ad-showing, .ad-interrupting, .ytp-ad-showing, .ytp-ad-player-overlay-layout, ytm-ad-preview-renderer'
                            ) !== null;
                        }

                        var videos = document.querySelectorAll('video');
                        if (hasAdActive) {
                            var skipButtons = document.querySelectorAll(
                                '.ytp-ad-skip-button, .ytp-ad-skip-button-modern, .ytp-skip-ad-button, ' +
                                '.ytp-ad-skip-button-slot, button.ytp-ad-skip-button, .videoAdUiSkipButton, ' +
                                '#videoAdUiSkipContainer button, [class*="skip-button" i], button[class*="ad-skip" i], ' +
                                '.ytm-ad-skip-button, button[aria-label*="Skip" i], button[aria-label*="Lewati" i]'
                            );
                            for (var i = 0; i < skipButtons.length; i++) {
                                try { skipButtons[i].click(); } catch(_) {}
                            }
                            if (player && typeof player.skipAd === 'function') {
                                try { player.skipAd(); } catch(_) {}
                            }
                            for (var vi = 0; vi < videos.length; vi++) {
                                var v = videos[vi];
                                if (!v._adenix_was_ad) {
                                    v._adenix_prev_muted = v.muted;
                                    v._adenix_was_ad = true;
                                }
                                v.muted = true;
                                if (isFinite(v.duration) && v.duration > 0) {
                                    try { v.playbackRate = 16.0; } catch(_) {}
                                    try { v.currentTime = Math.max(0, v.duration - 0.05); } catch(_) {}
                                }
                            }
                        } else {
                            for (var vj = 0; vj < videos.length; vj++) {
                                var vr = videos[vj];
                                if (vr._adenix_was_ad) {
                                    delete vr._adenix_was_ad;
                                    try { vr.playbackRate = 1.0; } catch(_) {}
                                    if (vr._adenix_prev_muted !== undefined) {
                                        vr.muted = !!vr._adenix_prev_muted;
                                        delete vr._adenix_prev_muted;
                                    }
                                    if (vr.paused) {
                                        try { vr.play(); } catch(_) {}
                                    }
                                } else if (vr.playbackRate > 2.0) {
                                    try { vr.playbackRate = 1.0; } catch(_) {}
                                }
                            }
                        }
                    } catch(_) {}
                }

                setInterval(skipYouTubeAds, 200);

                function hookVideo() {
                    var vids = document.querySelectorAll('video');
                    for (var i = 0; i < vids.length; i++) {
                        var v = vids[i];
                        if (!v._adenix_ad_hooked) {
                            v._adenix_ad_hooked = true;
                            v.addEventListener('timeupdate', skipYouTubeAds);
                            v.addEventListener('play', skipYouTubeAds);
                            v.addEventListener('playing', skipYouTubeAds);
                            v.addEventListener('loadedmetadata', skipYouTubeAds);
                            v.addEventListener('durationchange', skipYouTubeAds);
                        }
                    }
                }
                hookVideo();
                setInterval(hookVideo, 800);
            })();
        """.trimIndent()
        webView.evaluateJavascript(script, null)
    }

    private fun injectBackgroundPlaybackScript(webView: WebView, targetUrl: String? = null) {
        val prefs = ProfileManager.getProfilePrefs(this)
        val isBgPlayback = prefs.getBoolean("pref_background_playback", true)
        if (!isBgPlayback) return
        val effectiveUrl = targetUrl ?: webView.url ?: TabManager.getActiveTab()?.url ?: ""
        val effHost = try { Uri.parse(effectiveUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
        if (effHost == "chatgpt.com" || effHost.endsWith(".chatgpt.com") ||
            effHost == "openai.com" || effHost.endsWith(".openai.com") ||
            effHost == "challenges.cloudflare.com" || effHost == "accounts.google.com" ||
            effHost == "appleid.apple.com" || effHost == "claude.ai" || effHost.endsWith(".claude.ai")
        ) return

        val script = """
            (function() {
                if (window._adenix_bg_active) return;
                window._adenix_bg_active = true;

                function spoofVisibility(target) {
                    try {
                        Object.defineProperty(target, 'hidden', { get: () => false, configurable: true });
                        Object.defineProperty(target, 'visibilityState', { get: () => 'visible', configurable: true });
                        Object.defineProperty(target, 'webkitHidden', { get: () => false, configurable: true });
                        Object.defineProperty(target, 'webkitVisibilityState', { get: () => 'visible', configurable: true });
                    } catch (_) {}
                }
                spoofVisibility(document);
                spoofVisibility(Document.prototype);

                const stopVis = function(e) {
                    if (e.type === 'visibilitychange' || e.type === 'webkitvisibilitychange' || e.type === 'pagehide' || e.type === 'blur') {
                        e.stopImmediatePropagation();
                    }
                };
                window.addEventListener('visibilitychange', stopVis, true);
                document.addEventListener('visibilitychange', stopVis, true);
                window.addEventListener('webkitvisibilitychange', stopVis, true);
                document.addEventListener('webkitvisibilitychange', stopVis, true);
                window.addEventListener('pagehide', stopVis, true);
                window.addEventListener('blur', stopVis, true);

                try {
                    document.hasFocus = () => true;
                    Document.prototype.hasFocus = () => true;
                } catch(_) {}
            })();
        """.trimIndent()
        webView.evaluateJavascript(script, null)
    }

    private fun injectMediaSnifferScript(webView: WebView) {
        val curUrl = webView.url ?: TabManager.getActiveTab()?.url ?: ""
        val curHost = try { Uri.parse(curUrl).host?.lowercase() ?: "" } catch (_: Exception) { "" }
        if (curHost == "chatgpt.com" || curHost.endsWith(".chatgpt.com") ||
            curHost == "openai.com" || curHost.endsWith(".openai.com") ||
            curHost == "oaistatic.com" || curHost.endsWith(".oaistatic.com") ||
            curHost == "oaiusercontent.com" || curHost.endsWith(".oaiusercontent.com") ||
            curHost == "challenges.cloudflare.com" || curHost == "accounts.google.com" ||
            curHost == "claude.ai" || curHost.endsWith(".claude.ai")
        ) return
        val script = """
            (function() {
                if (window._adenixSnifferActive) return;
                window._adenixSnifferActive = true;

                function isAdUrl(u) {
                    if (!u) return true;
                    var l = String(u).toLowerCase();
                    return l.indexOf('preroll') !== -1 || l.indexOf('/vast') !== -1 ||
                           l.indexOf('vast?') !== -1 || l.indexOf('vpaid') !== -1 ||
                           l.indexOf('doubleclick') !== -1 || l.indexOf('googlesyndication') !== -1 ||
                           l.indexOf('googleads') !== -1 || l.indexOf('/pagead/') !== -1 ||
                           l.indexOf('exoclick') !== -1 || l.indexOf('tsyndicate') !== -1 ||
                           l.indexOf('trafficjunky') !== -1 || l.indexOf('realsrv') !== -1 ||
                           l.indexOf('/ads/') !== -1 || l.indexOf('ad-delivery') !== -1 ||
                           l.indexOf('sponsor') !== -1 || l.indexOf('slot88') !== -1 ||
                           l.indexOf('judi') !== -1 || l.indexOf('gacor') !== -1 ||
                           l.indexOf('banner') !== -1 ||
                           l.indexOf('provider.example/a/') !== -1 || l.indexOf('unauthpreroll') !== -1 ||
                           l.indexOf('universal_mobile') !== -1 || l.indexOf('vowajafonijove') !== -1 ||
                           l.indexOf('ts_ad') !== -1 || l.indexOf('spot_id=') !== -1 ||
                           l.indexOf('/models/v1st') !== -1 ||
                           l.indexOf('provider-removed') !== -1 || l.indexOf('provider-removed') !== -1 ||
                           l.indexOf('video.instant.message') !== -1 || l.indexOf('/lv/esnk/') !== -1 ||
                           (l.indexOf('.t.mp4') !== -1 && l.indexOf('thumb') !== -1);
                }

                function decodeXhHex(hex) {
                    if (!hex || typeof hex !== 'string' || hex.length < 12 || (hex.length % 2 !== 0)) return null;
                    try {
                        var bytes = [];
                        for (var s = 0; s < hex.length; s += 2) bytes.push(parseInt(hex.substr(s, 2), 16));
                        if (bytes.length < 5) return null;
                        var algo = bytes[0];
                        if (algo < 1 || algo > 7) return null;
                        var seed = bytes[1] | (bytes[2] << 8) | (bytes[3] << 16) | (bytes[4] << 24);
                        var prng = (function(e, t) {
                            var i = 0 | t;
                            if (1 === e) return function() { return 255 & (i = Math.imul(i, 1664525) + 0x3c6ef35f | 0); };
                            if (2 === e) return function() { return i |= 0, i ^= i << 13, i ^= i >>> 17, i ^= i << 5, 255 & (i |= 0); };
                            if (3 === e) return function() { var e = i = i + 0x9e3779b9 | 0; return e ^= e >>> 16, e = 0 | Math.imul(e, 0x85ebca77), e ^= e >>> 13, e = 0 | Math.imul(e, 0xc2b2ae3d), 255 & (e ^= e >>> 16); };
                            if (4 === e) return function() { var e = (i = i + 0x6d2b79f5 | 0) << 7 | i >>> 25; return e = e + 0x9e3779b9 | 0, e ^= e >>> 11, 255 & (e = 0 | Math.imul(e, 0x27d4eb2d)); };
                            if (5 === e) return function() { var e = (i = i + 0x7feb352d | 0) ^ i >>> 15; return e = 0 | Math.imul(e, 0x846ca68b), e ^= e >>> 12, 255 & (e = 0 | Math.imul(e, 0x435c243f)); };
                            if (6 === e) return function() { var e = i = i + 0x85157af5 | 0; return e = 0 | Math.imul(e ^ e >>> 16, 0x471d4911), e = 0 | Math.imul(e ^ e >>> 15, 0x6e8e5033), 255 & (e ^= e >>> 16); };
                            if (7 === e) return function() { var e = i = i + 0x6a09e667 | 0; return e = 0 | Math.imul(e ^ e >>> 17, 0xbb67ae85), e = 0 | Math.imul(e ^ e >>> 13, 0x3c6ef372), 255 & (e ^= e >>> 16); };
                            return null;
                        })(algo, seed);
                        if (!prng) return null;
                        var out = [];
                        for (var o = 5; o < bytes.length; o++) out.push((bytes[o] ^ prng()) & 255);
                        var enc = '';
                        for (var j = 0; j < out.length; j++) {
                            var hexByte = out[j].toString(16);
                            if (hexByte.length < 2) hexByte = '0' + hexByte;
                            enc += '%' + hexByte;
                        }
                        try { return decodeURIComponent(enc); } catch (_) {
                            var raw = '';
                            for (var k = 0; k < out.length; k++) raw += String.fromCharCode(out[k]);
                            return raw;
                        }
                    } catch (_) { return null; }
                }

                function extractProviderHRealStream() {
                    try {
                        var initObj = window.initials;
                        if (initObj && initObj.xplayerSettings && initObj.xplayerSettings.sources) {
                            var xSources = initObj.xplayerSettings.sources;
                            var hlsHex = xSources.hls && xSources.hls.h264 ? xSources.hls.h264.url : '';
                            if (hlsHex) {
                                var decHls = decodeXhHex(hlsHex);
                                if (decHls && !isAdUrl(decHls)) return decHls;
                            }
                            if (xSources.standard && xSources.standard.h264 && xSources.standard.h264.length) {
                                for (var si = xSources.standard.h264.length - 1; si >= 0; si--) {
                                    var sItem = xSources.standard.h264[si];
                                    if (sItem && sItem.url) {
                                        var decStd = decodeXhHex(sItem.url);
                                        if (decStd && !isAdUrl(decStd)) return decStd;
                                    }
                                }
                            }
                        }
                    } catch(_) {}
                    return '';
                }

                function extractHtml5PlayerRealStream() {
                    try {
                        var xh = extractProviderHRealStream();
                        if (xh) return xh;
                        if (window._adenix_cached_html5_url !== window.location.href) {
                            window._adenix_cached_html5_url = window.location.href;
                            window._adenix_cached_html5_stream = '';
                            var html = document.documentElement ? (document.documentElement.innerHTML || '') : '';
                            var mHls = html.match(/html5player\.setVideoHLS\s*\(\s*['"]([^'"]+)['"]\s*\)/i);
                            if (mHls && mHls[1] && !isAdUrl(mHls[1])) window._adenix_cached_html5_stream = mHls[1];
                            else {
                                var mHigh = html.match(/html5player\.setVideoUrlHigh\s*\(\s*['"]([^'"]+)['"]\s*\)/i);
                                if (mHigh && mHigh[1] && !isAdUrl(mHigh[1])) window._adenix_cached_html5_stream = mHigh[1];
                                else {
                                    var mLow = html.match(/html5player\.setVideoUrlLow\s*\(\s*['"]([^'"]+)['"]\s*\)/i);
                                    if (mLow && mLow[1] && !isAdUrl(mLow[1])) window._adenix_cached_html5_stream = mLow[1];
                                }
                            }
                        }
                        if (window._adenix_cached_html5_stream) return window._adenix_cached_html5_stream;
                    } catch(_) {}
                    return '';
                }

                function reportVideo(src) {
                    if (!src || typeof src !== 'string' || src.startsWith('blob:') || src.length < 5) return;
                    if (isAdUrl(src)) return;
                    if (window.AdenixApp && window.AdenixApp.onVideoDetected) {
                        window.AdenixApp.onVideoDetected(src, document.title || '', window.location.href);
                    }
                }

                // 1. Hook HTMLMediaElement (video & audio tags)
                try {
                    var origPlay = HTMLMediaElement.prototype.play;
                    HTMLMediaElement.prototype.play = function() {
                        var s = this.currentSrc || this.src;
                        var realStream = extractHtml5PlayerRealStream();
                        if (realStream) {
                            reportVideo(realStream);
                        } else if (!(this.duration && isFinite(this.duration) && this.duration > 0 && this.duration <= 30 && isAdUrl(s))) {
                            reportVideo(s);
                        }
                        return origPlay.apply(this, arguments);
                    };
                    var origLoad = HTMLMediaElement.prototype.load;
                    HTMLMediaElement.prototype.load = function() {
                        var s = this.currentSrc || this.src;
                        var realStream = extractHtml5PlayerRealStream();
                        if (realStream) {
                            reportVideo(realStream);
                        } else {
                            reportVideo(s);
                        }
                        return origLoad.apply(this, arguments);
                    };
                } catch(_) {}

                // 2. Hook Fetch & XHR for streaming manifests, Content-Type video/*, and media chunks
                function isInterestingStreamUrl(u) {
                    if (!u) return false;
                    var lower = String(u).toLowerCase();
                    return lower.indexOf('.m3u8') !== -1 || lower.indexOf('.mpd') !== -1 ||
                           lower.indexOf('.mp4') !== -1 || lower.indexOf('.webm') !== -1 ||
                           lower.indexOf('.mkv') !== -1 || lower.indexOf('videoplayback') !== -1 ||
                           lower.indexOf('provider-removed.video') !== -1 || lower.indexOf('provider.example') !== -1;
                }
                function isVideoContentType(ct) {
                    if (!ct) return false;
                    var c = String(ct).toLowerCase();
                    return c.indexOf('video/') !== -1 || c.indexOf('mpegurl') !== -1 || c.indexOf('dash+xml') !== -1;
                }
                try {
                    var origFetch = window.fetch;
                    if (origFetch) {
                        window.fetch = function(input, init) {
                            var reqU = '';
                            try {
                                reqU = typeof input === 'string' ? input : (input && input.url ? input.url : '');
                                if (isInterestingStreamUrl(reqU)) reportVideo(reqU);
                            } catch(_) {}
                            var p = origFetch.apply(this, arguments);
                            try {
                                if (p && typeof p.then === 'function') {
                                    p.then(function(resp) {
                                        try {
                                            if (resp && !resp.ok && isInterestingStreamUrl(resp.url || reqU)) {
                                                if (window.AdenixApp && window.AdenixApp.onMediaPlaybackError) {
                                                    window.AdenixApp.onMediaPlaybackError(resp.url || reqU);
                                                }
                                            }
                                            if (resp && resp.headers && typeof resp.headers.get === 'function') {
                                                var ct = resp.headers.get('content-type');
                                                if (isVideoContentType(ct)) {
                                                    var ru = resp.url || reqU;
                                                    if (ru) reportVideo(ru);
                                                }
                                            }
                                        } catch(_) {}
                                    }).catch(function(){
                                        try {
                                            if (isInterestingStreamUrl(reqU) && window.AdenixApp && window.AdenixApp.onMediaPlaybackError) {
                                                window.AdenixApp.onMediaPlaybackError(reqU);
                                            }
                                        } catch(_) {}
                                    });
                                }
                            } catch(_) {}
                            return p;
                        };
                    }
                    if (window.XMLHttpRequest && XMLHttpRequest.prototype.open) {
                        var origXhrOpen = XMLHttpRequest.prototype.open;
                        XMLHttpRequest.prototype.open = function(method, url) {
                            try {
                                var absU = url ? new URL(String(url), window.location.href).href : '';
                                this._adenixUrl = absU;
                                if (isInterestingStreamUrl(absU)) reportVideo(absU);
                                if (!this._adenixStateHooked) {
                                    this._adenixStateHooked = true;
                                    this.addEventListener('readystatechange', function() {
                                        try {
                                            if (this.readyState >= 2) {
                                                if (this.status >= 400 && isInterestingStreamUrl(this.responseURL || this._adenixUrl || '')) {
                                                    if (window.AdenixApp && window.AdenixApp.onMediaPlaybackError) {
                                                        window.AdenixApp.onMediaPlaybackError(this.responseURL || this._adenixUrl || '');
                                                    }
                                                }
                                                var ct = this.getResponseHeader && this.getResponseHeader('content-type');
                                                if (isVideoContentType(ct)) {
                                                    reportVideo(this.responseURL || this._adenixUrl || '');
                                                }
                                            }
                                        } catch(_) {}
                                    });
                                    this.addEventListener('error', function() {
                                        try {
                                            var failU = this.responseURL || this._adenixUrl || '';
                                            if (isInterestingStreamUrl(failU) && window.AdenixApp && window.AdenixApp.onMediaPlaybackError) {
                                                window.AdenixApp.onMediaPlaybackError(failU);
                                            }
                                        } catch(_) {}
                                    });
                                }
                            } catch(_) {}
                            return origXhrOpen.apply(this, arguments);
                        };
                    }
                } catch(_) {}

                function sniffMedia() {
                    if (document.hidden) return;
                    try {
                        // 0. Priority: html5player real streams (provider-removed / provider-removed) so pre-roll ads never hijack detection
                        var realXv = extractHtml5PlayerRealStream();
                        if (realXv) {
                            reportVideo(realXv);
                        }

                        // Direct <video> and <source> elements
                        var vids = document.querySelectorAll('video');
                        for (var i = 0; i < vids.length; i++) {
                            var v = vids[i];
                            if (realXv && v.duration && isFinite(v.duration) && v.duration > 0 && v.duration <= 25) {
                                continue;
                            }
                            var src = v.currentSrc || v.src;
                            if (!src && v.querySelector('source')) {
                                src = v.querySelector('source').src;
                            }
                            if (realXv && isAdUrl(src)) continue;
                            reportVideo(src);
                        }

                        // Inline click-to-load vars (provider-removed / provider-removed / provider-removed var SRC, playerPath)
                        if (!window._adenix_inline_reported) {
                            try {
                                var docHtml = document.documentElement ? (document.documentElement.innerHTML || '') : '';
                                var mVar = docHtml.match(/(?:var\s+SRC|playerPath)\s*=\s*['"]([^'"]+)['"]/i);
                                if (mVar && mVar[1]) {
                                    window._adenix_inline_reported = true;
                                    var absVar = new URL(mVar[1].replace(/\\u0026/gi, '&').replace(/\\\//g, '/').replace(/&amp;/g, '&'), window.location.href).href;
                                    reportVideo(absVar);
                                }
                            } catch(_) {}
                        }

                        // Video iframes (universal: known hosts, provider-removed/ip129/stream.php, OR any non-ad player-sized iframe)
                        var iframes = document.querySelectorAll('iframe, embed, object');
                        for (var j = 0; j < iframes.length; j++) {
                            var ifr = iframes[j];
                            var s = ifr.src || ifr.getAttribute('data-src') || ifr.getAttribute('data-litespeed-src') || '';
                            if (s && s.length > 5 && !s.startsWith('about:') && !s.startsWith('javascript:')) {
                                var lower = s.toLowerCase();
                                if (isAdUrl(lower) || lower.indexOf('recaptcha') !== -1 ||
                                    lower.indexOf('hcaptcha') !== -1 || lower.indexOf('turnstile') !== -1 ||
                                    lower.indexOf('disqus') !== -1 || lower.indexOf('facebook.com/plugins') !== -1) {
                                    continue;
                                }
                                var rIfr = ifr.getBoundingClientRect ? ifr.getBoundingClientRect() : null;
                                var isPlayerSized = rIfr && rIfr.width >= 200 && rIfr.height >= 120;
                                var isKnownVideoIfr = lower.indexOf('blogger.com/video.g') !== -1 ||
                                    lower.indexOf('youtube.com/embed') !== -1 ||
                                    lower.indexOf('youtube-nocookie.com') !== -1 ||
                                    lower.indexOf('youtu.be') !== -1 ||
                                    lower.indexOf('provider.example') !== -1 ||
                                    lower.indexOf('mumustream.com') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider.example') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('d000') !== -1 ||
                                    lower.indexOf('provider.example') !== -1 ||
                                    lower.indexOf('stream') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('/ip129') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('kr21.') !== -1 ||
                                    lower.indexOf('provider-removed') !== -1 ||
                                    lower.indexOf('filemoon') !== -1 ||
                                    lower.indexOf('mixdrop') !== -1 ||
                                    lower.indexOf('streamtape') !== -1 ||
                                    lower.indexOf('dailymotion') !== -1 ||
                                    lower.indexOf('vimeo') !== -1 ||
                                    lower.indexOf('rumble') !== -1 ||
                                    lower.indexOf('.mp4') !== -1 ||
                                    lower.indexOf('.m3u8') !== -1 ||
                                    lower.indexOf('.mpd') !== -1;
                                if (isKnownVideoIfr || isPlayerSized) {
                                    reportVideo(s);
                                }
                            }
                        }

                        // Global player objects
                        var jwHasFile = false;
                        if (window.jwplayer) {
                            try {
                                var pl = window.jwplayer().getPlaylist();
                                if (pl && pl[0]) {
                                    if (pl[0].file) { reportVideo(pl[0].file); jwHasFile = true; }
                                    if (pl[0].sources && pl[0].sources[0] && pl[0].sources[0].file) { reportVideo(pl[0].sources[0].file); jwHasFile = true; }
                                }
                            } catch(_) {}
                        }
                        if (!jwHasFile && !window._adenix_embed_reported && typeof setupSubtitlesOnly === 'function' && typeof getFilecodeFromURL === 'function' && window.location.pathname.indexOf('/e/') === 0) {
                            window._adenix_embed_reported = true;
                            reportVideo(window.location.href);
                        }
                        if (window.videojs && window.videojs.getAllPlayers) {
                            try {
                                var p = window.videojs.getAllPlayers();
                                if (p && p[0] && p[0].src) reportVideo(p[0].src());
                            } catch(_) {}
                        }
                    } catch(_) {}
                }

                sniffMedia();
                setInterval(sniffMedia, 3500);

                try {
                    var sniffTimer = null;
                    var obs = new MutationObserver(function() {
                        if (sniffTimer || document.hidden) return;
                        sniffTimer = setTimeout(function() {
                            sniffTimer = null;
                            sniffMedia();
                        }, 450);
                    });
                    obs.observe(document.body || document.documentElement, { childList: true, subtree: true });
                } catch(_) {}
            })();
        """.trimIndent()
        webView.evaluateJavascript(script, null)
    }

    private fun checkStoragePermissionForDownload() {
        if (Build.VERSION.SDK_INT <= Build.VERSION_CODES.P) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
                ActivityCompat.requestPermissions(this, arrayOf(Manifest.permission.WRITE_EXTERNAL_STORAGE), 1001)
            }
        }
    }

    private fun injectFullscreenHelperScript(webView: WebView) {
        val script = """
            (function() {
                if (window._adenixFSHook) return;
                window._adenixFSHook = true;

                // For generic web video players that need assistance entering fullscreen
                document.addEventListener('click', function(e) {
                    const target = e.target;
                    if (!target) return;

                    // Do not hijack YouTube player - YouTube handles fullscreen internally with its own controls
                    const host = window.location.hostname.toLowerCase();
                    if (host.indexOf('youtube.com') !== -1 || host.indexOf('youtu.be') !== -1) {
                        return;
                    }

                    const fsBtn = target.closest(
                        '.fullscreen-icon, .vjs-fullscreen-control, .jw-icon-fullscreen, .dplayer-full-icon, [aria-label*="Full screen" i], [aria-label*="Layar penuh" i], [title*="Full screen" i], [title*="Layar penuh" i], .plyr__control--fullscreen'
                    );
                    if (fsBtn) {
                        const video = document.querySelector('video');
                        if (video) {
                            // Target the player container so controls and buttons are preserved
                            const container = video.closest(
                                '.video-js, .jwplayer, .dplayer, .plyr, #player, .player, [class*="player" i], [id*="player" i]'
                            ) || video.parentElement || video;

                            if (container.requestFullscreen) {
                                container.requestFullscreen().catch(() => {
                                    if (video.requestFullscreen) video.requestFullscreen();
                                    else if (video.webkitEnterFullscreen) video.webkitEnterFullscreen();
                                });
                            } else if (video.requestFullscreen) {
                                video.requestFullscreen();
                            } else if (video.webkitEnterFullscreen) {
                                video.webkitEnterFullscreen();
                            }
                        }
                    }
                }, false);
            })();
        """.trimIndent()
        webView.evaluateJavascript(script, null)
    }

    private fun extractYouTubeId(url: String): String {
        return try {
            val uri = Uri.parse(url)
            if (uri.host?.contains("youtu.be") == true) {
                uri.lastPathSegment ?: ""
            } else {
                uri.getQueryParameter("v") ?: ""
            }
        } catch (_: Exception) {
            ""
        }
    }

    private fun showVideoDownloadDialog(videoSrc: String, pageUrl: String, pageTitle: String) {
        checkStoragePermissionForDownload()
        val cleanTitle = if (pageTitle.isNotBlank()) {
            pageTitle.replace(Regex("[^a-zA-Z0-9 ._-]"), "").take(50).trim()
        } else {
            "video_${System.currentTimeMillis()}"
        }
        val isYouTube = pageUrl.contains("youtube.com") || pageUrl.contains("youtu.be")
        val activeTab = TabManager.getActiveTab()

        if (isYouTube) {
            val videoId = VideoDownloadHelper.extractYouTubeId(pageUrl)
            fetchAndShowYouTubeQualities(videoId, cleanTitle, pageUrl, activeTab?.lastMediaUrl)
        } else {
            val rawCandidate = if (videoSrc.isNotBlank() && !videoSrc.startsWith("blob:")) {
                videoSrc
            } else {
                activeTab?.lastMediaUrl ?: pageUrl
            }
            val dlUrl = VideoResolverHelper.resolveAbsoluteUrl(rawCandidate, pageUrl)
            val effRef = VideoResolverHelper.getEffectiveReferer(dlUrl, pageUrl)
            val cleanDlUrl = VideoResolverHelper.stripMediaFragment(VideoDownloadHelper.cleanVideoPlaybackUrl(dlUrl))
            val urlLeafTitle = try {
                val seg = Uri.parse(cleanDlUrl).lastPathSegment?.trim() ?: ""
                if (pageUrl.contains("gofile.io", ignoreCase = true) && seg.contains(".")) seg.substringBeforeLast(".") else cleanTitle
            } catch (_: Exception) { cleanTitle }
            val effectiveTitle = urlLeafTitle.ifBlank { cleanTitle }

            if (cleanDlUrl.substringBefore("?").lowercase().endsWith(".m3u8")) {
                dismissActiveProgressDialog()
                var hlsJob: kotlinx.coroutines.Job? = null
                val loading = ProgressDialog(this).apply {
                    setMessage("Memeriksa resolusi video...")
                    setCancelable(true)
                    setOnCancelListener { hlsJob?.cancel() }
                    show()
                }
                activeProgressDialog = loading
                hlsJob = lifecycleScope.launch(Dispatchers.Main) {
                    val variants = VideoDownloadHelper.fetchHlsQualities(cleanDlUrl, effRef, AntiBlockEngine.defaultUserAgent)
                    try { if (loading.isShowing) loading.dismiss() } catch (_: Exception) {}
                    if (activeProgressDialog === loading) activeProgressDialog = null
                    if (isFinishing || isDestroyed) return@launch

                    if (variants.isNotEmpty()) {
                        val labels = variants.map { it.label } + "📋 Salin Tautan Video"
                        AlertDialog.Builder(this@MainActivity)
                            .setTitle("Pilih Kualitas: $cleanTitle")
                            .setItems(labels.toTypedArray()) { _, which ->
                                if (which == variants.size) {
                                    val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                                    clipboard.setPrimaryClip(ClipData.newPlainText("URL Video", cleanDlUrl))
                                    Toast.makeText(this@MainActivity, "Tautan disalin ke papan klip!", Toast.LENGTH_SHORT).show()
                                } else {
                                    val chosen = variants[which]
                                    val fn = "${cleanTitle}_${chosen.resolution}.mp4"
                                    DownloadManagerHelper.download(
                                        this@MainActivity,
                                        chosen.videoUrl,
                                        chosen.userAgent ?: AntiBlockEngine.defaultUserAgent,
                                        "attachment; filename=\"$fn\"",
                                        "video/mp4",
                                        chosen.referer ?: effRef
                                    )
                                }
                            }
                            .setNegativeButton("Batal", null)
                            .show()
                    } else {
                        val items = arrayOf("🎬 Unduh Video (MP4 / HLS)", "📋 Salin Tautan Video")
                        AlertDialog.Builder(this@MainActivity)
                            .setTitle("Opsi Unduh Video: $cleanTitle")
                            .setItems(items) { _, which ->
                                when (which) {
                                    0 -> DownloadManagerHelper.download(
                                        this@MainActivity,
                                        cleanDlUrl,
                                        AntiBlockEngine.defaultUserAgent,
                                        "attachment; filename=\"$cleanTitle.mp4\"",
                                        "video/mp4",
                                        effRef
                                    )
                                    1 -> {
                                        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                                        clipboard.setPrimaryClip(ClipData.newPlainText("URL Video", cleanDlUrl))
                                        Toast.makeText(this@MainActivity, "Tautan disalin ke papan klip!", Toast.LENGTH_SHORT).show()
                                    }
                                }
                            }
                            .setNegativeButton("Batal", null)
                            .show()
                    }
                }
                return
            }

            val items = arrayOf(
                "🎬 Unduh Video Langsung (MP4)",
                "📋 Salin Tautan Video"
            )

            AlertDialog.Builder(this)
                .setTitle("Opsi Unduh Video: $effectiveTitle")
                .setItems(items) { _, which ->
                    when (which) {
                        0 -> {
                            val filename = if (effectiveTitle.endsWith(".mp4", ignoreCase = true) || effectiveTitle.endsWith(".mkv", ignoreCase = true)) effectiveTitle else "$effectiveTitle.mp4"
                            DownloadManagerHelper.download(
                                this,
                                cleanDlUrl,
                                AntiBlockEngine.defaultUserAgent,
                                "attachment; filename=\"$filename\"",
                                "video/mp4",
                                effRef
                            )
                        }
                        1 -> {
                            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                            clipboard.setPrimaryClip(ClipData.newPlainText("URL Video", cleanDlUrl))
                            Toast.makeText(this, "Tautan disalin ke papan klip!", Toast.LENGTH_SHORT).show()
                        }
                    }
                }
                .setNegativeButton("Batal", null)
                .show()
        }
    }

    private var lastWebTouchX = 0f
    private var lastWebTouchY = 0f

    /** Long-press on a video element / player container: detect via JS at touch point, then show the video menu. */
    private fun detectVideoAtTouchAndShowMenu(wv: WebView) {
        try {
            @Suppress("DEPRECATION")
            val scale = wv.scale.takeIf { it > 0f } ?: resources.displayMetrics.density
            val cssX = (lastWebTouchX / scale).toInt()
            val cssY = (lastWebTouchY / scale).toInt()
            val js = """
                (function(x, y) {
                    try {
                        var el = document.elementFromPoint(x, y);
                        if (!el) return '';
                        var v = (el.tagName === 'VIDEO' || el.tagName === 'IFRAME') ? el : (el.closest ? el.closest('video') : null);
                        if (!v && el.closest) {
                            var cont = el.closest('.plyr, .video-js, .jwplayer, .jw-wrapper, .video-link, .video-content, .player, #player, [class*="player" i], [id*="player" i]');
                            if (cont) v = cont.querySelector('video') || cont.querySelector('iframe') || cont;
                        }
                        if (!v) return '';
                        var r = v.getBoundingClientRect();
                        if (r.width < 120 || r.height < 70) return '';
                        var src = '';
                        if (v.tagName === 'VIDEO') {
                            src = v.currentSrc || v.src || (v.querySelector('source') ? v.querySelector('source').src : '');
                        } else if (v.tagName === 'IFRAME') {
                            src = v.src || v.getAttribute('data-src') || '';
                        }
                        return JSON.stringify({ src: src || '', tag: v.tagName });
                    } catch (e) { return ''; }
                })($cssX, $cssY);
            """.trimIndent()
            wv.evaluateJavascript(js) { result ->
                try {
                    if (result.isNullOrBlank() || result == "null" || result == "\"\"") return@evaluateJavascript
                    val clean = org.json.JSONTokener(result).nextValue() as? String ?: return@evaluateJavascript
                    if (clean.isBlank()) return@evaluateJavascript
                    val obj = JSONObject(clean)
                    val src = obj.optString("src", "").trim()
                    val pageUrl = wv.url ?: TabManager.getActiveTab()?.url ?: ""
                    if (!pageUrl.startsWith("http://") && !pageUrl.startsWith("https://")) return@evaluateJavascript
                    showVideoContextMenu(src, pageUrl, wv.title ?: "")
                } catch (_: Exception) {}
            }
        } catch (_: Exception) {}
    }

    private fun showVideoContextMenu(elementSrc: String, pageUrl: String, title: String) {
        val tab = TabManager.getActiveTab()
        val srcUsable = elementSrc.startsWith("http://") || elementSrc.startsWith("https://")
        val candidate = when {
            srcUsable && !VideoResolverHelper.isAdOrPreviewVideoUrl(elementSrc) -> elementSrc
            !tab?.lastMediaUrl.isNullOrBlank() -> tab!!.lastMediaUrl!!
            else -> pageUrl
        }
        val prefs = ProfileManager.getProfilePrefs(this)
        val defBrowserName = prefs.getString("pref_default_external_browser_name", "") ?: ""
        val defPlayerName = prefs.getString("pref_default_external_player_name", "") ?: ""
        val browserLabel = if (defBrowserName.isNotBlank()) "🌍 Buka di $defBrowserName" else "🌍 Buka Halaman di Browser Lain"
        val playerLabel = if (defPlayerName.isNotBlank()) "📺 Putar di $defPlayerName" else "📺 Putar dengan Aplikasi Pemutar Lain"
        val options = arrayOf(
            "🎬 Putar di Adenix Player (Bebas Iklan)",
            browserLabel,
            playerLabel,
            "⬇️ Unduh Video",
            "📋 Salin Tautan Halaman",
            "🔗 Bagikan Tautan Halaman"
        )
        val displayTitle = title.ifBlank { pageUrl }.let { if (it.length > 55) it.take(52) + "..." else it }
        AlertDialog.Builder(this)
            .setTitle("🎞️ $displayTitle")
            .setItems(options) { _, which ->
                when (which) {
                    0 -> playChosenMediaSource(candidate, title, pageUrl)
                    1 -> openInExternalBrowser(pageUrl)
                    2 -> openInExternalPlayer(candidate, title, pageUrl)
                    3 -> downloadChosenMediaSource(candidate, title, pageUrl)
                    4 -> {
                        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                        clipboard.setPrimaryClip(ClipData.newPlainText("URL Halaman", pageUrl))
                        Toast.makeText(this, "Tautan disalin ke papan klip", Toast.LENGTH_SHORT).show()
                    }
                    5 -> try {
                        val shareIntent = Intent(Intent.ACTION_SEND).apply {
                            type = "text/plain"
                            putExtra(Intent.EXTRA_TEXT, pageUrl)
                        }
                        startActivity(Intent.createChooser(shareIntent, "Bagikan Tautan"))
                    } catch (_: Exception) {}
                }
            }
            .setNegativeButton("Batal", null)
            .show()
    }

    private var lastDownloadPromptUrl: String? = null
    private var lastDownloadPromptMs: Long = 0L

    /** Shows a confirmation dialog ("Ya, Unduh" / "Tidak") before starting any web-triggered download. */
    fun confirmAndDownloadFromWeb(
        url: String,
        userAgent: String?,
        contentDisposition: String?,
        mimeType: String?,
        referer: String?,
        displayFilename: String? = null
    ) {
        if (isFinishing || isDestroyed) return
        if (DownloadManagerHelper.isWebAsset(url, displayFilename, mimeType)) return
        val now = System.currentTimeMillis()
        if (url == lastDownloadPromptUrl && (now - lastDownloadPromptMs) < 2500L) return
        lastDownloadPromptUrl = url
        lastDownloadPromptMs = now

        val fn = displayFilename ?: DownloadManagerHelper.resolveFilename(url, contentDisposition, mimeType)
        if (DownloadManagerHelper.isWebAsset(url, fn, mimeType)) return
        val host = try { Uri.parse(url).host ?: "" } catch (_: Exception) { "" }

        AlertDialog.Builder(this)
            .setTitle("⬇️ Konfirmasi Unduhan")
            .setMessage("Apakah Anda ingin mengunduh berkas ini?\n\n📄 $fn" + if (host.isNotBlank()) "\n🌐 $host" else "")
            .setPositiveButton("Ya, Unduh") { _, _ ->
                checkStoragePermissionForDownload()
                DownloadManagerHelper.download(this, url, userAgent, contentDisposition, mimeType, referer)
            }
            .setNegativeButton("Tidak", null)
            .show()
    }

    /** Renders a modern dark-glass Adenix error page instead of Android WebView's legacy white error screen. */
    private fun showModernErrorPage(view: WebView?, failingUrl: String, errorCode: Int, errorDesc: String) {
        val wv = view ?: return
        val safeUrlHtml = android.text.TextUtils.htmlEncode(failingUrl)
        val safeUrlJs = org.json.JSONObject.quote(failingUrl)
        val host = try { Uri.parse(failingUrl).host ?: failingUrl } catch (_: Exception) { failingUrl }
        val safeHost = android.text.TextUtils.htmlEncode(host)
        val descUpper = errorDesc.uppercase()
        val (title, subtitle) = when {
            descUpper.contains("NAME_NOT_RESOLVED") || errorCode == -2 ->
                "Situs Tidak Ditemukan" to "Alamat $safeHost tidak dapat ditemukan. Periksa kembali ejaan domain atau koneksi DNS Anda."
            descUpper.contains("INTERNET_DISCONNECTED") ->
                "Tidak Ada Koneksi Internet" to "Perangkat Anda sedang offline. Aktifkan Wi-Fi atau data seluler lalu muat ulang."
            descUpper.contains("TIMED_OUT") || errorCode == -8 ->
                "Koneksi Habis Waktu" to "Server $safeHost terlalu lama merespons. Coba muat ulang halaman beberapa saat lagi."
            descUpper.contains("CONNECTION_REFUSED") || descUpper.contains("CONNECTION_RESET") ->
                "Koneksi Ditolak" to "Server $safeHost menolak sambungan. Pastikan alamat benar atau coba aktifkan Anti-Blokir."
            else ->
                "Halaman Tidak Dapat Dimuat" to "Terjadi gangguan jaringan saat mengakses $safeHost. Silakan coba muat ulang halaman."
        }
        val codeLabel = android.text.TextUtils.htmlEncode(if (errorDesc.isNotBlank()) errorDesc else "ERR_CODE_$errorCode")
        val html = """
            <!DOCTYPE html>
            <html lang="id">
            <head>
                <meta charset="UTF-8">
                <meta name="viewport" content="width=device-width, initial-scale=1.0">
                <style>
                    * { box-sizing: border-box; margin: 0; padding: 0; }
                    body {
                        min-height: 100vh;
                        display: flex;
                        align-items: center;
                        justify-content: center;
                        padding: 24px;
                        font-family: system-ui, -apple-system, "Segoe UI", Roboto, sans-serif;
                        background: radial-gradient(circle at top, #13223D 0%, #090E1A 65%);
                        color: #F8FAFC;
                    }
                    .card {
                        width: 100%;
                        max-width: 420px;
                        background: rgba(15, 23, 42, 0.88);
                        border: 1px solid rgba(56, 189, 248, 0.22);
                        border-radius: 22px;
                        padding: 28px 24px;
                        text-align: center;
                        box-shadow: 0 20px 50px rgba(0, 0, 0, 0.55);
                    }
                    .badge {
                        width: 64px;
                        height: 64px;
                        margin: 0 auto 18px;
                        border-radius: 18px;
                        background: linear-gradient(135deg, rgba(56, 189, 248, 0.22), rgba(14, 165, 233, 0.08));
                        border: 1px solid rgba(56, 189, 248, 0.35);
                        display: flex;
                        align-items: center;
                        justify-content: center;
                        font-size: 28px;
                    }
                    h1 { font-size: 20px; font-weight: 700; margin-bottom: 10px; color: #F8FAFC; }
                    p { font-size: 14px; line-height: 1.55; color: #94A3B8; margin-bottom: 16px; word-break: break-word; }
                    .code-pill {
                        display: inline-block;
                        padding: 6px 12px;
                        border-radius: 999px;
                        background: rgba(239, 68, 68, 0.12);
                        border: 1px solid rgba(248, 113, 113, 0.28);
                        color: #FCA5A5;
                        font-family: ui-monospace, monospace;
                        font-size: 11px;
                        margin-bottom: 22px;
                        max-width: 100%;
                        overflow: hidden;
                        text-overflow: ellipsis;
                        white-space: nowrap;
                    }
                    .actions { display: flex; gap: 10px; }
                    button {
                        flex: 1;
                        border: 0;
                        border-radius: 14px;
                        padding: 13px 16px;
                        font-size: 14px;
                        font-weight: 600;
                        cursor: pointer;
                    }
                    .btn-primary {
                        background: linear-gradient(135deg, #0284C7, #38BDF8);
                        color: #081221;
                    }
                    .btn-secondary {
                        background: rgba(30, 41, 59, 0.9);
                        color: #E2E8F0;
                        border: 1px solid rgba(148, 163, 184, 0.22);
                    }
                    .url-note {
                        margin-top: 16px;
                        font-size: 11px;
                        color: #64748B;
                        word-break: break-all;
                    }
                </style>
            </head>
            <body>
                <div class="card">
                    <div class="badge">🌐</div>
                    <h1>$title</h1>
                    <p>$subtitle</p>
                    <div class="code-pill">$codeLabel</div>
                    <div class="actions">
                        <button class="btn-secondary" onclick="window.location.href='file:///android_asset/pages/newtab.html'">🏠 Beranda</button>
                        <button class="btn-primary" onclick="window.location.replace($safeUrlJs)">🔄 Muat Ulang</button>
                    </div>
                    <div class="url-note">$safeUrlHtml</div>
                </div>
            </body>
            </html>
        """.trimIndent()
        wv.post {
            wv.loadDataWithBaseURL(failingUrl, html, "text/html", "UTF-8", failingUrl)
        }
    }

    /** Opens [url] in the user's configured default external browser (or privacy browser when incognito is enabled). */
    private fun openInExternalBrowser(url: String) {
        try {
            val prefs = ProfileManager.getProfilePrefs(this)
            val savedPkg = prefs.getString("pref_default_external_browser_pkg", "") ?: ""
            val wantIncognito = prefs.getBoolean("pref_external_browser_incognito", false)

            // Chrome/Brave drop/ignore URLs when third-party apps pass EXTRA_OPEN_NEW_INCOGNITO_TAB;
            // only privacy-first browsers or Firefox support external private launches cleanly.
            val privacyFirstPkgs = listOf(
                "org.mozilla.focus",
                "com.duckduckgo.mobile.android",
                "org.torproject.torbrowser"
            )
            var targetPkg = savedPkg
            if (wantIncognito && (targetPkg.isBlank() || targetPkg == packageName)) {
                val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) PackageManager.MATCH_ALL else 0
                val installed = packageManager.queryIntentActivities(
                    Intent(Intent.ACTION_VIEW, Uri.parse("https://example.com")).addCategory(Intent.CATEGORY_BROWSABLE),
                    flags
                ).map { it.activityInfo.packageName }.toSet()
                targetPkg = privacyFirstPkgs.firstOrNull { it in installed } ?: ""
            }

            val viewIntent = Intent(Intent.ACTION_VIEW, Uri.parse(url)).apply {
                addCategory(Intent.CATEGORY_BROWSABLE)
                if (wantIncognito && (targetPkg.contains("firefox") || targetPkg.contains("fenix") || targetPkg in privacyFirstPkgs)) {
                    putExtra("private_tab", true)
                }
            }
            if (targetPkg.isNotBlank() && targetPkg != packageName) {
                try {
                    if (wantIncognito && !targetPkg.contains("firefox") && !targetPkg.contains("fenix") && targetPkg !in privacyFirstPkgs) {
                        Toast.makeText(this, "Browser ini membatasi incognito eksternal; membuka tautan langsung", Toast.LENGTH_SHORT).show()
                    }
                    startActivity(Intent(viewIntent).apply { setPackage(targetPkg) })
                    return
                } catch (_: Exception) {
                    // Saved browser uninstalled or unable to handle -> fall back to chooser
                }
            }
            val chooser = Intent.createChooser(viewIntent, "Buka dengan browser lain")
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) PackageManager.MATCH_ALL else 0
                val own = packageManager.queryIntentActivities(viewIntent, flags)
                    .filter { it.activityInfo.packageName == packageName }
                    .map { android.content.ComponentName(it.activityInfo.packageName, it.activityInfo.name) }
                if (own.isNotEmpty()) chooser.putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS, own.toTypedArray())
            }
            startActivity(chooser)
        } catch (_: Exception) {
            Toast.makeText(this, "Tidak ada browser lain yang terpasang", Toast.LENGTH_SHORT).show()
        }
    }

    /** Resolves the real stream and hands it to the user's default external video player or a chooser. */
    private fun openInExternalPlayer(candidate: String, title: String, pageUrl: String) {
        val ua = TabManager.getActiveTab()?.webView?.settings?.userAgentString ?: AntiBlockEngine.defaultUserAgent
        fun launch(streamUrl: String) {
            try {
                val prefs = ProfileManager.getProfilePrefs(this@MainActivity)
                val savedPkg = prefs.getString("pref_default_external_player_pkg", "") ?: ""
                val referer = VideoResolverHelper.getEffectiveReferer(streamUrl, pageUrl)
                val isHls = streamUrl.contains(".m3u8", ignoreCase = true)
                val needsProxy = !isHls && (streamUrl.contains("provider-removed.video", ignoreCase = true) ||
                    VideoResolverHelper.isRefererProtectedCdnStream(streamUrl))
                val playUrl = if (needsProxy) LocalStreamProxy.register(streamUrl, referer, ua) else streamUrl
                val intent = Intent(Intent.ACTION_VIEW).apply {
                    setDataAndType(Uri.parse(playUrl), if (isHls) "application/x-mpegURL" else "video/*")
                    putExtra("title", title)
                    if (referer.isNotBlank()) {
                        putExtra("headers", arrayOf("Referer", referer, "User-Agent", ua ?: ""))
                    }
                }
                if (savedPkg.isNotBlank() && savedPkg != packageName) {
                    try {
                        val directIntent = Intent(intent).apply { setPackage(savedPkg) }
                        startActivity(directIntent)
                        return
                    } catch (_: Exception) {
                        // Saved player uninstalled or unable to handle -> fall back to chooser
                    }
                }
                val chooser = Intent.createChooser(intent, "Putar dengan aplikasi")
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                    val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) PackageManager.MATCH_ALL else 0
                    val own = packageManager.queryIntentActivities(intent, flags)
                        .filter { it.activityInfo.packageName == packageName }
                        .map { android.content.ComponentName(it.activityInfo.packageName, it.activityInfo.name) }
                    if (own.isNotEmpty()) chooser.putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS, own.toTypedArray())
                }
                startActivity(chooser)
            } catch (_: Exception) {
                Toast.makeText(this, "Tidak ada aplikasi pemutar video lain", Toast.LENGTH_SHORT).show()
            }
        }

        if (VideoResolverHelper.isDirectMediaStream(candidate) && !VideoResolverHelper.isEmbedPlayerUrl(candidate)) {
            launch(candidate)
            return
        }
        Toast.makeText(this, "⏳ Mencari sumber video asli...", Toast.LENGTH_SHORT).show()
        VideoResolverHelper.resolvePlayableAsync(candidate, pageUrl, ua) { resolved, _, isDirect ->
            if (isFinishing) return@resolvePlayableAsync
            if (isDirect && resolved.isNotBlank()) {
                launch(resolved)
            } else {
                Toast.makeText(this, "Sumber video langsung tidak ditemukan, membuka di browser lain", Toast.LENGTH_SHORT).show()
                openInExternalBrowser(pageUrl)
            }
        }
    }

    private fun showLinkContextMenu(url: String, isCurrentPrivate: Boolean, imageUrl: String? = null) {
        val displayUrl = if (url.length > 55) url.take(52) + "..." else url
        val isVideoLink = url.contains(".mp4") || url.contains(".m3u8") || url.contains(".webm") || url.contains("videoplayback")

        val defBrowserName = ProfileManager.getProfilePrefs(this)
            .getString("pref_default_external_browser_name", "") ?: ""
        val extBrowserLabel = if (defBrowserName.isNotBlank()) "🌍 Buka di $defBrowserName" else "🌍 Buka di Browser Lain"

        val optList = mutableListOf<String>()
        if (isVideoLink) optList.add("🎬 Putar di Adenix Player (Bebas Iklan)")
        optList.add("🌐 Buka di Tab Baru")
        optList.add("🕶️ Buka di Tab Samaran Baru")
        optList.add(getString(R.string.ctx_open_clean_incognito))
        optList.add(extBrowserLabel)
        optList.add("📋 Salin Alamat Tautan")
        optList.add("🔗 Bagikan Tautan")
        optList.add("⬇️ Unduh Tautan")
        if (!imageUrl.isNullOrBlank() && imageUrl != url) {
            optList.add("🖼️ Buka Gambar di Tab Baru")
            optList.add("🖼️ Unduh Gambar")
        }
        val options = optList.toTypedArray()

        AlertDialog.Builder(this)
            .setTitle(displayUrl)
            .setItems(options) { _, which ->
                val selected = options[which]
                when {
                    selected == "🖼️ Buka Gambar di Tab Baru" && !imageUrl.isNullOrBlank() -> {
                        val currentTab = TabManager.getActiveTab()
                        val newTab = TabManager.createTab(imageUrl, isPrivate = isCurrentPrivate, parentTabId = currentTab?.id)
                        switchToTab(newTab)
                    }
                    selected == "🖼️ Unduh Gambar" && !imageUrl.isNullOrBlank() -> {
                        val ua = AntiBlockEngine.defaultUserAgent
                        DownloadManagerHelper.download(this, imageUrl, ua, null, "image/*", imageUrl)
                    }
                    selected.startsWith("🌍") -> {
                        openInExternalBrowser(url)
                    }
                    selected.startsWith("🎬") -> {
                        VideoPlayerActivity.start(
                            this,
                            url,
                            null,
                            TabManager.getActiveTab()?.url,
                            isPrivate = isCurrentPrivate || isCleanIncognitoMode
                        )
                    }
                    selected.startsWith("🌐") -> {
                        val currentTab = TabManager.getActiveTab()
                        val newTab = TabManager.createTab(url, isPrivate = isCurrentPrivate, parentTabId = currentTab?.id)
                        switchToTab(newTab)
                        Toast.makeText(this, "Dibuka di tab baru", Toast.LENGTH_SHORT).show()
                    }
                    selected.startsWith("🕶️") -> {
                        val currentTab = TabManager.getActiveTab()
                        val newTab = TabManager.createTab(url, isPrivate = true, parentTabId = currentTab?.id)
                        switchToTab(newTab)
                        Toast.makeText(this, "Dibuka di tab samaran", Toast.LENGTH_SHORT).show()
                    }
                    selected.startsWith("🧼") -> {
                        openCleanIncognito(url)
                    }
                    selected.startsWith("📋") -> {
                        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                        clipboard.setPrimaryClip(ClipData.newPlainText("URL Tautan", url))
                        Toast.makeText(this, "Tautan disalin ke papan klip", Toast.LENGTH_SHORT).show()
                    }
                    selected.startsWith("🔗") -> {
                        try {
                            val shareIntent = Intent(Intent.ACTION_SEND).apply {
                                type = "text/plain"
                                putExtra(Intent.EXTRA_TEXT, url)
                            }
                            startActivity(Intent.createChooser(shareIntent, "Bagikan Tautan"))
                        } catch (_: Exception) {}
                    }
                    selected.startsWith("⬇️") -> {
                        val ua = AntiBlockEngine.defaultUserAgent
                        DownloadManagerHelper.download(this, url, ua, null, null, url)
                    }
                }
            }
            .setNegativeButton("Batal", null)
            .show()
    }

    private fun showImageContextMenu(imageUrl: String, isCurrentPrivate: Boolean) {
        val displayUrl = if (imageUrl.length > 55) imageUrl.take(52) + "..." else imageUrl
        val options = arrayOf(
            "🌐 Buka Gambar di Tab Baru",
            "⬇️ Unduh Gambar",
            "📋 Salin Tautan Gambar",
            "🔗 Bagikan Gambar"
        )

        AlertDialog.Builder(this)
            .setTitle(displayUrl)
            .setItems(options) { _, which ->
                when (which) {
                    0 -> {
                        val newTab = TabManager.createTab(imageUrl, isPrivate = isCurrentPrivate)
                        switchToTab(newTab)
                    }
                    1 -> {
                        val ua = AntiBlockEngine.defaultUserAgent
                        DownloadManagerHelper.download(this, imageUrl, ua, null, "image/*", imageUrl)
                    }
                    2 -> {
                        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                        clipboard.setPrimaryClip(ClipData.newPlainText("URL Gambar", imageUrl))
                        Toast.makeText(this, "Tautan gambar disalin", Toast.LENGTH_SHORT).show()
                    }
                    3 -> {
                        try {
                            val shareIntent = Intent(Intent.ACTION_SEND).apply {
                                type = "text/plain"
                                putExtra(Intent.EXTRA_TEXT, imageUrl)
                            }
                            startActivity(Intent.createChooser(shareIntent, "Bagikan Gambar"))
                        } catch (_: Exception) {}
                    }
                }
            }
            .setNegativeButton("Batal", null)
            .show()
    }

    private fun fetchAndShowYouTubeQualities(
        videoId: String,
        cleanTitle: String,
        pageUrl: String,
        fallbackPlayerUrl: String?
    ) {
        dismissActiveProgressDialog()
        var ytJob: kotlinx.coroutines.Job? = null
        val progressDialog = ProgressDialog(this).apply {
            setMessage("Memeriksa kualitas video YouTube...")
            setCancelable(true)
            setOnCancelListener { ytJob?.cancel() }
            show()
        }
        activeProgressDialog = progressDialog

        ytJob = lifecycleScope.launch(Dispatchers.Main) {
            var options = listOf<VideoQualityOption>()
            var domStreamingJson: String? = null
            var domJsUrl: String = ""
            var domPot: String? = null

            // 1. Instant extraction from active YouTube WebView (streamingData, base.js URL, and live PO Token)
            val activeTab = TabManager.getActiveTab()
            val wv = activeTab?.webView
            if (wv != null && (pageUrl.contains("youtube.com", ignoreCase = true) || pageUrl.contains("youtu.be", ignoreCase = true))) {
                try {
                    val quotedId = org.json.JSONObject.quote(videoId)
                    val jsResult = kotlinx.coroutines.suspendCancellableCoroutine<String?> { cont ->
                        wv.evaluateJavascript("""
                            (function() {
                                try {
                                    var targetId = $quotedId;
                                    var candidates = [];
                                    var mp = document.getElementById('movie_player');
                                    if (mp && typeof mp.getPlayerResponse === 'function') {
                                        candidates.push(mp.getPlayerResponse());
                                    }
                                    var p = document.querySelector('ytm-player, ytd-player, #player');
                                    if (p && p.player_ && typeof p.player_.getPlayerResponse === 'function') {
                                        candidates.push(p.player_.getPlayerResponse());
                                    }
                                    if (window.ytplayer && window.ytplayer.bootstrapPlayerResponse) {
                                        candidates.push(window.ytplayer.bootstrapPlayerResponse);
                                    }
                                    if (window.ytInitialPlayerResponse) {
                                        candidates.push(window.ytInitialPlayerResponse);
                                    }
                                    if (window.ytplayer && window.ytplayer.config && window.ytplayer.config.args && window.ytplayer.config.args.raw_player_response) {
                                        try {
                                            var raw = window.ytplayer.config.args.raw_player_response;
                                            candidates.push(typeof raw === 'string' ? JSON.parse(raw) : raw);
                                        } catch(_) {}
                                    }
                                    var streamingData = null;
                                    for (var i = 0; i < candidates.length; i++) {
                                        var resp = candidates[i];
                                        if (!resp || !resp.streamingData) continue;
                                        var respId = resp.videoDetails && resp.videoDetails.videoId ? resp.videoDetails.videoId : '';
                                        if (targetId && respId && respId !== targetId) continue;
                                        streamingData = resp.streamingData;
                                        break;
                                    }
                                    var jsUrl = (window.ytplayer && window.ytplayer.config && window.ytplayer.config.assets && window.ytplayer.config.assets.js) || '';
                                    if (!jsUrl) {
                                        var sc = document.querySelector('script[src*="base.js"]');
                                        if (sc) jsUrl = sc.getAttribute('src') || '';
                                    }
                                    var pot = '';
                                    try {
                                        var entries = performance.getEntriesByType('resource') || [];
                                        for (var j = entries.length - 1; j >= 0; j--) {
                                            var u = entries[j].name || '';
                                            if (u.indexOf('googlevideo.com/videoplayback') !== -1 && u.indexOf('pot=') !== -1) {
                                                var parsedPot = new URL(u).searchParams.get('pot');
                                                if (parsedPot) { pot = parsedPot; break; }
                                            }
                                        }
                                    } catch(_) {}
                                    return JSON.stringify({
                                        streamingData: streamingData,
                                        jsUrl: jsUrl,
                                        pot: pot
                                    });
                                } catch(_) {}
                                return '';
                            })()
                        """.trimIndent()) { res ->
                            if (cont.isActive) cont.resumeWith(Result.success(res))
                        }
                    }

                    if (!jsResult.isNullOrBlank() && jsResult != "\"\"" && jsResult != "null") {
                        val unescaped = org.json.JSONTokener(jsResult).nextValue() as? String ?: jsResult
                        val infoObj = org.json.JSONObject(unescaped)
                        val sdObj = infoObj.optJSONObject("streamingData")
                        if (sdObj != null) domStreamingJson = sdObj.toString()
                        domJsUrl = infoObj.optString("jsUrl", "")
                        val p = infoObj.optString("pot", "")
                        if (p.isNotBlank()) domPot = p
                    }
                } catch (_: Exception) {}
            }

            var activePoToken = when {
                !domPot.isNullOrBlank() -> domPot
                !activeTab?.youtubePoToken.isNullOrBlank() && activeTab?.youtubePoTokenVideoId == videoId ->
                    activeTab?.youtubePoToken
                else -> null
            }

            // 2. Tier 1: Try ANDROID_VR Innertube (returns full unencrypted streams needing no PO Token)
            if (videoId.isNotBlank()) {
                options = VideoDownloadHelper.fetchYouTubeViaAndroidVr(videoId)
            }

            // 3. Tier 2: Ensure live BotGuard PO Token + base.js deciphering for full HD (1080p/720p/480p)
            if (options.count { !it.isAudioOnly } <= 1 && videoId.isNotBlank()) {
                var streamUa = AntiBlockEngine.defaultUserAgent
                var streamRef = "https://m.youtube.com/"
                var targetStreaming = domStreamingJson
                var targetJsUrl = domJsUrl

                // 3a. Prompt active WebView player to hd1080 if PO Token hasn't been captured yet (e.g. still on Auto 360p)
                if (activePoToken.isNullOrBlank() && wv != null) {
                    try {
                        wv.evaluateJavascript(
                            """
                            (function(){
                                try {
                                    var mp = document.getElementById('movie_player');
                                    if (mp) {
                                        if (mp.setPlaybackQualityRange) mp.setPlaybackQualityRange('hd1080', 'hd1080');
                                        if (mp.setPlaybackQuality) mp.setPlaybackQuality('hd1080');
                                        if (mp.getPlayerState && mp.getPlayerState() !== 1 && mp.playVideo) mp.playVideo();
                                    }
                                    var p = document.querySelector('ytm-player');
                                    if (p && p.player_ && p.player_.setPlaybackQualityRange) {
                                        p.player_.setPlaybackQualityRange('hd1080', 'hd1080');
                                    }
                                } catch(_) {}
                            })();
                            """.trimIndent(),
                            null
                        )
                        for (waitStep in 0 until 8) {
                            delay(200L)
                            val candidatePot = activeTab?.youtubePoToken
                            if (!candidatePot.isNullOrBlank() && activeTab.youtubePoTokenVideoId == videoId) {
                                activePoToken = candidatePot
                                break
                            }
                        }
                    } catch (_: Exception) {}
                }

                // 3b. If MWEB stayed on progressive 360p without pot, capture live Desktop MSE BotGuard session + pot
                if (activePoToken.isNullOrBlank()) {
                    val desktopSession = VideoDownloadHelper.acquireDesktopYouTubeSession(this@MainActivity, videoId)
                    if (desktopSession != null && desktopSession.poToken.isNotBlank()) {
                        activePoToken = desktopSession.poToken
                        targetStreaming = desktopSession.streamingDataJson
                        targetJsUrl = desktopSession.jsUrl
                        streamUa = desktopSession.userAgent
                        streamRef = desktopSession.referer
                    }
                }

                if (targetStreaming.isNullOrBlank() || targetJsUrl.isBlank()) {
                    val fetchedMweb = VideoDownloadHelper.fetchMwebWatchData(videoId)
                    if (fetchedMweb != null) {
                        if (targetStreaming.isNullOrBlank()) targetStreaming = fetchedMweb.first
                        if (targetJsUrl.isBlank()) targetJsUrl = fetchedMweb.second
                    }
                }

                if (!targetStreaming.isNullOrBlank()) {
                    val decipheredOptions = VideoDownloadHelper.decipherStreamingDataWithBaseJs(
                        this@MainActivity,
                        targetStreaming,
                        targetJsUrl,
                        activePoToken,
                        streamUa,
                        streamRef
                    )
                    if (decipheredOptions.isNotEmpty()) {
                        options = VideoDownloadHelper.mergeQualityOptions(options, decipheredOptions)
                    }
                }
            }

            // 4. Tier 3: Fallback Innertube (IOS) / Invidious / Piped when fewer than 2 video qualities found
            if (options.count { !it.isAudioOnly } <= 1 && videoId.isNotBlank()) {
                val fallbackOptions = VideoDownloadHelper.fetchYouTubeFormats(videoId)
                if (fallbackOptions.isNotEmpty()) {
                    options = VideoDownloadHelper.mergeQualityOptions(options, fallbackOptions)
                }
            }

            try {
                if (progressDialog.isShowing) progressDialog.dismiss()
            } catch (_: Exception) {}
            if (activeProgressDialog === progressDialog) activeProgressDialog = null
            if (isFinishing || isDestroyed) return@launch

            val optionsList = options.toMutableList()
            val isUsableDirectFallback = !fallbackPlayerUrl.isNullOrBlank() &&
                (fallbackPlayerUrl.contains("googlevideo.com") || fallbackPlayerUrl.contains("videoplayback")) &&
                !fallbackPlayerUrl.contains("ump=1") && !fallbackPlayerUrl.contains("srfvp=1")
            val hasDirectCdn = optionsList.isEmpty() && isUsableDirectFallback

            if (optionsList.isNotEmpty() || hasDirectCdn) {
                val labels = mutableListOf<String>()
                if (hasDirectCdn) {
                    labels.add("⚡ Aliran Langsung YouTube (Kecepatan Maksimal / Direct CDN)")
                }
                optionsList.forEach { opt ->
                    val sizePart = if (!opt.sizeFormatted.isNullOrEmpty()) " [${opt.sizeFormatted}]" else ""
                    labels.add("${opt.label}$sizePart")
                }
                labels.add("📋 Salin Tautan Video YouTube")

                AlertDialog.Builder(this@MainActivity)
                    .setTitle("Pilih Kualitas: $cleanTitle")
                    .setItems(labels.toTypedArray()) { _, which ->
                        if (hasDirectCdn && which == 0) {
                            val cleanUrl = VideoDownloadHelper.cleanVideoPlaybackUrl(fallbackPlayerUrl!!)
                            val filename = "${cleanTitle}_Direct.mp4"
                            DownloadManagerHelper.download(
                                this@MainActivity,
                                cleanUrl,
                                AntiBlockEngine.defaultUserAgent,
                                "attachment; filename=\"$filename\"",
                                "video/mp4",
                                pageUrl
                            )
                        } else {
                            val adjustedWhich = if (hasDirectCdn) which - 1 else which
                            if (adjustedWhich == optionsList.size) {
                                val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                                clipboard.setPrimaryClip(ClipData.newPlainText("URL Video", pageUrl))
                                Toast.makeText(this@MainActivity, "Tautan YouTube disalin!", Toast.LENGTH_SHORT).show()
                            } else {
                                val selected = optionsList[adjustedWhich]
                                val filename = "${cleanTitle}_${selected.resolution}.${selected.extension}"
                                val streamUa = selected.userAgent ?: AntiBlockEngine.defaultUserAgent
                                val streamRef = selected.referer
                                if (selected.audioUrl != null) {
                                    DownloadManagerHelper.downloadMuxedVideo(
                                        this@MainActivity,
                                        selected.videoUrl,
                                        selected.audioUrl,
                                        filename,
                                        selected.resolution,
                                        selected.extension,
                                        streamRef,
                                        selected.totalSizeBytes,
                                        selected.fallbackDirectUrl,
                                        streamUa
                                    )
                                } else {
                                    DownloadManagerHelper.download(
                                        this@MainActivity,
                                        selected.videoUrl,
                                        streamUa,
                                        "attachment; filename=\"$filename\"",
                                        if (selected.isAudioOnly) {
                                            if (selected.extension == "opus") "audio/webm" else "audio/mp4"
                                        } else if (selected.extension == "webm") {
                                            "video/webm"
                                        } else {
                                            "video/mp4"
                                        },
                                        streamRef,
                                        selected.totalSizeBytes
                                    )
                                }
                            }
                        }
                    }
                    .setNegativeButton("Batal", null)
                    .show()
            } else if (!fallbackPlayerUrl.isNullOrEmpty() && !pageUrl.contains("youtube.com") && !pageUrl.contains("youtu.be")) {
                val cleanUrl = VideoDownloadHelper.cleanVideoPlaybackUrl(fallbackPlayerUrl)
                val filename = "${cleanTitle}.mp4"
                Toast.makeText(this@MainActivity, "Mengunduh langsung dari pemutar...", Toast.LENGTH_SHORT).show()
                DownloadManagerHelper.download(
                    this@MainActivity,
                    cleanUrl,
                    AntiBlockEngine.defaultUserAgent,
                    "attachment; filename=\"$filename\"",
                    "video/mp4",
                    null
                )
            } else {
                Toast.makeText(this@MainActivity, "Gagal memuat kualitas video dengan suara. Coba putar video sejenak lalu unduh lagi.", Toast.LENGTH_LONG).show()
            }
        }
    }

    private var tabSwitcherShowPrivate = false

    private fun captureCurrentTabThumbnail() {
        if (isFinishing || isDestroyed || isSwitchingTab) return
        if (binding.fullscreenVideoContainer.visibility == View.VISIBLE || customView != null) return
        val tab = TabManager.getActiveTab() ?: return
        val wv = tab.webView ?: return
        if (wv.parent !== binding.webContainer || !wv.isAttachedToWindow || wv.width <= 0 || wv.height <= 0) return
        try {
            val w = (wv.width / 4).coerceAtLeast(1)
            val h = (wv.height / 4).coerceAtLeast(1)
            val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.RGB_565)
            val canvas = Canvas(bmp)
            canvas.scale(0.25f, 0.25f)
            wv.draw(canvas)
            tab.thumbnail = bmp
        } catch (_: Exception) {}
    }

    private fun showVisualTabSwitcher() {
        exitFullscreenVideo()
        captureCurrentTabThumbnail()
        hideOmniboxSuggestions()
        binding.etOmnibox.clearFocus()
        hideKeyboard()

        val activeTab = TabManager.getActiveTab()
        pauseTabWebViewMedia(activeTab?.webView)
        tabSwitcherShowPrivate = if (isCleanIncognitoMode) true else (activeTab?.isPrivate ?: false)
        binding.btnTabSegmentNormal.visibility = if (isCleanIncognitoMode) View.GONE else View.VISIBLE

        updateTabSwitcherSegments()
        binding.etTabSearch.setText("")
        refreshTabSwitcherGrid()

        binding.tabSwitcherOverlay.visibility = View.VISIBLE
    }

    private fun hideVisualTabSwitcher() {
        binding.tabSwitcherOverlay.visibility = View.GONE
        hideKeyboard()
        TabManager.getActiveTab()?.webView?.let { wv ->
            (wv as? AdenixWebView)?.apply {
                isActiveForegroundTab = true
                refreshBackgroundPlaybackPref()
            }
            try { wv.onResume() } catch (_: Exception) {}
        }
        restoreVisibleBrowserChrome()
    }

    private fun updateTabSwitcherSegments() {
        if (tabSwitcherShowPrivate) {
            binding.btnTabSegmentPrivate.setBackgroundResource(R.drawable.bg_badge_on)
            binding.btnTabSegmentPrivate.setTextColor(Color.WHITE)
            binding.btnTabSegmentNormal.setBackgroundResource(0)
            binding.btnTabSegmentNormal.setTextColor(ContextCompat.getColor(this, R.color.text_secondary_dark))
        } else {
            binding.btnTabSegmentNormal.setBackgroundResource(R.drawable.bg_badge_on)
            binding.btnTabSegmentNormal.setTextColor(Color.WHITE)
            binding.btnTabSegmentPrivate.setBackgroundResource(0)
            binding.btnTabSegmentPrivate.setTextColor(ContextCompat.getColor(this, R.color.text_secondary_dark))
        }
    }

    private fun setupTabSwitcherRecyclerView() {
        binding.gridTabs.layoutManager = GridLayoutManager(this, 2)
        val swipeCallback = object : ItemTouchHelper.SimpleCallback(
            0,
            ItemTouchHelper.LEFT or ItemTouchHelper.RIGHT
        ) {
            override fun onMove(
                recyclerView: RecyclerView,
                viewHolder: RecyclerView.ViewHolder,
                target: RecyclerView.ViewHolder
            ): Boolean = false

            override fun onSwiped(viewHolder: RecyclerView.ViewHolder, direction: Int) {
                val pos = viewHolder.bindingAdapterPosition
                if (pos != RecyclerView.NO_POSITION) {
                    val adapter = binding.gridTabs.adapter as? TabRecyclerAdapter
                    val tab = adapter?.getTabAt(pos)
                    if (tab != null) {
                        adapter.removeTabAt(pos)
                        closeTabById(tab.id, skipAdapterNotify = true)
                    }
                }
            }

            override fun onChildDraw(
                c: Canvas,
                recyclerView: RecyclerView,
                viewHolder: RecyclerView.ViewHolder,
                dX: Float,
                dY: Float,
                actionState: Int,
                isCurrentlyActive: Boolean
            ) {
                if (actionState == ItemTouchHelper.ACTION_STATE_SWIPE) {
                    val width = viewHolder.itemView.width.toFloat()
                    val swipeFraction = (Math.abs(dX) / width).coerceIn(0f, 1f)
                    val alpha = (1.0f - swipeFraction * 0.82f).coerceIn(0.18f, 1.0f)
                    val scale = (1.0f - swipeFraction * 0.10f).coerceIn(0.90f, 1.0f)
                    viewHolder.itemView.alpha = alpha
                    viewHolder.itemView.scaleX = scale
                    viewHolder.itemView.scaleY = scale
                }
                super.onChildDraw(c, recyclerView, viewHolder, dX, dY, actionState, isCurrentlyActive)
            }

            override fun clearView(
                recyclerView: RecyclerView,
                viewHolder: RecyclerView.ViewHolder
            ) {
                super.clearView(recyclerView, viewHolder)
                viewHolder.itemView.alpha = 1.0f
                viewHolder.itemView.scaleX = 1.0f
                viewHolder.itemView.scaleY = 1.0f
            }
        }
        val itemTouchHelper = ItemTouchHelper(swipeCallback)
        itemTouchHelper.attachToRecyclerView(binding.gridTabs)
    }

    private fun refreshTabSwitcherGrid() {
        val query = binding.etTabSearch.text?.toString()?.trim() ?: ""
        val filtered = TabManager.tabs.filter { tab ->
            tab.isPrivate == tabSwitcherShowPrivate &&
            (query.isEmpty() || tab.title.contains(query, ignoreCase = true) || tab.url.contains(query, ignoreCase = true))
        }
        binding.gridTabs.adapter = TabRecyclerAdapter(filtered.toMutableList())
        binding.tvTabCount.text = TabManager.tabs.size.toString()
    }

    private fun closeTabById(tabId: String, skipAdapterNotify: Boolean = false) {
        val originalIndex = TabManager.tabs.indexOfFirst { it.id == tabId }
        if (originalIndex >= 0) {
            val closedTab = TabManager.tabs.getOrNull(originalIndex)
            closedTab?.webView?.let { wv ->
                clearDocStartScripts(wv)
            }
            if (closedTab != null) {
                synchronized(tabCapturedMedia) { tabCapturedMedia.remove(closedTab) }
            }
            val parentId = closedTab?.parentTabId
            val wasActive = (TabManager.getActiveTab()?.id == tabId)
            if (wasActive) exitFullscreenVideo()
            TabManager.closeTab(originalIndex)
            if (TabManager.tabs.isEmpty()) {
                val fresh = TabManager.createTab("adenix://newtab", isPrivate = tabSwitcherShowPrivate)
                switchToTab(fresh)
                refreshTabSwitcherGrid()
                return
            } else if (wasActive) {
                val parentTab = if (!parentId.isNullOrEmpty()) TabManager.tabs.find { it.id == parentId } else null
                val prevSameMode = TabManager.getPreviousActiveTab()?.takeIf { isCleanIncognitoMode || it.isPrivate == tabSwitcherShowPrivate }
                val nextTab = parentTab ?: prevSameMode ?: TabManager.getActiveTab() ?: TabManager.tabs.first()
                switchToTab(nextTab)
            }
            binding.tvTabCount.text = TabManager.tabs.size.toString()
            if (!skipAdapterNotify || wasActive) {
                refreshTabSwitcherGrid()
            } else {
                val query = binding.etTabSearch.text?.toString()?.trim() ?: ""
                val remaining = TabManager.tabs.filter { tab ->
                    tab.isPrivate == tabSwitcherShowPrivate &&
                    (query.isEmpty() || tab.title.contains(query, ignoreCase = true) || tab.url.contains(query, ignoreCase = true))
                }
                if (remaining.isEmpty()) {
                    refreshTabSwitcherGrid()
                }
            }
        }
    }

    inner class TabViewHolder(val itemView: View) : RecyclerView.ViewHolder(itemView) {
        val cardRoot: View = itemView.findViewById(R.id.tabCardRoot)
        val ivFavicon: ImageView = itemView.findViewById(R.id.ivTabFavicon)
        val tvTitle: TextView = itemView.findViewById(R.id.tvTabTitle)
        val btnClose: ImageView = itemView.findViewById(R.id.btnTabClose)
        val ivThumbnail: ImageView = itemView.findViewById(R.id.ivTabThumbnail)
        val layoutPlaceholder: View = itemView.findViewById(R.id.layoutPlaceholder)
        val tvPlaceholderUrl: TextView = itemView.findViewById(R.id.tvPlaceholderUrl)
    }

    inner class TabRecyclerAdapter(private val displayedTabs: MutableList<TabModel>) :
        RecyclerView.Adapter<TabViewHolder>() {

        override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): TabViewHolder {
            val view = LayoutInflater.from(parent.context).inflate(R.layout.item_tab_card, parent, false)
            return TabViewHolder(view)
        }

        override fun getItemCount(): Int = displayedTabs.size

        fun getTabAt(pos: Int): TabModel? {
            return if (pos in 0 until displayedTabs.size) displayedTabs[pos] else null
        }

        fun removeTabAt(pos: Int) {
            if (pos in 0 until displayedTabs.size) {
                displayedTabs.removeAt(pos)
                notifyItemRemoved(pos)
            }
        }

        override fun onBindViewHolder(holder: TabViewHolder, position: Int) {
            val tab = displayedTabs[position]
            val isActive = (TabManager.getActiveTab()?.id == tab.id)

            holder.itemView.alpha = 1.0f
            holder.itemView.scaleX = 1.0f
            holder.itemView.scaleY = 1.0f

            if (tab.isPrivate) {
                holder.cardRoot.setBackgroundResource(
                    if (isActive) R.drawable.bg_tab_card_private_active else R.drawable.bg_tab_card_private
                )
            } else {
                holder.cardRoot.setBackgroundResource(
                    if (isActive) R.drawable.bg_tab_card_active else R.drawable.bg_tab_card
                )
            }

            holder.tvTitle.text = tab.title
            if (tab.favicon != null) {
                holder.ivFavicon.setImageBitmap(tab.favicon)
            } else {
                holder.ivFavicon.setImageResource(R.drawable.adenix_logo)
            }

            if (tab.thumbnail != null) {
                holder.ivThumbnail.visibility = View.VISIBLE
                holder.ivThumbnail.setImageBitmap(tab.thumbnail)
                holder.layoutPlaceholder.visibility = View.GONE
            } else {
                holder.ivThumbnail.visibility = View.GONE
                holder.layoutPlaceholder.visibility = View.VISIBLE
                val newTabLabel = holder.itemView.context.getString(R.string.new_tab)
                holder.tvPlaceholderUrl.text = if (tab.url == "adenix://newtab" || tab.url.startsWith("file:///android_asset/pages/newtab.html")) newTabLabel else tab.url
            }

            holder.btnClose.setOnClickListener {
                closeTabById(tab.id, skipAdapterNotify = false)
            }

            holder.cardRoot.setOnClickListener {
                val originalIndex = TabManager.tabs.indexOfFirst { it.id == tab.id }
                if (originalIndex >= 0) {
                    switchToTab(tab)
                    hideVisualTabSwitcher()
                }
            }
        }
    }

    private fun showTabSwitcherMenu(anchorView: View) {
        val themedContext = ContextThemeWrapper(this, R.style.AdenixPopupMenuTheme)
        val popup = PopupMenu(themedContext, anchorView)
        popup.menuInflater.inflate(R.menu.tab_switcher_menu, popup.menu)
        popup.setForceShowIcon(true)
        popup.setOnMenuItemClickListener { item ->
            when (item.itemId) {
                R.id.menu_ts_new_tab -> {
                    val tab = TabManager.createTab("adenix://newtab", isPrivate = false)
                    switchToTab(tab)
                    hideVisualTabSwitcher()
                    true
                }
                R.id.menu_ts_new_private_tab -> {
                    val tab = TabManager.createTab("adenix://newtab", isPrivate = true)
                    switchToTab(tab)
                    hideVisualTabSwitcher()
                    true
                }
                R.id.menu_ts_clean_incognito -> {
                    hideVisualTabSwitcher()
                    openCleanIncognito()
                    true
                }
                R.id.menu_ts_close_all -> {
                    if (isCleanIncognitoMode) {
                        wipeCleanIncognitoStorage(true)
                    }
                    TabManager.closeAllTabs()
                    val tab = TabManager.createTab("adenix://newtab", isPrivate = tabSwitcherShowPrivate || isCleanIncognitoMode)
                    switchToTab(tab)
                    refreshTabSwitcherGrid()
                    hideVisualTabSwitcher()
                    true
                }
                R.id.menu_ts_clear_data -> {
                    showDestroySiteDataDialog()
                    true
                }
                R.id.menu_ts_settings -> {
                    startActivity(Intent(this, SettingsActivity::class.java))
                    hideVisualTabSwitcher()
                    true
                }
                else -> false
            }
        }
        popup.show()
    }

    private fun showDestroySiteDataDialog() {
        AlertDialog.Builder(this)
            .setTitle("Musnahkan data situs?")
            .setMessage("Pemusnahan data akan menghapus data situs dan menutup semua tab. Tindakan ini tidak dapat dibatalkan.")
            .setNeutralButton("Batal", null)
            .setPositiveButton("Musnahkan Data") { _, _ ->
                try {
                    if (isCleanIncognitoMode) {
                        wipeCleanIncognitoStorage(true)
                    } else {
                        val cookieManager = CookieManager.getInstance()
                        cookieManager.removeAllCookies(null)
                        cookieManager.flush()
                        WebStorage.getInstance().deleteAllData()
                        HistoryManager.clearAll(this)
                    }
                    TabManager.closeAllTabs()
                    val freshTab = TabManager.createTab("adenix://newtab", isPrivate = isCleanIncognitoMode)
                    switchToTab(freshTab)
                    hideVisualTabSwitcher()
                    Toast.makeText(this, "🔥 Seluruh data situs telah dimusnahkan", Toast.LENGTH_SHORT).show()
                } catch (e: Exception) {
                    Toast.makeText(this, "Gagal memusnahkan data: ${e.message}", Toast.LENGTH_SHORT).show()
                }
            }
            .show()
    }

    inner class AdenixWebAppInterface(private val ownerTab: TabModel? = null) {
        @JavascriptInterface
        fun getLanguage(): String {
            return LocaleHelper.getLanguage(this@MainActivity)
        }

        @JavascriptInterface
        fun getPrivacyStats(): String {
            val blocked = ShieldsEngine.getBlockedFormatted()
            val dataSaved = ShieldsEngine.getDataSavedFormatted()
            val timeSaved = ShieldsEngine.getTimeSavedFormatted()
            return "{\"blocked\":\"$blocked\",\"dataSaved\":\"$dataSaved\",\"timeSaved\":\"$timeSaved\"}"
        }

        @JavascriptInterface
        fun openInNewTab(url: String, isPrivate: Boolean) {
            runOnUiThread {
                val currentTab = TabManager.getActiveTab()
                val tab = TabManager.createTab(url, isPrivate = isPrivate, parentTabId = currentTab?.id)
                switchToTab(tab)
            }
        }

        @JavascriptInterface
        fun downloadUrl(url: String) {
            runOnUiThread {
                DownloadManagerHelper.download(this@MainActivity, url, AntiBlockEngine.defaultUserAgent, null, null, null)
            }
        }

        @JavascriptInterface
        fun downloadVideo(videoSrc: String, pageUrl: String, pageTitle: String) {
            runOnUiThread {
                showVideoDownloadDialog(videoSrc, pageUrl, pageTitle)
            }
        }

        @JavascriptInterface
        fun onVideoDetected(videoUrl: String, title: String?, pageUrl: String?) {
            runOnUiThread {
                val targetTab = ownerTab ?: TabManager.getActiveTab() ?: return@runOnUiThread
                if (videoUrl.isNotBlank() && !VideoResolverHelper.isAdOrPreviewVideoUrl(videoUrl)) {
                    targetTab.lastMediaUrl = videoUrl
                    val lower = videoUrl.lowercase().substringBefore("?").substringBefore("#")
                    if (!lower.endsWith(".ts") && !lower.endsWith(".m4s")) {
                        synchronized(tabCapturedMedia) {
                            val set = tabCapturedMedia.getOrPut(targetTab) { LinkedHashSet() }
                            if (set.size > 16) set.clear()
                            set.add(videoUrl)
                        }
                    }
                    if (targetTab == TabManager.getActiveTab()) {
                        updateFloatingDownloadButton()
                    }
                }
            }
        }

        @JavascriptInterface
        fun onMediaPlaybackError(mediaUrl: String?) {
            val cleanUrl = mediaUrl?.trim() ?: return
            if (!cleanUrl.startsWith("http://") && !cleanUrl.startsWith("https://")) return
            if (VideoResolverHelper.isAdOrPreviewVideoUrl(cleanUrl)) return
            // Register synchronously before UI retry so WebView's retry request immediately uses AntiBlockEngine + clean media headers
            AntiBlockEngine.markMediaProxyHost(cleanUrl)
            val pageRef = ownerTab?.url
            if (!pageRef.isNullOrBlank()) {
                VideoResolverHelper.registerStreamReferer(cleanUrl, pageRef)
            }
            runOnUiThread {
                val targetTab = ownerTab ?: TabManager.getActiveTab() ?: return@runOnUiThread
                val lower = cleanUrl.lowercase().substringBefore("?").substringBefore("#")
                if (!lower.endsWith(".ts") && !lower.endsWith(".m4s")) {
                    if (targetTab.lastMediaUrl.isNullOrBlank()) {
                        targetTab.lastMediaUrl = cleanUrl
                    }
                    synchronized(tabCapturedMedia) {
                        val set = tabCapturedMedia.getOrPut(targetTab) { LinkedHashSet() }
                        if (set.size > 16) set.clear()
                        set.add(cleanUrl)
                    }
                    if (targetTab == TabManager.getActiveTab()) {
                        updateFloatingDownloadButton()
                    }
                }
            }
        }

        @JavascriptInterface
        fun onYoutubePoToken(videoId: String?, pot: String?) {
            runOnUiThread {
                val targetTab = ownerTab ?: TabManager.getActiveTab() ?: return@runOnUiThread
                if (!pot.isNullOrBlank()) {
                    targetTab.youtubePoToken = pot
                    if (!videoId.isNullOrBlank()) {
                        targetTab.youtubePoTokenVideoId = videoId
                    }
                }
            }
        }

        @JavascriptInterface
        fun allowExternalNav(url: String?) {
            if (!url.isNullOrBlank()) {
                lastApprovedExternalNavUrl = url
                lastApprovedExternalNavMs = System.currentTimeMillis()
            }
        }

        @JavascriptInterface
        fun shouldProxyNonGet(url: String?): Boolean {
            val pageHost = ownerTab?.url?.let { try { Uri.parse(it).host } catch (_: Exception) { null } }
            return AntiBlockEngine.shouldProxyNonGetRequest(url, pageHost, allowNetworkProbe = false)
        }

        @JavascriptInterface
        fun shouldProxyFallbackOnError(url: String?): Boolean {
            val pageHost = ownerTab?.url?.let { try { Uri.parse(it).host } catch (_: Exception) { null } }
            return AntiBlockEngine.shouldProxyNonGetRequest(url, pageHost, allowNetworkProbe = true)
        }

        @JavascriptInterface
        fun proxyHttpAsync(
            reqId: String?,
            frameToken: String?,
            callerOrigin: String?,
            method: String?,
            url: String?,
            headersJson: String?,
            bodyStr: String?,
            isBase64: Boolean
        ) {
            val cleanId = reqId?.takeIf { it.isNotBlank() && it.length <= 64 } ?: return
            val targetUrl = url?.trim()?.takeIf { it.startsWith("http://") || it.startsWith("https://") } ?: return
            val cleanMethod = method?.trim()?.uppercase() ?: "POST"
            val pageHost = ownerTab?.url?.let { try { Uri.parse(it).host } catch (_: Exception) { null } }
            if (!AntiBlockEngine.shouldProxyNonGetRequest(targetUrl, pageHost, allowNetworkProbe = false)) {
                // Allow background IO thread probe below if DNS hasn't been cached yet
                lifecycleScope.launch(Dispatchers.IO) {
                    if (!AntiBlockEngine.shouldProxyNonGetRequest(targetUrl, pageHost, allowNetworkProbe = true)) {
                        dispatchHttpBridgeResult(cleanId, frameToken ?: "", callerOrigin ?: "", false, 0, "", "{}", "", targetUrl)
                        return@launch
                    }
                    executeProxyRequestOnIo(cleanId, frameToken ?: "", callerOrigin ?: "", cleanMethod, targetUrl, headersJson, bodyStr, isBase64)
                }
                return
            }

            lifecycleScope.launch(Dispatchers.IO) {
                executeProxyRequestOnIo(cleanId, frameToken ?: "", callerOrigin ?: "", cleanMethod, targetUrl, headersJson, bodyStr, isBase64)
            }
        }

        private fun executeProxyRequestOnIo(
            cleanId: String,
            frameToken: String,
            callerOrigin: String,
            cleanMethod: String,
            targetUrl: String,
            headersJson: String?,
            bodyStr: String?,
            isBase64: Boolean
        ) {
            val hdrMap = LinkedHashMap<String, String>()
            try {
                if (!headersJson.isNullOrBlank()) {
                    val obj = JSONObject(headersJson)
                    val keys = obj.keys()
                    while (keys.hasNext()) {
                        val k = keys.next()
                        val v = obj.optString(k, "")
                        if (k.isNotBlank()) hdrMap[k] = v
                    }
                }
            } catch (_: Exception) {}
            if (!hdrMap.keys.any { it.equals("referer", true) } && !ownerTab?.url.isNullOrBlank()) {
                ownerTab?.url?.let { hdrMap["Referer"] = it }
            }
            if (!hdrMap.keys.any { it.equals("origin", true) } && !callerOrigin.isNullOrBlank() && callerOrigin != "null") {
                hdrMap["Origin"] = callerOrigin
            }

            val res = AntiBlockEngine.executeRawHttpRequest(
                url = targetUrl,
                method = cleanMethod,
                requestHeaders = hdrMap,
                bodyStr = bodyStr,
                isBodyBase64 = isBase64
            )
            if (res == null) {
                dispatchHttpBridgeResult(cleanId, frameToken, callerOrigin, false, 0, "", "{}", "", targetUrl)
                return
            }

            val respHdrObj = JSONObject()
            res.headers.forEach { (k, v) ->
                try { respHdrObj.put(k, v) } catch (_: Exception) {}
            }
            val b64 = android.util.Base64.encodeToString(res.bodyBytes, android.util.Base64.NO_WRAP)
            dispatchHttpBridgeResult(
                reqId = cleanId,
                frameToken = frameToken,
                callerOrigin = callerOrigin,
                ok = true,
                status = res.status,
                statusText = res.statusText,
                headersJson = respHdrObj.toString(),
                b64Body = b64,
                finalUrl = res.finalUrl
            )
        }

        private fun dispatchHttpBridgeResult(
            reqId: String,
            frameToken: String,
            callerOrigin: String,
            ok: Boolean,
            status: Int,
            statusText: String,
            headersJson: String,
            b64Body: String,
            finalUrl: String
        ) {
            runOnUiThread {
                val wv = (ownerTab ?: TabManager.getActiveTab())?.webView ?: return@runOnUiThread
                val jsCall = "window.__adenixDispatchHttpResult&&window.__adenixDispatchHttpResult(" +
                    JSONObject.quote(reqId) + "," +
                    ok + "," +
                    status + "," +
                    JSONObject.quote(statusText) + "," +
                    JSONObject.quote(headersJson) + "," +
                    JSONObject.quote(b64Body) + "," +
                    JSONObject.quote(finalUrl) + "," +
                    JSONObject.quote(callerOrigin) + "," +
                    JSONObject.quote(frameToken) + ");"
                try {
                    wv.evaluateJavascript(jsCall, null)
                } catch (_: Exception) {}
            }
        }

        @JavascriptInterface
        fun playInNativePlayer(videoUrl: String, title: String?, pageUrl: String?) {
            runOnUiThread {
                val targetTab = ownerTab ?: TabManager.getActiveTab()
                val pUrl = if (!pageUrl.isNullOrBlank()) pageUrl else targetTab?.url
                val t = if (!title.isNullOrBlank()) title else targetTab?.title
                VideoPlayerActivity.start(
                    this@MainActivity,
                    videoUrl,
                    t,
                    pUrl,
                    isPrivate = targetTab?.isPrivate == true || isCleanIncognitoMode
                )
            }
        }
    }

    private fun showHistoryDialog() {
        val dialogView = LayoutInflater.from(this).inflate(R.layout.dialog_history, null)
        val etSearch = dialogView.findViewById<EditText>(R.id.etHistorySearch)
        val lvHistory = dialogView.findViewById<ListView>(R.id.lvHistory)
        val tvEmpty = dialogView.findViewById<TextView>(R.id.tvEmptyHistory)
        val btnClear = dialogView.findViewById<TextView>(R.id.btnClearHistory)
        val btnClose = dialogView.findViewById<ImageView>(R.id.btnCloseHistory)

        val dialog = AlertDialog.Builder(this)
            .setView(dialogView)
            .create()

        dialog.window?.setBackgroundDrawableResource(android.R.color.transparent)

        val historyList = mutableListOf<HistoryItem>()

        class HistoryAdapter : BaseAdapter() {
            override fun getCount(): Int = historyList.size
            override fun getItem(position: Int): Any = historyList[position]
            override fun getItemId(position: Int): Long = historyList[position].id

            override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
                val view = convertView ?: LayoutInflater.from(parent?.context).inflate(R.layout.item_history, parent, false)
                val item = historyList[position]

                val tvTitle = view.findViewById<TextView>(R.id.tvHistoryTitle)
                val tvUrl = view.findViewById<TextView>(R.id.tvHistoryUrl)
                val tvTime = view.findViewById<TextView>(R.id.tvHistoryTime)
                val btnDelete = view.findViewById<ImageView>(R.id.btnDeleteHistory)

                tvTitle.text = item.title
                tvUrl.text = item.url
                tvTime.text = HistoryManager.formatTime(item.timestamp)

                view.setOnClickListener {
                    loadQueryOrUrl(item.url)
                    dialog.dismiss()
                }

                btnDelete.setOnClickListener {
                    HistoryManager.deleteItem(this@MainActivity, item.id) {
                        runOnUiThread {
                            val curQuery = etSearch.text?.toString()
                            Thread {
                                val refreshed = HistoryManager.getHistory(this@MainActivity, curQuery)
                                runOnUiThread {
                                    historyList.clear()
                                    historyList.addAll(refreshed)
                                    notifyDataSetChanged()
                                    tvEmpty.visibility = if (historyList.isEmpty()) View.VISIBLE else View.GONE
                                    lvHistory.visibility = if (historyList.isEmpty()) View.GONE else View.VISIBLE
                                    btnClear.visibility = if (historyList.isEmpty()) View.GONE else View.VISIBLE
                                }
                            }.start()
                        }
                    }
                }

                return view
            }
        }

        val adapter = HistoryAdapter()
        lvHistory.adapter = adapter

        fun refreshList(query: String? = null) {
            Thread {
                val data = HistoryManager.getHistory(this, query)
                runOnUiThread {
                    historyList.clear()
                    historyList.addAll(data)
                    if (historyList.isEmpty()) {
                        tvEmpty.visibility = View.VISIBLE
                        lvHistory.visibility = View.GONE
                        btnClear.visibility = View.GONE
                    } else {
                        tvEmpty.visibility = View.GONE
                        lvHistory.visibility = View.VISIBLE
                        btnClear.visibility = View.VISIBLE
                    }
                    adapter.notifyDataSetChanged()
                }
            }.start()
        }

        refreshList()

        etSearch.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                refreshList(s?.toString())
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        btnClear.setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle("Hapus Riwayat")
                .setMessage("Apakah Anda yakin ingin menghapus semua riwayat penjelajahan?")
                .setPositiveButton("Hapus Semua") { _, _ ->
                    HistoryManager.clearAll(this) {
                        runOnUiThread {
                            refreshList()
                        }
                    }
                }
                .setNegativeButton("Batal", null)
                .show()
        }

        btnClose.setOnClickListener {
            dialog.dismiss()
        }

        dialog.show()
    }

    private fun showVideoHistoryDialog() {
        val dialogView = LayoutInflater.from(this).inflate(R.layout.dialog_video_history, null)
        val etSearch = dialogView.findViewById<EditText>(R.id.etVideoHistorySearch)
        val lvHistory = dialogView.findViewById<ListView>(R.id.lvVideoHistory)
        val tvEmpty = dialogView.findViewById<TextView>(R.id.tvEmptyVideoHistory)
        val btnClear = dialogView.findViewById<TextView>(R.id.btnClearVideoHistory)
        val btnClose = dialogView.findViewById<ImageView>(R.id.btnCloseVideoHistory)

        val dialog = AlertDialog.Builder(this)
            .setView(dialogView)
            .create()

        dialog.window?.setBackgroundDrawableResource(android.R.color.transparent)

        val videoHistoryList = mutableListOf<VideoHistoryItem>()

        class VideoHistoryAdapter : BaseAdapter() {
            override fun getCount(): Int = videoHistoryList.size
            override fun getItem(position: Int): Any = videoHistoryList[position]
            override fun getItemId(position: Int): Long = videoHistoryList[position].id

            override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
                val view = convertView ?: LayoutInflater.from(parent?.context).inflate(R.layout.item_video_history, parent, false)
                val item = videoHistoryList[position]

                val tvTitle = view.findViewById<TextView>(R.id.tvItemVideoTitle)
                val pbProgress = view.findViewById<ProgressBar>(R.id.pbItemProgress)
                val tvProgress = view.findViewById<TextView>(R.id.tvItemVideoProgress)
                val tvDate = view.findViewById<TextView>(R.id.tvItemVideoDate)
                val btnDelete = view.findViewById<ImageView>(R.id.btnItemDeleteHistory)

                tvTitle.text = item.title
                pbProgress.progress = item.progressPercent
                tvProgress.text = "${item.formattedProgress} (${item.progressPercent}%)"
                tvDate.text = item.formattedDate

                view.setOnClickListener {
                    dialog.dismiss()
                    VideoPlayerActivity.start(
                        this@MainActivity,
                        item.videoUrl,
                        item.title,
                        item.pageUrl,
                        isPrivate = isCleanIncognitoMode
                    )
                }

                btnDelete.setOnClickListener {
                    VideoHistoryManager.deleteItem(this@MainActivity, item.id)
                    videoHistoryList.removeAt(position)
                    notifyDataSetChanged()
                    if (videoHistoryList.isEmpty()) {
                        tvEmpty.visibility = View.VISIBLE
                        lvHistory.visibility = View.GONE
                        btnClear.visibility = View.GONE
                    }
                }

                return view
            }
        }

        val adapter = VideoHistoryAdapter()
        lvHistory.adapter = adapter

        fun refreshList(query: String? = null) {
            Thread {
                val data = VideoHistoryManager.getAllHistory(this)
                val filtered = if (!query.isNullOrBlank()) {
                    val q = query.trim().lowercase()
                    data.filter { it.title.lowercase().contains(q) || it.pageUrl.lowercase().contains(q) }
                } else data
                runOnUiThread {
                    videoHistoryList.clear()
                    videoHistoryList.addAll(filtered)
                    if (videoHistoryList.isEmpty()) {
                        tvEmpty.visibility = View.VISIBLE
                        lvHistory.visibility = View.GONE
                        btnClear.visibility = View.GONE
                    } else {
                        tvEmpty.visibility = View.GONE
                        lvHistory.visibility = View.VISIBLE
                        btnClear.visibility = View.VISIBLE
                    }
                    adapter.notifyDataSetChanged()
                }
            }.start()
        }

        refreshList()

        etSearch.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                refreshList(s?.toString())
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        btnClear.setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle("Hapus Semua Riwayat Video?")
                .setMessage("Semua riwayat tontonan video dan posisi tonton akan dihapus.")
                .setPositiveButton("Hapus") { _, _ ->
                    VideoHistoryManager.clearAll(this)
                    videoHistoryList.clear()
                    adapter.notifyDataSetChanged()
                    tvEmpty.visibility = View.VISIBLE
                    lvHistory.visibility = View.GONE
                    btnClear.visibility = View.GONE
                }
                .setNegativeButton("Batal", null)
                .show()
        }

        btnClose.setOnClickListener { dialog.dismiss() }

        dialog.show()
    }

    private fun isDownloadUrl(url: String): Boolean {
        if (DownloadManagerHelper.isWebAsset(url)) return false
        val clean = url.substringBefore("?").substringBefore("#").lowercase()
        val ext = clean.substringAfterLast(".", "")
        val downloadExtensions = setOf(
            "apk", "xapk", "apks", "zip", "rar", "7z", "tar", "gz", "bz2", "xz",
            "bin", "iso", "img", "exe", "dmg", "msi",
            "pdf", "docx", "xlsx", "pptx",
            "torrent"
        )
        return ext in downloadExtensions
    }

    private fun injectAdDefuserScript(webView: WebView) {
        val shieldsOn = if (ShieldsEngine.isEnabled) "true" else "false"
        val allowNewTabBool = ProfileManager.getProfilePrefs(this).getBoolean("pref_allow_open_new_tab", true)
        val allowNewTab = if (allowNewTabBool) "true" else "false"
        val universalScript = buildUniversalShieldsDocStartScript(
            allowNewTabDefault = allowNewTabBool,
            isPlayerFallback = false
        )
        val script = """
            (function() {
                window._adenix_shields_on = $shieldsOn;
                window._adenix_allow_new_tab = $allowNewTab;
                if (!window._adenix_docstart_installed) {
                    $universalScript
                } else if (window._adenix_purge_all) {
                    try { window._adenix_purge_all(); } catch(_) {}
                }
            })();
        """.trimIndent()
        webView.evaluateJavascript(script, null)
    }

    data class OmniboxSuggestion(
        val title: String,
        val url: String,
        val isSearch: Boolean = false
    )

    private val omniboxSuggestions = mutableListOf<OmniboxSuggestion>()
    private var suggestionsAdapter: BaseAdapter? = null

    private fun setupOmniboxSuggestions() {
        suggestionsAdapter = object : BaseAdapter() {
            override fun getCount(): Int = omniboxSuggestions.size
            override fun getItem(position: Int): Any = omniboxSuggestions[position]
            override fun getItemId(position: Int): Long = position.toLong()

            override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
                val view = convertView ?: LayoutInflater.from(parent?.context)
                    .inflate(R.layout.item_omnibox_suggestion, parent, false)
                val item = omniboxSuggestions[position]

                val ivIcon = view.findViewById<ImageView>(R.id.ivSuggestionIcon)
                val tvTitle = view.findViewById<TextView>(R.id.tvSuggestionTitle)
                val tvUrl = view.findViewById<TextView>(R.id.tvSuggestionUrl)

                val activeTab = TabManager.getActiveTab()
                val isPrivate = activeTab?.isPrivate ?: false

                val accentColor = if (isPrivate) {
                    ContextCompat.getColor(this@MainActivity, R.color.private_accent)
                } else {
                    ContextCompat.getColor(this@MainActivity, R.color.accent)
                }

                val titleColor = if (isPrivate) {
                    ContextCompat.getColor(this@MainActivity, R.color.private_text)
                } else {
                    ContextCompat.getColor(this@MainActivity, R.color.text_primary_dark)
                }

                tvTitle.setTextColor(titleColor)
                tvUrl.setTextColor(accentColor)
                ivIcon.setColorFilter(accentColor)

                if (item.isSearch) {
                    ivIcon.setImageResource(R.drawable.ic_search)
                    tvTitle.text = item.title
                    tvUrl.text = "Telusuri dengan Google"
                } else {
                    ivIcon.setImageResource(R.drawable.ic_history)
                    tvTitle.text = item.title
                    tvUrl.text = item.url
                }

                view.setOnClickListener {
                    loadQueryOrUrl(item.url)
                }

                view.setOnLongClickListener {
                    if (!item.isSearch) {
                        showDeleteSuggestionDialog(item)
                        true
                    } else {
                        false
                    }
                }

                return view
            }
        }

        binding.lvOmniboxSuggestions.adapter = suggestionsAdapter
        binding.lvOmniboxSuggestions.setOnItemClickListener { _, _, position, _ ->
            if (position in omniboxSuggestions.indices) {
                val item = omniboxSuggestions[position]
                loadQueryOrUrl(item.url)
            }
        }

        binding.lvOmniboxSuggestions.setOnItemLongClickListener { _, _, position, _ ->
            if (position in omniboxSuggestions.indices) {
                val item = omniboxSuggestions[position]
                if (!item.isSearch) {
                    showDeleteSuggestionDialog(item)
                    return@setOnItemLongClickListener true
                }
            }
            false
        }
    }

    private fun showDeleteSuggestionDialog(item: OmniboxSuggestion) {
        AlertDialog.Builder(this)
            .setTitle("Hapus Saran dari Riwayat?")
            .setMessage("${item.title}\n\n${item.url}")
            .setPositiveButton("Hapus") { _, _ ->
                HistoryManager.deleteByUrl(this@MainActivity, item.url) {
                    runOnUiThread {
                        Toast.makeText(this@MainActivity, "Saran berhasil dihapus dari riwayat", Toast.LENGTH_SHORT).show()
                        showOmniboxSuggestions(binding.etOmnibox.text.toString())
                    }
                }
            }
            .setNegativeButton("Batal", null)
            .show()
    }

    private fun showOmniboxSuggestions(rawQuery: String) {
        val query = rawQuery.trim()
        val activeTab = TabManager.getActiveTab()
        val isPrivate = activeTab?.isPrivate ?: false

        val bgColor = if (isPrivate) {
            ContextCompat.getColor(this, R.color.private_bg)
        } else {
            ContextCompat.getColor(this, R.color.bg_dark)
        }
        binding.suggestionsContainer.setBackgroundColor(bgColor)

        omniboxPendingRunnable?.let { omniboxDebounceHandler.removeCallbacks(it) }
        val runTask = Runnable {
            bgExecutor.execute {
                val suggestions = mutableListOf<OmniboxSuggestion>()

                // 1. Google search option if query is not empty and not direct URL
                if (query.isNotEmpty() && !query.startsWith("http://") && !query.startsWith("https://")) {
                    suggestions.add(
                        OmniboxSuggestion(
                            title = "Cari di Google: \"$query\"",
                            url = "https://www.google.com/search?q=" + Uri.encode(query),
                            isSearch = true
                        )
                    )
                }

                // 2. Matching history items (skip inside Clean Incognito so normal history stays separate)
                if (!isCleanIncognitoMode) {
                    val historyItems = HistoryManager.getHistory(this@MainActivity, if (query.isEmpty()) null else query)
                    for (h in historyItems.take(20)) {
                        suggestions.add(
                            OmniboxSuggestion(
                                title = h.title,
                                url = h.url,
                                isSearch = false
                            )
                        )
                    }
                }

                runOnUiThread {
                    if (isFinishing || isDestroyed || !binding.etOmnibox.hasFocus()) {
                        binding.suggestionsContainer.visibility = View.GONE
                        binding.cardCurrentPageAction.visibility = View.GONE
                        return@runOnUiThread
                    }
                    omniboxSuggestions.clear()
                    omniboxSuggestions.addAll(suggestions)
                    suggestionsAdapter?.notifyDataSetChanged()

                    updateCurrentPageActionCard()

                    val hasCard = binding.cardCurrentPageAction.visibility == View.VISIBLE
                    if (omniboxSuggestions.isNotEmpty() || hasCard) {
                        binding.suggestionsContainer.visibility = View.VISIBLE
                    } else {
                        binding.suggestionsContainer.visibility = View.GONE
                    }
                }
            }
        }
        omniboxPendingRunnable = runTask
        omniboxDebounceHandler.postDelayed(runTask, if (query.isEmpty()) 0L else 160L)
    }

    private fun updateCurrentPageActionCard() {
        val activeTab = TabManager.getActiveTab()
        val url = activeTab?.url ?: ""
        val isValidWebUrl = url.startsWith("http://", ignoreCase = true) || url.startsWith("https://", ignoreCase = true)

        if (isValidWebUrl && binding.etOmnibox.hasFocus()) {
            binding.cardCurrentPageAction.visibility = View.VISIBLE
            binding.tvCurrentPageTitle.text = activeTab?.title?.ifBlank { "Halaman Web" } ?: "Halaman Web"
            val displayHost = try {
                val uri = Uri.parse(url)
                uri.host ?: url
            } catch (_: Exception) { url }
            binding.tvCurrentPageUrl.text = displayHost

            if (activeTab?.favicon != null) {
                binding.ivCurrentPageFavicon.setImageBitmap(activeTab.favicon)
                binding.ivCurrentPageFavicon.imageTintList = null
            } else {
                binding.ivCurrentPageFavicon.setImageResource(R.drawable.ic_globe)
                binding.ivCurrentPageFavicon.imageTintList = android.content.res.ColorStateList.valueOf(
                    ContextCompat.getColor(this, R.color.text_secondary_dark)
                )
            }
        } else {
            binding.cardCurrentPageAction.visibility = View.GONE
        }
    }

    private fun hideOmniboxSuggestions() {
        binding.cardCurrentPageAction.visibility = View.GONE
        binding.suggestionsContainer.visibility = View.GONE
    }

    private fun showKeyboard() {
        binding.etOmnibox.post {
            val imm = getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager
            imm?.showSoftInput(binding.etOmnibox, InputMethodManager.SHOW_IMPLICIT)
        }
    }

    private fun hideKeyboard() {
        val imm = getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager
        currentFocus?.let {
            imm.hideSoftInputFromWindow(it.windowToken, 0)
        }
    }
}

