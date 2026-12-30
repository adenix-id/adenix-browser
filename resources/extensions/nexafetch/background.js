// NexaFetch — Manifest V3 Background Service Worker

const HOST_NAME = "com.nexadown.downloader";

const DEFAULT_SETTINGS = {
    autoCaptureLinks: true,
    captureExtensions: [
        "zip", "rar", "7z", "tar", "gz", "bz2", "xz", "iso",
        "exe", "msi", "dmg", "pkg", "deb", "rpm", "apk", "bin",
        "mp4", "mkv", "mov", "avi", "flv", "webm", "3gp", "mpeg",
        "mp3", "flac", "wav", "aac", "m4a", "ogg",
        "pdf", "epub", "doc", "docx", "xls", "xlsx", "sql", "srt"
    ],
    ignoredUrlPatterns: [],
    minFileSizeKB: 0,
    bypassModifier: "alt",
    showFloatingBadge: true,
    enableYouTubeSniffer: true,
    addToContextMenu: true,
    addSilently: false,
    startSilently: true,
    sendCookies: true,
    port: 41789
};

let extSettings = { ...DEFAULT_SETTINGS };

function getLoopbackBase() {
    const p = Number(extSettings.port);
    const port = (Number.isFinite(p) && p >= 1024 && p <= 65535) ? p : 41789;
    return `http://127.0.0.1:${port}`;
}

function loadExtensionSettings() {
    if (!chrome.storage || !chrome.storage.local) return;
    chrome.storage.local.get(DEFAULT_SETTINGS, (items) => {
        extSettings = { ...DEFAULT_SETTINGS, ...(items || {}) };
        registerContextMenu();
    });
}

if (chrome.storage && chrome.storage.onChanged) {
    chrome.storage.onChanged.addListener((changes, areaName) => {
        if (areaName !== "local") return;
        let menuChanged = false;
        for (const [k, v] of Object.entries(changes)) {
            extSettings[k] = v.newValue;
            if (k === "addToContextMenu") menuChanged = true;
        }
        if (menuChanged) registerContextMenu(true);
    });
}

// Function to register context menus robustly across all web contexts without duplicate-ID races
let isRegisteringMenu = false;
let menuRegistered = false;
function registerContextMenu(force = false) {
    if (!chrome.contextMenus || isRegisteringMenu) return;
    if (menuRegistered && !force && extSettings.addToContextMenu !== false) return;
    isRegisteringMenu = true;
    chrome.contextMenus.removeAll(() => {
        if (extSettings.addToContextMenu === false) {
            menuRegistered = false;
            isRegisteringMenu = false;
            return;
        }
        chrome.contextMenus.create({
            id: "nexafetch-download-item",
            title: "Download with NexaFetch",
            contexts: ["all"] // "all" covers page, link, selection, image, video, audio
        }, () => {
            menuRegistered = true;
            isRegisteringMenu = false;
            if (chrome.runtime.lastError) {
                console.warn("[NexaFetch] Context menu notice:", chrome.runtime.lastError.message);
            }
        });
    });
}

// Register on installation, startup, and direct service worker evaluation
chrome.runtime.onInstalled.addListener(() => {
    menuRegistered = false;
    loadExtensionSettings();
});

chrome.runtime.onStartup.addListener(() => {
    loadExtensionSettings();
});

// Lazy-load settings without churning context menus on every MV3 service worker wakeup
if (chrome.storage && chrome.storage.local) {
    chrome.storage.local.get(DEFAULT_SETTINGS, (items) => {
        extSettings = { ...DEFAULT_SETTINGS, ...(items || {}) };
    });
}

