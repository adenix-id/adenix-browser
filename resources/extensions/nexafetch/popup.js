// NexaFetch — Control Center Popup Controller

const extApi = (typeof browser !== 'undefined' && browser.runtime) ? browser : chrome;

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

const statusDot = document.getElementById('status-dot');
const statusText = document.getElementById('status-text');
const statusMsg = document.getElementById('status-msg');
const urlInput = document.getElementById('url-input');
const popupForm = document.getElementById('popup-form');
const mediaListEl = document.getElementById('media-list');
const mediaCountEl = document.getElementById('media-count');
const btnDownloadAll = document.getElementById('btn-download-all');
const extVersionEl = document.getElementById('ext-version');

const toggleAutoCapture = document.getElementById('toggle-auto-capture');
const toggleFloatingBadge = document.getElementById('toggle-floating-badge');
const toggleSilentAdd = document.getElementById('toggle-silent-add');
const toggleSendCookies = document.getElementById('toggle-send-cookies');
const subBypass = document.getElementById('sub-bypass');
const subSilent = document.getElementById('sub-silent');

let currentSettings = { ...DEFAULT_SETTINGS };
let currentTabMedia = [];
let currentTabUrl = '';
let hasBrowserTabsApi = true;

try {
    const mf = extApi.runtime.getManifest();
    if (mf && mf.version && extVersionEl) {
        extVersionEl.textContent = `v${mf.version}`;
    }
} catch (_) {}

function setFeedback(text, kind = '') {
    if (!statusMsg) return;
    statusMsg.textContent = text;
    statusMsg.className = kind ? `status-msg ${kind}` : 'status-msg';
}

function loadSettings() {
    extApi.storage.local.get(DEFAULT_SETTINGS, (items) => {
        currentSettings = { ...DEFAULT_SETTINGS, ...(items || {}) };
        applySettingsToUI();
    });
}

function applySettingsToUI() {
    toggleAutoCapture.checked = !!currentSettings.autoCaptureLinks;
    toggleFloatingBadge.checked = !!currentSettings.showFloatingBadge;
    toggleSilentAdd.checked = !!currentSettings.addSilently;
    toggleSendCookies.checked = !!currentSettings.sendCookies;

    const modMap = {
        alt: "Hold Alt to bypass",
        ctrl: "Hold Ctrl to bypass",
        shift: "Hold Shift to bypass",
        none: "No bypass key"
    };
    if (subBypass) subBypass.textContent = modMap[currentSettings.bypassModifier] || "Hold Alt to bypass";
    if (subSilent) {
        subSilent.textContent = currentSettings.addSilently
            ? (currentSettings.startSilently ? "Auto-start enabled" : "Queue paused")
            : "Skip dialog prompt";
    }
}

function savePatch(patch) {
    currentSettings = { ...currentSettings, ...patch };
    applySettingsToUI();
    extApi.storage.local.set(patch, () => {
        setFeedback("Setting saved", "success");
        setTimeout(() => {
            if (statusMsg.textContent === "Setting saved") {
                setFeedback("Ready");
            }
        }, 1600);
    });
}

toggleAutoCapture.addEventListener('change', () => savePatch({ autoCaptureLinks: toggleAutoCapture.checked }));
toggleFloatingBadge.addEventListener('change', () => savePatch({ showFloatingBadge: toggleFloatingBadge.checked }));
toggleSilentAdd.addEventListener('change', () => savePatch({ addSilently: toggleSilentAdd.checked }));
toggleSendCookies.addEventListener('change', () => savePatch({ sendCookies: toggleSendCookies.checked }));

function openOptionsStudio() {
    if (!hasBrowserTabsApi) {
        window.location.href = extApi.runtime.getURL('options.html?embedded=1');
        return;
    }
    if (extApi.runtime.openOptionsPage) {
        try {
            extApi.runtime.openOptionsPage(() => {
                if (extApi.runtime.lastError) {
                    window.location.href = extApi.runtime.getURL('options.html?embedded=1');
                }
            });
            return;
        } catch (_) {}
    }
    const url = extApi.runtime.getURL('options.html');
    if (extApi.tabs && extApi.tabs.create) {
        extApi.tabs.create({ url }, () => {
            if (extApi.runtime.lastError) {
                window.location.href = extApi.runtime.getURL('options.html?embedded=1');
            }
        });
    } else {
        window.location.href = extApi.runtime.getURL('options.html?embedded=1');
    }
}