// Retrieve cookies matching targetUrl (including HttpOnly, CHIPS/partitioned, and optional storeId)
// without pulling unrelated subdomain cookies (e.g. accounts.google.com / mail.google.com).
async function getCookieListForUrl(targetUrl, topLevelOrigin = "", storeId = "") {
    if (!chrome.cookies || !targetUrl) return [];
    const results = [];
    const seen = new Set();

    const addList = (list) => {
        if (!Array.isArray(list)) return;
        for (const c of list) {
            if (!c || !c.name) continue;
            const key = `${c.name}|${c.domain || ''}|${c.path || ''}`;
            if (!seen.has(key)) {
                seen.add(key);
                results.push(c);
            }
        }
    };

    try {
        const baseOpts = { url: targetUrl };
        if (storeId) baseOpts.storeId = storeId;

        addList(await chrome.cookies.getAll(baseOpts));

        try {
            addList(await chrome.cookies.getAll({ ...baseOpts, partitionKey: {} }));
        } catch (_) {}

        if (topLevelOrigin) {
            try {
                addList(await chrome.cookies.getAll({ ...baseOpts, partitionKey: { topLevelSite: topLevelOrigin } }));
            } catch (_) {}
        }

        // Most specific path first (RFC 6265)
        results.sort((a, b) => (b.path || "").length - (a.path || "").length);
    } catch (e) {
        console.warn("[NexaDown] Cookie extraction warning:", e);
    }
    return results;
}

function cookieMatchesTarget(cookie, parsedTarget) {
    if (!cookie || !cookie.name || !parsedTarget) return false;
    const host = parsedTarget.hostname.toLowerCase();
    if (cookie.name.startsWith('__Host-')) {
        return (cookie.domain || '').toLowerCase() === host && (!cookie.path || cookie.path === '/');
    }
    const cDomain = (cookie.domain || '').toLowerCase();
    if (!cDomain) return false;
    const domainMatches = cDomain.startsWith('.')
        ? (host === cDomain.slice(1) || host.endsWith(cDomain))
        : (host === cDomain);
    if (!domainMatches) return false;
    const cPath = cookie.path || '/';
    const reqPath = parsedTarget.pathname || '/';
    if (cPath === '/') return true;
    return reqPath === cPath || reqPath.startsWith(cPath.endsWith('/') ? cPath : cPath + '/');
}

const MULTI_SUFFIXES = new Set([
    'go.id', 'co.id', 'ac.id', 'sch.id', 'or.id', 'my.id', 'web.id', 'net.id', 'biz.id',
    'co.uk', 'org.uk', 'ac.uk', 'gov.uk', 'com.au', 'net.au', 'org.au', 'com.br', 'co.jp', 'com.sg', 'com.my'
]);

function getEffectiveRootDomain(hostname) {
    const parts = (hostname || '').toLowerCase().split('.');
    if (parts.length >= 3) {
        const lastTwo = parts.slice(-2).join('.');
        if (MULTI_SUFFIXES.has(lastTwo)) {
            return parts.slice(-3).join('.');
        }
    }
    return parts.slice(-2).join('.');
}

function mergeCookieStrings(urlCookies, refCookies, pageCookies, targetUrl, referrerUrl) {
    const cookieMap = new Map();
    const addIfMissing = (name, val) => {
        if (name && !cookieMap.has(name)) {
            cookieMap.set(name, val || "");
        }
    };

    // 1. Authoritative cookies directly matching targetUrl take highest priority
    if (Array.isArray(urlCookies)) {
        for (const c of urlCookies) {
            if (c && c.name) addIfMissing(c.name, c.value);
        }
    }

    // 2. Fallback from referrer cookies ONLY when domain/path-compatible (never leak __Host- or unrelated Google subdomains)
    if (Array.isArray(refCookies) && refCookies.length > 0) {
        let parsedTarget = null;
        let sameRootFallback = false;
        try {
            parsedTarget = new URL(targetUrl);
            if (cookieMap.size === 0 && referrerUrl) {
                const parsedRef = new URL(referrerUrl);
                const tRoot = getEffectiveRootDomain(parsedTarget.hostname);
                const rRoot = getEffectiveRootDomain(parsedRef.hostname);
                sameRootFallback = (tRoot === rRoot);
            }
        } catch (_) {}

        for (const c of refCookies) {
            if (!c || !c.name) continue;
            if (cookieMatchesTarget(c, parsedTarget) || (sameRootFallback && !c.name.startsWith('__Host-'))) {
                addIfMissing(c.name, c.value);
            }
        }
    }

    // 3. Inline page cookies string fallback (non-overwriting)
    if (typeof pageCookies === 'string' && pageCookies.trim()) {
        for (const part of pageCookies.split(';')) {
            const idx = part.indexOf('=');
            if (idx > 0) {
                addIfMissing(part.slice(0, idx).trim(), part.slice(idx + 1).trim());
            }
        }
    }

    return Array.from(cookieMap.entries()).map(([k, v]) => `${k}=${v}`).join('; ');
}