document.getElementById('btn-open-options-icon')?.addEventListener('click', openOptionsStudio);
document.getElementById('btn-more-settings')?.addEventListener('click', openOptionsStudio);
document.getElementById('btn-check-conn')?.addEventListener('click', () => {
    statusText.textContent = "Testing...";
    checkHostStatus();
});

function checkHostStatus() {
    extApi.runtime.sendMessage({ action: "ping" }, (response) => {
        if (!extApi.runtime.lastError && response && response.desktopOnline) {
            statusDot.className = "status-dot online";
            const active = Number(response.activeCount || 0);
            statusText.textContent = active > 0
                ? `Active (${active}) · :${response.port || currentSettings.port}`
                : `Connected · :${response.port || currentSettings.port}`;
            setFeedback(response.message || "Connected to NexaFetch Desktop", "success");
            return;
        }

        // Direct fallback ping (handles WebView2 extension service worker startup/CORS quirks)
        const port = Number(currentSettings.port) || 41789;
        fetch(`http://127.0.0.1:${port}/api/ping`).then((res) => res.ok ? res.json() : null).then((data) => {
            if (data && data.success) {
                statusDot.className = "status-dot online";
                const active = Number(data.activeCount || 0);
                statusText.textContent = active > 0
                    ? `Active (${active}) · :${port}`
                    : `Connected · :${port}`;
                setFeedback("Connected to NexaFetch Desktop", "success");
                return;
            }
            applyOfflineOrNativeStatus(response);
        }).catch(() => {
            applyOfflineOrNativeStatus(response);
        });
    });
}

function applyOfflineOrNativeStatus(response) {
    if (!response || !response.success) {
        statusDot.className = "status-dot offline";
        statusText.textContent = "Offline";
        const err = (response && response.error) || (extApi.runtime.lastError && extApi.runtime.lastError.message) || "Start NexaFetch.exe";
        setFeedback(err, "error");
        return;
    }
    statusDot.className = "status-dot native";
    statusText.textContent = "Native Host";
    setFeedback("Desktop idle — will auto-launch on download", "");
}

function sendDownloadUrl(url, filename = "") {
    if (!url || (!url.startsWith('http://') && !url.startsWith('https://'))) {
        setFeedback("Only HTTP/HTTPS URLs are supported.", "error");
        return;
    }
    setFeedback("Sending to NexaFetch...");
    extApi.runtime.sendMessage({
        action: "add_download",
        url: url,
        filename: filename,
        referrer: currentTabUrl
    }, (response) => {
        if (extApi.runtime.lastError || !response || !response.success) {
            const msg = (response && response.error) || (extApi.runtime.lastError && extApi.runtime.lastError.message) || "Failed to send download.";
            setFeedback(msg, "error");
        } else {
            setFeedback(currentSettings.addSilently ? "Added silently to queue!" : "Sent to NexaFetch!", "success");
            if (urlInput && urlInput.value.trim() === url) {
                urlInput.value = "";
            }
        }
    });
}

function renderTabMedia(items) {
    currentTabMedia = Array.isArray(items) ? items : [];
    mediaCountEl.textContent = String(currentTabMedia.length);
    mediaListEl.innerHTML = '';

    if (currentTabMedia.length > 1) {
        btnDownloadAll.style.display = 'inline-block';
    } else {
        btnDownloadAll.style.display = 'none';
    }

    if (currentTabMedia.length === 0) {
        const empty = document.createElement('div');
        empty.className = 'empty-media';
        empty.textContent = 'No media streams or direct files detected on this tab.';
        mediaListEl.appendChild(empty);
        return;
    }

    currentTabMedia.forEach((item) => {
        const row = document.createElement('div');
        row.className = 'media-row';

        const meta = document.createElement('div');
        meta.className = 'media-meta';

        const badge = document.createElement('span');
        const t = (item.type || 'file').toLowerCase();
        badge.className = t === 'youtube' ? 'media-type youtube' : 'media-type';
        badge.textContent = t;

        const name = document.createElement('span');
        name.className = 'media-name';
        name.textContent = item.filename || item.url;
        name.title = item.url;

        meta.appendChild(badge);
        meta.appendChild(name);

        const dlBtn = document.createElement('button');
        dlBtn.type = 'button';
        dlBtn.className = 'media-dl-btn';
        dlBtn.textContent = t === 'youtube' ? 'HD / MP3' : 'Fetch';
        dlBtn.addEventListener('click', () => {
            sendDownloadUrl(item.url, item.filename || '');
        });

        row.appendChild(meta);
        row.appendChild(dlBtn);
        mediaListEl.appendChild(row);
    });
}