function extractFilenameFromUrl(targetUrl) {
    if (!targetUrl) return "";
    try {
        const parsed = new URL(targetUrl);
        for (const key of ['filename', 'file', 'name', 'title', 'dl']) {
            const val = parsed.searchParams.get(key);
            if (val && val.trim().includes('.')) {
                try {
                    return decodeURIComponent(val.trim());
                } catch (_) {
                    return val.trim();
                }
            }
        }
        const pathParts = parsed.pathname.split('/');
        const last = pathParts.pop();
        if (last && last.includes('.')) {
            try {
                return decodeURIComponent(last);
            } catch (_) {
                return last;
            }
        }
    } catch (_) {}
    return "";
}

async function getBestReferrerUrl(downloadItem) {
    if (downloadItem && downloadItem.referrer && (downloadItem.referrer.startsWith("http://") || downloadItem.referrer.startsWith("https://"))) {
        return downloadItem.referrer;
    }
    try {
        if (chrome.tabs) {
            const tryResolveTab = async (tab) => {
                if (!tab) return "";
                if (tab.url && (tab.url.startsWith("http://") || tab.url.startsWith("https://"))) {
                    return tab.url;
                }
                if (typeof tab.openerTabId === 'number' && tab.openerTabId >= 0 && chrome.tabs.get) {
                    try {
                        const opener = await chrome.tabs.get(tab.openerTabId);
                        if (opener && opener.url && (opener.url.startsWith("http://") || opener.url.startsWith("https://"))) {
                            return opener.url;
                        }
                    } catch (_) {}
                }
                return "";
            };

            if (downloadItem && typeof downloadItem.tabId === 'number' && downloadItem.tabId >= 0 && chrome.tabs.get) {
                try {
                    const ref = await tryResolveTab(await chrome.tabs.get(downloadItem.tabId));
                    if (ref) return ref;
                } catch (_) {}
            }
            if (chrome.tabs.query) {
                const tabs = await chrome.tabs.query({ active: true, currentWindow: true });
                const ref = await tryResolveTab(tabs && tabs[0]);
                if (ref) return ref;
            }
        }
    } catch (_) {}
    return "";
}

async function resolveCookieStoreId(incognito) {
    if (!incognito || !chrome.cookies || !chrome.cookies.getAllCookieStores) return "";
    try {
        const stores = await chrome.cookies.getAllCookieStores();
        const incStore = stores.find(s => Array.isArray(s.tabIds) && s.id && s.id !== "0");
        if (incStore) return incStore.id;
    } catch (_) {}
    return "";
}

// Single-use / browser-session-bound export endpoints where cancelling the browser's live stream
// invalidates the one-time token and causes HTTP 403 if re-requested externally.
const BYPASS_INTERCEPT_HOSTS = [
    "contribution.usercontent.google.com"
];

// Track recent POST / non-GET requests (e.g. cPanel phpMyAdmin MySQL export.php, SSCASN CPNS form downloads)
// so we NEVER cancel a POST download and accidentally re-fetch it as GET (which downloads index.html).
const recentPostUrls = new Map();

function normalizeUrlNoHash(rawUrl) {
    try {
        const u = new URL(rawUrl);
        u.hash = "";
        return u.toString();
    } catch (_) {
        return rawUrl || "";
    }
}

function recordPostUrl(rawUrl) {
    const norm = normalizeUrlNoHash(rawUrl);
    if (!norm) return;
    const now = Date.now();
    recentPostUrls.set(norm, now);
    if (recentPostUrls.size > 150) {
        for (const [k, t] of recentPostUrls.entries()) {
            if (now - t > 60000) recentPostUrls.delete(k);
        }
    }
}

function isRecentPostUrl(rawUrl) {
    const norm = normalizeUrlNoHash(rawUrl);
    const ts = recentPostUrls.get(norm);
    if (!ts) return false;
    if (Date.now() - ts > 60000) {
        recentPostUrls.delete(norm);
        return false;
    }
    return true;
}

if (typeof chrome !== 'undefined' && chrome.webRequest && chrome.webRequest.onBeforeRequest) {
    try {
        chrome.webRequest.onBeforeRequest.addListener(
            (details) => {
                if (details && details.method && details.method.toUpperCase() !== "GET" && details.method.toUpperCase() !== "HEAD") {
                    recordPostUrl(details.url);
                }
            },
            {
                urls: ["http://*/*", "https://*/*"],
                types: ["main_frame", "sub_frame"]
            }
        );
    } catch (e) {
        console.warn("[NexaFetch] Non-blocking webRequest POST tracker notice:", e);
    }
}

function isUrlIgnored(targetUrl) {
    if (!targetUrl || !Array.isArray(extSettings.ignoredUrlPatterns) || extSettings.ignoredUrlPatterns.length === 0) {
        return false;
    }
    const lowerUrl = targetUrl.toLowerCase();
    for (const rawPat of extSettings.ignoredUrlPatterns) {
        const pat = String(rawPat || '').trim().toLowerCase();
        if (!pat) continue;
        try {
            if (pat.includes('*')) {
                const escaped = pat.replace(/[.+?^${}()|[\]\\]/g, '\\$&').replace(/\*/g, '.*');
                if (new RegExp(`^${escaped}$`, 'i').test(lowerUrl) || new RegExp(escaped, 'i').test(lowerUrl)) {
                    return true;
                }
            } else if (lowerUrl.includes(pat)) {
                return true;
            }
        } catch (_) {}
    }
    return false;
}

function shouldBypassInterception(targetUrl, downloadItem = null) {
    if (!targetUrl) return false;
    if (extSettings.autoCaptureLinks === false) return true;
    if (isUrlIgnored(targetUrl)) return true;
    if (downloadItem && downloadItem.referrer && isUrlIgnored(downloadItem.referrer)) return true;
    if (downloadItem && typeof downloadItem.fileSize === 'number' && downloadItem.fileSize > 0) {
        const minBytes = Math.max(0, Number(extSettings.minFileSizeKB || 0)) * 1024;
        if (minBytes > 0 && downloadItem.fileSize < minBytes) return true;
    }
    if (isRecentPostUrl(targetUrl)) return true;
    if (downloadItem && downloadItem.url && downloadItem.url !== targetUrl && isRecentPostUrl(downloadItem.url)) {
        return true;
    }
    try {
        const host = new URL(targetUrl).hostname.toLowerCase();
        return BYPASS_INTERCEPT_HOSTS.some(h => host === h || host.endsWith("." + h));
    } catch (_) {
        return false;
    }
}

// Track intercepted download IDs to prevent duplicate triggers
const interceptedDownloads = new Set();