btnDownloadAll?.addEventListener('click', () => {
    if (currentTabMedia.length === 0) return;
    currentTabMedia.forEach((item) => {
        sendDownloadUrl(item.url, item.filename || '');
    });
});

function loadLatestMediaFromBackground() {
    extApi.runtime.sendMessage({ action: "get_latest_media" }, (resp) => {
        if (extApi.runtime.lastError || !resp) {
            renderTabMedia([]);
            return;
        }
        if (resp.pageUrl && (resp.pageUrl.startsWith("http://") || resp.pageUrl.startsWith("https://"))) {
            currentTabUrl = resp.pageUrl;
            if (!urlInput.value && (/\.(zip|tar|gz|7z|rar|iso|exe|msi|mp4|mkv|pdf|bin|sql)$/i.test(resp.pageUrl) ||
                /^https?:\/\/([^/]+\.)?(youtube\.com\/(watch|shorts|live)|youtu\.be\/)/i.test(resp.pageUrl))) {
                urlInput.value = resp.pageUrl;
            }
        }
        renderTabMedia(Array.isArray(resp.media) ? resp.media : []);
    });
}

function inspectActiveTab() {
    if (!extApi.tabs || !extApi.tabs.query) {
        hasBrowserTabsApi = false;
        loadLatestMediaFromBackground();
        return;
    }
    extApi.tabs.query({ active: true, currentWindow: true }, (tabs) => {
        const tab = tabs && tabs[0];
        if (!tab || !tab.url) {
            hasBrowserTabsApi = false;
            loadLatestMediaFromBackground();
            return;
        }
        const u = tab.url;
        if (u.startsWith("http://") || u.startsWith("https://")) {
            currentTabUrl = u;
            if (/\.(zip|tar|gz|7z|rar|iso|exe|msi|mp4|mkv|pdf|bin|sql)$/i.test(u) ||
                /^https?:\/\/([^/]+\.)?(youtube\.com\/(watch|shorts|live)|youtu\.be\/)/i.test(u)) {
                urlInput.value = u;
            }
        } else {
            // In standalone WebView2 popups (Adenix Browser), tabs.query may return chrome-extension:// or nothing
            if (u.startsWith("chrome-extension://")) {
                hasBrowserTabsApi = false;
            }
            loadLatestMediaFromBackground();
            return;
        }

        if (typeof tab.id === 'number') {
            extApi.tabs.sendMessage(tab.id, { action: "get_page_media" }, (resp) => {
                if (extApi.runtime.lastError || !resp || !Array.isArray(resp.media)) {
                    if (/^https?:\/\/([^/]+\.)?(youtube\.com\/(watch|shorts|live)|youtu\.be\/)/i.test(u)) {
                        const cleanTitle = (tab.title || 'YouTube Video').replace(/\s*-\s*YouTube\s*$/i, '').trim();
                        renderTabMedia([{
                            url: u,
                            filename: `${cleanTitle || 'youtube_video'}.mp4`,
                            type: 'youtube'
                        }]);
                    } else {
                        loadLatestMediaFromBackground();
                    }
                    return;
                }
                renderTabMedia(resp.media);
            });
        }
    });
}

popupForm.addEventListener('submit', (e) => {
    e.preventDefault();
    const rawUrl = urlInput.value.trim();
    if (!rawUrl) return;
    sendDownloadUrl(rawUrl);
});

loadSettings();
checkHostStatus();
inspectActiveTab();