async function handleInterceptedDownload(downloadItem) {
    if (!downloadItem || !downloadItem.id) return;
    if (interceptedDownloads.has(downloadItem.id)) return;

    const url = downloadItem.finalUrl || downloadItem.url;
    if (!url || (!url.startsWith("http://") && !url.startsWith("https://"))) {
        return;
    }
    if (shouldBypassInterception(url, downloadItem)) {
        console.log("[NexaFetch] Letting browser handle POST/single-use download natively:", url);
        return;
    }
    interceptedDownloads.add(downloadItem.id);

    // Keep set size bounded
    if (interceptedDownloads.size > 200) {
        const first = interceptedDownloads.values().next().value;
        interceptedDownloads.delete(first);
    }

    // Cancel browser's slow built-in download
    chrome.downloads.cancel(downloadItem.id, () => {
        if (chrome.runtime.lastError) {}
        chrome.downloads.erase({ id: downloadItem.id });
    });

    let rawFilename = extractFilenameFromUrl(url);
    if (!rawFilename && downloadItem.filename) {
        rawFilename = downloadItem.filename.split(/[/\\]/).pop();
    }
    const referrer = await getBestReferrerUrl(downloadItem);
    const storeId = await resolveCookieStoreId(Boolean(downloadItem.incognito));

    console.log("[NexaDown] Intercepted browser download:", url, rawFilename, "ref:", referrer);

    sendDownload({
        action: "add_download",
        url: url,
        filename: rawFilename,
        fileSize: (typeof downloadItem.fileSize === 'number' && downloadItem.fileSize > 0) ? downloadItem.fileSize : 0,
        mime: downloadItem.mime || "",
        referrer: referrer,
        storeId: storeId,
        userAgent: navigator.userAgent
    });
}

// In Adenix Browser (WebView2), downloads are intercepted natively via ICoreWebView2_4::add_DownloadStarting.
// Invoking chrome.downloads.cancel inside WebView2 triggers an assertion crash (STATUS_BREAKPOINT 0x80000003).
// Because DEFAULT_BROWSER_UA does not include "Adenix" or "WebView", do NOT rely on UA detection here:
// keep the extension chrome.downloads hook disabled unconditionally inside Adenix Browser.
const ENABLE_BROWSER_DOWNLOAD_HOOK = false;

// 1. Primary: onDeterminingFilename
if (ENABLE_BROWSER_DOWNLOAD_HOOK && chrome.downloads && chrome.downloads.onDeterminingFilename) {
    chrome.downloads.onDeterminingFilename.addListener((downloadItem, suggest) => {
        const url = downloadItem && (downloadItem.finalUrl || downloadItem.url);
        if (url && (url.startsWith("http://") || url.startsWith("https://")) && !shouldBypassInterception(url, downloadItem)) {
            handleInterceptedDownload(downloadItem);
            return;
        }
        try { suggest(); } catch (_) {}
    });
}

// 2. Secondary fallback: onCreated
if (ENABLE_BROWSER_DOWNLOAD_HOOK && chrome.downloads && chrome.downloads.onCreated) {
    chrome.downloads.onCreated.addListener((downloadItem) => {
        if (!downloadItem || !downloadItem.id) return;
        const url = downloadItem.finalUrl || downloadItem.url || "";
        if ((!url.startsWith("http://") && !url.startsWith("https://")) || shouldBypassInterception(url, downloadItem)) return;

        const waitMs = (chrome.downloads.onDeterminingFilename && !downloadItem.filename) ? 800 : 150;
        setTimeout(() => {
            if (interceptedDownloads.has(downloadItem.id)) return;
            if (chrome.downloads.search) {
                chrome.downloads.search({ id: downloadItem.id }, (items) => {
                    if (chrome.runtime.lastError || !items || items.length === 0) {
                        handleInterceptedDownload(downloadItem);
                        return;
                    }
                    handleInterceptedDownload(items[0]);
                });
            } else {
                handleInterceptedDownload(downloadItem);
            }
        }, waitMs);
    });
}

// Handle Context Menu clicks
chrome.contextMenus.onClicked.addListener(async (info, tab) => {
    if (info.menuItemId === "nexafetch-download-item" || info.menuItemId === "nexadown-download-item") {
        // Priority: linkUrl > srcUrl > selectionText (if valid url) > pageUrl
        let targetUrl = info.linkUrl || info.srcUrl;

        if (!targetUrl && info.selectionText) {
            const sel = info.selectionText.trim();
            if (sel.startsWith("http://") || sel.startsWith("https://")) {
                targetUrl = sel;
            }
        }

        if (!targetUrl) {
            targetUrl = info.pageUrl || (tab ? tab.url : "");
        }

        if (!targetUrl) {
            showNotification("NexaFetch Error", "No downloadable link detected.");
            return;
        }

        // Validate scheme
        if (!targetUrl.startsWith("http://") && !targetUrl.startsWith("https://")) {
            showNotification("NexaFetch Security", "Only HTTP and HTTPS URLs are permitted for download.");
            return;
        }

        console.log("[NexaDown] Enqueueing URL from context menu:", targetUrl);
        const referrerUrl = (tab && tab.url) ? tab.url : (info.pageUrl || "");

        sendDownload({
            action: "add_download",
            url: targetUrl,
            filename: extractFilenameFromUrl(targetUrl),
            referrer: referrerUrl,
            userAgent: navigator.userAgent
        });
    }
});

// De-duplication cache to prevent identical URL submissions within 3 seconds
const recentDownloadRequests = new Map();

// Primary sender: Tries Loopback HTTP first, then falls back to Native Messaging
async function sendDownload(payload) {
    if (!payload || !payload.url) return false;

    // Never send authenticated account portals, web-apps, or .onion downloads to NexaDown
    const u = payload.url.toLowerCase();
    const ref = (payload.referrer || '').toLowerCase();
    const isRestricted = (s) =>
        s.includes('.onion') ||
        s.includes('myaccount.google.com') ||
        s.includes('accounts.google.com') ||
        s.includes('mail.google.com') ||
        s.includes('contribution.usercontent.google.com') ||
        s.includes('two-step-verification') ||
        s.includes('backupcodes') ||
        s.includes('backup-codes') ||
        s.includes('login.live.com') ||
        s.includes('account.microsoft.com') ||
        s.includes('appleid.apple.com') ||
        s.includes('icloud.com') ||
        s.includes('whatsapp.com') ||
        s.includes('whatsapp.net') ||
        s.includes('web.telegram.org') ||
        s.includes('chatgpt.com') ||
        s.includes('claude.ai');
    if (isRestricted(u) || isRestricted(ref)) {
        console.log("[NexaFetch] Bypassing NexaDown for restricted/authenticated session URL:", payload.url);
        return false;
    }

    // Suppress duplicate download requests for the same URL arriving within 3000ms
    const now = Date.now();
    const lastSentTime = recentDownloadRequests.get(payload.url) || 0;
    if (now - lastSentTime < 3000) {
        console.log("[NexaFetch] Duplicate download request suppressed:", payload.url);
        return true;
    }
    recentDownloadRequests.set(payload.url, now);

    if (recentDownloadRequests.size > 100) {
        const expireTime = now - 15000;
        for (const [k, t] of recentDownloadRequests.entries()) {
            if (t < expireTime) recentDownloadRequests.delete(k);
        }
    }

    if (!payload.referrer) {
        payload.referrer = await getBestReferrerUrl(null);
    }
    if (!payload.filename) {
        payload.filename = extractFilenameFromUrl(payload.url);
    }

    let topOrigin = "";
    if (payload.referrer) {
        try { topOrigin = new URL(payload.referrer).origin; } catch (_) {}
    }

    if (extSettings.sendCookies === false) {
        delete payload.cookies;
    } else {
        // Fetch authoritative targetUrl cookies (never overwrite them with foreign subdomain cookies)
        const urlCookies = await getCookieListForUrl(payload.url, topOrigin, payload.storeId || "");
        const refCookies = payload.referrer ? await getCookieListForUrl(payload.referrer, topOrigin, payload.storeId || "") : [];
        const mergedCookies = mergeCookieStrings(urlCookies, refCookies, payload.cookies, payload.url, payload.referrer);
        if (mergedCookies) {
            payload.cookies = mergedCookies;
        }
    }
    delete payload.storeId;

    if (!payload.userAgent) {
        payload.userAgent = navigator.userAgent;
    }

    if (typeof payload.silent !== 'boolean') {
        payload.silent = !!extSettings.addSilently;
    }
    if (typeof payload.startSilent !== 'boolean') {
        payload.startSilent = !!extSettings.startSilently;
    }

    // 1. Direct HTTP to NexaDown Desktop App
    try {
        const resp = await fetch(`${getLoopbackBase()}/api/downloads`, {
            method: "POST",
            headers: { "Content-Type": "application/json" },
            body: JSON.stringify(payload)
        });

        if (resp.ok) {
            const data = await resp.json();
            if (data && data.success) {
                showNotification(
                    "Download Started",
                    `Active in NexaFetch: ${data.filename || data.taskId}`
                );
                return true;
            }
        }
    } catch (e) {
        console.log("[NexaFetch] Desktop app loopback offline, attempting native host launch.");
    }

    // 2. Native Messaging Host fallback
    return await sendToNativeHost(payload);
}

// Listen for messages from popup, options, and content script
let latestTabMedia = { media: [], pageUrl: "", pageTitle: "", updatedAt: 0 };

chrome.runtime.onMessage.addListener((request, sender, sendResponse) => {
    if (request.action === "update_tab_media") {
        latestTabMedia = {
            media: Array.isArray(request.media) ? request.media : [],
            pageUrl: request.pageUrl || (sender && sender.tab && sender.tab.url) || "",
            pageTitle: request.pageTitle || "",
            updatedAt: Date.now()
        };
        sendResponse({ ok: true });
        return false;
    }

    if (request.action === "get_latest_media") {
        sendResponse(latestTabMedia);
        return false;
    }

    if (request.action === "add_download") {
        sendDownload(request).then((ok) => {
            sendResponse({ success: !!ok, error: ok ? undefined : "NexaFetch desktop app is offline." });
        }).catch((err) => {
            sendResponse({ success: false, error: err.message });
        });
        return true;
    }

    if (request.action === "ping") {
        const port = Number(extSettings.port) || 41789;
        const loopbackPromise = fetch(`${getLoopbackBase()}/api/ping`)
            .then((res) => res.ok ? res.json() : null)
            .catch(() => null);
        const nativePromise = new Promise((resolve) => {
            try {
                chrome.runtime.sendNativeMessage(HOST_NAME, { action: "ping" }, (response) => {
                    if (chrome.runtime.lastError) {
                        resolve({ ok: false, error: chrome.runtime.lastError.message });
                    } else {
                        resolve({ ok: !!(response && response.success), response });
                    }
                });
            } catch (err) {
                resolve({ ok: false, error: err.message });
            }
        });

        Promise.all([loopbackPromise, nativePromise]).then(([desk, nat]) => {
            const desktopOnline = !!(desk && desk.success);
            const nativeOnline = !!(nat && nat.ok);
            sendResponse({
                success: desktopOnline || nativeOnline,
                desktopOnline,
                nativeOnline,
                nativeError: nat && nat.error ? nat.error : undefined,
                port,
                activeCount: desk ? (desk.activeCount || 0) : 0,
                queuedCount: desk ? (desk.queuedCount || 0) : 0,
                message: desktopOnline
                    ? "Connected to NexaFetch Desktop"
                    : (nativeOnline ? "Native Host ready" : "NexaFetch is offline")
            });
        });
        return true;
    }
});

function sendToNativeHost(payload) {
    return new Promise((resolve) => {
        chrome.runtime.sendNativeMessage(HOST_NAME, payload, (response) => {
            if (chrome.runtime.lastError) {
                const err = chrome.runtime.lastError.message;
                console.warn("[NexaDown] Native host offline or not installed:", err);
                resolve(false);
                return;
            }

            if (response && response.success) {
                showNotification(
                    "Download Added",
                    `Queued in NexaFetch: ${response.filename || response.taskId}`
                );
                resolve(true);
            } else {
                showNotification(
                    "NexaFetch Error",
                    response ? response.error : "Unknown error from host"
                );
                resolve(false);
            }
        });
    });
}

function showNotification(title, message) {
    if (chrome.notifications) {
        chrome.notifications.create({
            type: "basic",
            iconUrl: "icons/icon-48.png",
            title: title,
            message: message
        });
    } else {
        console.log(`[Notification] ${title}: ${message}`);
    }
}
