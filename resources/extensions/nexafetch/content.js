// NexaFetch — In-Page Media & Video Sniffer Content Script (IDM & ABDM Style)

(function () {
    'use strict';

    // Check if NexaDown integration is enabled in Adenix Browser
    function isNexaDownEnabled() {
        if (typeof window !== 'undefined' && window.__ADENIX_NEXADOWN_ENABLED__ === false) {
            return false;
        }
        if (document.documentElement) {
            if (document.documentElement.dataset && document.documentElement.dataset.nexadownEnabled === 'false') {
                return false;
            }
            if (document.documentElement.getAttribute('data-nexadown-enabled') === 'false') {
                return false;
            }
            if (document.documentElement.dataset && document.documentElement.dataset.nexadownEnabled === 'true') {
                return true;
            }
            if (document.documentElement.getAttribute('data-nexadown-enabled') === 'true') {
                return true;
            }
        }
        return true;
    }

    // Prevent duplicate injections
    if (window.__nexafetch_injected) return;
    window.__nexafetch_injected = true;

    let detectedMedia = [];
    let badgeContainer = null;
    let dropdownMenu = null;
    let dismissedForSession = false;
    let lastMediaKeys = '';
    let isUpdatingDOM = false;
    let debounceTimer = null;
    let customBadgePos = null;
    let suppressNextBadgeClick = false;
    let outsideListenerBound = false;
    let snifferObserver = null;
    let snifferInterval = null;
    let spaListenersBound = false;

    const DEFAULT_EXT_LIST = [
        "zip", "rar", "7z", "tar", "gz", "bz2", "xz", "iso",
        "exe", "msi", "dmg", "pkg", "deb", "rpm", "apk", "bin",
        "mp4", "mkv", "mov", "avi", "flv", "webm", "3gp", "mpeg",
        "mp3", "flac", "wav", "aac", "m4a", "ogg",
        "pdf", "epub", "doc", "docx", "xls", "xlsx", "sql", "srt"
    ];

    let extSettings = {
        autoCaptureLinks: true,
        captureExtensions: DEFAULT_EXT_LIST,
        ignoredUrlPatterns: [],
        bypassModifier: "alt",
        showFloatingBadge: true,
        enableYouTubeSniffer: true,
        sendCookies: true
    };

    function buildExtRegex(list) {
        const clean = (Array.isArray(list) ? list : DEFAULT_EXT_LIST)
            .map((x) => String(x || '').trim().toLowerCase().replace(/[^a-z0-9]/g, ''))
            .filter(Boolean);
        const joined = clean.length > 0 ? clean.join('|') : DEFAULT_EXT_LIST.join('|');
        return new RegExp(`\\.(${joined})(\\?.*)?$`, 'i');
    }

    let dynamicExtRegex = buildExtRegex(extSettings.captureExtensions);

    function isUrlIgnoredByUser(targetUrl) {
        if (!targetUrl || !Array.isArray(extSettings.ignoredUrlPatterns) || extSettings.ignoredUrlPatterns.length === 0) {
            return false;
        }
        const lower = targetUrl.toLowerCase();
        for (const rawPat of extSettings.ignoredUrlPatterns) {
            const pat = String(rawPat || '').trim().toLowerCase();
            if (!pat) continue;
            try {
                if (pat.includes('*')) {
                    const escaped = pat.replace(/[.+?^${}()|[\]\\]/g, '\\$&').replace(/\*/g, '.*');
                    if (new RegExp(`^${escaped}$`, 'i').test(lower) || new RegExp(escaped, 'i').test(lower)) {
                        return true;
                    }
                } else if (lower.includes(pat)) {
                    return true;
                }
            } catch (_) {}
        }
        return false;
    }

    function isBypassKeyPressed(e) {
        const mod = (extSettings.bypassModifier || 'alt').toLowerCase();
        if (mod === 'alt') return !!e.altKey;
        if (mod === 'ctrl') return !!e.ctrlKey;
        if (mod === 'shift') return !!e.shiftKey;
        return false;
    }

    const extApi = (typeof browser !== 'undefined' && browser.runtime) ? browser : chrome;

    function removeBadgeDom() {
        if (badgeContainer) {
            isUpdatingDOM = true;
            badgeContainer.remove();
            badgeContainer = null;
            dropdownMenu = null;
            setTimeout(() => { isUpdatingDOM = false; }, 80);
        }
    }

    if (extApi && extApi.storage && extApi.storage.local) {
        extApi.storage.local.get(extSettings, (items) => {
            extSettings = { ...extSettings, ...(items || {}) };
            dynamicExtRegex = buildExtRegex(extSettings.captureExtensions);
            if (!extSettings.showFloatingBadge) {
                removeBadgeDom();
            } else {
                lastMediaKeys = '';
                scanMediaOnPage();
            }
        });
    }

    if (extApi && extApi.storage && extApi.storage.onChanged) {
        extApi.storage.onChanged.addListener((changes, areaName) => {
            if (areaName !== 'local') return;
            let rescan = false;
            for (const [k, v] of Object.entries(changes)) {
                extSettings[k] = v.newValue;
                if (k === 'captureExtensions') {
                    dynamicExtRegex = buildExtRegex(v.newValue);
                }
                if (k === 'showFloatingBadge' || k === 'enableYouTubeSniffer' || k === 'ignoredUrlPatterns') {
                    rescan = true;
                }
            }
            if (rescan) {
                if (!extSettings.showFloatingBadge) {
                    removeBadgeDom();
                } else {
                    lastMediaKeys = '';
                    scanMediaOnPage();
                }
            }
        });
    }

    let lastReportedMediaCount = 0;
    function notifyBackgroundMedia() {
        // Avoid waking the MV3 background service worker when a page has zero downloadable media
        if (detectedMedia.length === 0 && lastReportedMediaCount === 0) return;
        lastReportedMediaCount = detectedMedia.length;
        try {
            if (extApi && extApi.runtime && extApi.runtime.sendMessage) {
                extApi.runtime.sendMessage({
                    action: 'update_tab_media',
                    media: detectedMedia.map((m) => ({ url: m.url, filename: m.filename, type: m.type })),
                    pageUrl: window.location.href,
                    pageTitle: document.title
                }, () => { void (extApi.runtime && extApi.runtime.lastError); });
            }
        } catch (_) {}
    }

    window.addEventListener('focus', () => {
        if (!document.hidden && detectedMedia.length > 0) notifyBackgroundMedia();
    }, { passive: true });
    document.addEventListener('visibilitychange', () => {
        if (!document.hidden) {
            if (detectedMedia.length > 0) notifyBackgroundMedia();
            else if (snifferObserver && !dismissedForSession && isNexaDownEnabled()) {
                if (debounceTimer) clearTimeout(debounceTimer);
                debounceTimer = setTimeout(scanMediaOnPage, 800);
            }
        }
    }, { passive: true });

    if (extApi && extApi.runtime && extApi.runtime.onMessage) {
        extApi.runtime.onMessage.addListener((req, _sender, sendResponse) => {
            if (req && req.action === 'get_page_media') {
                scanMediaOnPage();
                sendResponse({
                    media: detectedMedia.map((m) => ({
                        url: m.url,
                        filename: m.filename,
                        type: m.type
                    })),
                    isYouTube: isYouTubeVideoPage()
                });
                return true;
            }
        });
    }

    // Listen for real-time toggle events from Adenix Browser (checks DOM attribute across Isolated World)
    window.addEventListener('adenix_nexadown_changed', (e) => {
        const enabled = (e && e.detail && typeof e.detail.enabled === 'boolean') ? e.detail.enabled : isNexaDownEnabled();
        if (!enabled) {
            dismissedForSession = true;
            detectedMedia = [];
            lastMediaKeys = '';
            if (snifferObserver) { snifferObserver.disconnect(); snifferObserver = null; }
            if (snifferInterval) { clearInterval(snifferInterval); snifferInterval = null; }
            if (badgeContainer) {
                isUpdatingDOM = true;
                badgeContainer.remove();
                badgeContainer = null;
                dropdownMenu = null;
                setTimeout(() => { isUpdatingDOM = false; }, 80);
            }
        } else {
            dismissedForSession = false;
            lastMediaKeys = '';
            initSniffer();
        }
    });

    // SVG icon: Cyan-Purple folding download arrow matching NexaFetch
    const ICON_SVG = `
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
            <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4" stroke="#22d3ee"/>
            <polyline points="7 10 12 15 17 10" stroke="#38bdf8"/>
            <line x1="12" y1="15" x2="12" y2="3" stroke="#818cf8"/>
        </svg>
    `;

    function initSniffer() {
        if (!isNexaDownEnabled() || dismissedForSession) {
            if (badgeContainer) {
                isUpdatingDOM = true;
                badgeContainer.remove();
                badgeContainer = null;
                dropdownMenu = null;
                setTimeout(() => { isUpdatingDOM = false; }, 80);
            }
            return;
        }
        if (isSensitiveSessionOrAuthUrl(window.location.href)) {
            return;
        }
        scanMediaOnPage();

        // Detect YouTube SPA navigation transitions
        if (!spaListenersBound) {
            spaListenersBound = true;
            window.addEventListener('yt-navigate-finish', () => {
                if (!isNexaDownEnabled()) return;
                dismissedForSession = false;
                lastMediaKeys = '';
                setTimeout(scanMediaOnPage, 500);
            });
            window.addEventListener('popstate', () => {
                if (!isNexaDownEnabled()) return;
                lastMediaKeys = '';
                setTimeout(scanMediaOnPage, 400);
            });
        }

        // Safe MutationObserver with debouncing, hidden-tab pause, and self-exclusion to prevent CPU/RAM spikes
        if (!snifferObserver) {
            snifferObserver = new MutationObserver((mutations) => {
                if (document.hidden || isUpdatingDOM || dismissedForSession || !isNexaDownEnabled()) return;

                let isRelevant = false;
                for (let i = 0; i < mutations.length; i++) {
                    const target = mutations[i].target;
                    if (target && target.nodeType === 1) {
                        if (target.id === 'nexafetch-sniffer-container' ||
                            (target.closest && target.closest('#nexafetch-sniffer-container'))) {
                            continue;
                        }
                    }
                    isRelevant = true;
                    break;
                }

                if (!isRelevant) return;

                if (debounceTimer) clearTimeout(debounceTimer);
                debounceTimer = setTimeout(scanMediaOnPage, 2200);
            });

            const targetNode = document.body || document.documentElement;
            if (targetNode) {
                snifferObserver.observe(targetNode, {
                    childList: true,
                    subtree: true
                });
            }
        }

        // Gentle interval (every 30s, paused while tab is hidden)
        if (!snifferInterval) {
            snifferInterval = setInterval(() => {
                if (!document.hidden && !dismissedForSession && !isUpdatingDOM && isNexaDownEnabled()) {
                    scanMediaOnPage();
                }
            }, 30000);
        }
    }

    function isYouTubeVideoPage() {
        const host = (window.location.hostname || '').toLowerCase();
        if (host !== 'youtube.com' && !host.endsWith('.youtube.com') && host !== 'youtu.be') {
            return false;
        }
        const p = (window.location.pathname || '').toLowerCase();
        return p === '/watch' || p.startsWith('/shorts/') || p.startsWith('/live/');
    }

    function getYouTubeVideoInfo() {
        const rawTitle = (
            document.querySelector('h1.ytd-watch-metadata yt-formatted-string, #title h1 yt-formatted-string, ytd-reel-video-renderer[is-active] h2')?.textContent ||
            document.title ||
            'YouTube Video'
        ).replace(/\s*-\s*YouTube\s*$/i, '').trim();
        const safeTitle = rawTitle.replace(/[\\/:*?"<>|]/g, '_').slice(0, 140) || 'youtube_video';
        const cleanUrl = (() => {
            try {
                const u = new URL(window.location.href);
                if (u.pathname === '/watch' && u.searchParams.has('v')) {
                    return `${u.origin}/watch?v=${u.searchParams.get('v')}`;
                }
                return u.origin + u.pathname;
            } catch (_) {
                return window.location.href;
            }
        })();
        const playerEl = document.querySelector('#movie_player video, ytd-player video, video');
        return {
            url: cleanUrl,
            filename: `${safeTitle}.mp4`,
            type: 'youtube',
            element: playerEl || null
        };
    }

    function scanMediaOnPage() {
        if (!isNexaDownEnabled() || dismissedForSession || isUpdatingDOM) {
            if (badgeContainer) {
                isUpdatingDOM = true;
                badgeContainer.remove();
                badgeContainer = null;
                dropdownMenu = null;
                setTimeout(() => { isUpdatingDOM = false; }, 80);
            }
            return;
        }
        if (isSensitiveSessionOrAuthUrl(window.location.href)) {
            return;
        }

        const mediaFound = new Map();

        // 0. YouTube watch/shorts/live detection (uses page URL for yt-dlp HD/MP3 download)
        if (extSettings.enableYouTubeSniffer !== false && isYouTubeVideoPage()) {
            const ytItem = getYouTubeVideoInfo();
            mediaFound.set(ytItem.url, ytItem);
        }

        // 1. Scan <video> and <audio> elements
        const videos = document.querySelectorAll('video, audio');
        videos.forEach(v => {
            let src = v.currentSrc || v.src;
            if (!src) {
                const sourceEl = v.querySelector('source[src]');
                if (sourceEl) src = sourceEl.src;
            }

            if (src && isValidMediaUrl(src)) {
                const fname = extractFilename(src, v);
                mediaFound.set(src, {
                    url: src,
                    filename: fname,
                    type: v.tagName.toLowerCase(),
                    element: v
                });
            }
        });

        // 2. Scan Gofile.io specific file details
        if (window.location.hostname.includes('gofile.io')) {
            const titleEl = document.querySelector('h1, h2, h3, [class*="filename"], [id*="filename"]');
            let gofileFilename = '';
            if (titleEl && titleEl.textContent) {
                const text = titleEl.textContent.trim();
                if (text.includes('.') && text.length > 3) {
                    gofileFilename = text;
                }
            }

            const dlButtons = document.querySelectorAll('a[href*="/download/"], button[id*="download"], a[id*="download"]');
            dlButtons.forEach(btn => {
                const href = btn.getAttribute('href');
                if (href && (href.startsWith('http') || href.startsWith('/'))) {
                    const fullUrl = href.startsWith('http') ? href : window.location.origin + href;
                    if (!mediaFound.has(fullUrl)) {
                        mediaFound.set(fullUrl, {
                            url: fullUrl,
                            filename: gofileFilename || extractFilename(fullUrl),
                            type: 'video',
                            element: btn
                        });
                    }
                }
            });
        }

        // 3. Scan direct media links on page (.mp4, .mkv, .webm, .ts, .zip, .rar, .7z)
        const mediaLinks = document.querySelectorAll('a[href*=".mp4"], a[href*=".mkv"], a[href*=".webm"], a[href*=".zip"], a[href*=".rar"], a[href*=".7z"]');
        mediaLinks.forEach(a => {
            const href = a.href;
            if (href && isValidMediaUrl(href) && !mediaFound.has(href)) {
                mediaFound.set(href, {
                    url: href,
                    filename: a.download || extractFilename(href, a),
                    type: 'file',
                    element: a
                });
            }
        });

        // Check if anything actually changed to prevent endless re-renders
        const currentKeys = Array.from(mediaFound.keys()).sort().join('|');
        if (currentKeys === lastMediaKeys) {
            return; // No change in media, keep DOM untouched
        }
        lastMediaKeys = currentKeys;
        detectedMedia = Array.from(mediaFound.values());
        notifyBackgroundMedia();

        if (detectedMedia.length === 0) {
            if (badgeContainer) {
                isUpdatingDOM = true;
                badgeContainer.remove();
                badgeContainer = null;
                dropdownMenu = null;
                setTimeout(() => { isUpdatingDOM = false; }, 80);
            }
            return;
        }

        renderOrUpdateBadge();
    }

    function isValidMediaUrl(url) {
        if (!url || typeof url !== 'string') return false;
        if (url.startsWith('blob:')) return false;
        if (!url.startsWith('http://') && !url.startsWith('https://')) return false;
        return true;
    }

    function extractFilename(url, mediaEl) {
        if (mediaEl && mediaEl.getAttribute('title')) {
            const t = mediaEl.getAttribute('title').trim();
            if (t.length > 2) return t;
        }

        if (mediaEl && mediaEl.textContent) {
            const t = mediaEl.textContent.trim();
            if (t.match(/\.(mkv|mp4|webm|avi|zip|rar|7z)$/i)) {
                return t;
            }
        }

        const heading = document.querySelector('h1, h2, .main-title, .content-title');
        if (heading && heading.textContent) {
            const text = heading.textContent.trim();
            if (text.match(/\.(mkv|mp4|webm|avi|zip|rar)$/i)) {
                return text;
            }
        }

        try {
            const u = new URL(url);
            for (const key of ['filename', 'file', 'name', 'title', 'dl']) {
                const qVal = u.searchParams.get(key);
                if (qVal && qVal.trim().includes('.')) {
                    try {
                        return decodeURIComponent(qVal.trim());
                    } catch (_) {
                        return qVal.trim();
                    }
                }
            }
            const pathParts = u.pathname.split('/');
            const last = pathParts.pop();
            if (last && last.includes('.')) {
                try {
                    return decodeURIComponent(last);
                } catch (_) {
                    return last;
                }
            }
        } catch (_) {}

        const docTitle = document.title.trim().replace(/[\\/:*?"<>|]/g, '');
        if (docTitle.match(/\.(mkv|mp4|webm|avi|zip|rar|pdf|txt)$/i)) {
            return docTitle;
        }

        if (mediaEl && mediaEl.tagName === 'VIDEO') {
            return 'video.mp4';
        }
        if (mediaEl && mediaEl.tagName === 'AUDIO') {
            return 'audio.mp3';
        }

        return 'download.bin';
    }

    function renderOrUpdateBadge() {
        if (!isNexaDownEnabled() || !extSettings.showFloatingBadge || isUrlIgnoredByUser(window.location.href) || detectedMedia.length === 0 || dismissedForSession) {
            if (badgeContainer) {
                isUpdatingDOM = true;
                badgeContainer.remove();
                badgeContainer = null;
                dropdownMenu = null;
                setTimeout(() => { isUpdatingDOM = false; }, 80);
            }
            return;
        }

        const count = detectedMedia.length;

        // If badge already exists, just update count without destroying DOM
        if (badgeContainer) {
            const countEl = badgeContainer.querySelector('.nexafetch-badge-count');
            if (countEl) {
                countEl.textContent = `( ${count} )`;
            }
            return;
        }

        // Create badge container once
        isUpdatingDOM = true;
        badgeContainer = document.createElement('div');
        badgeContainer.id = 'nexafetch-sniffer-container';

        const badge = document.createElement('div');
        badge.className = 'nexafetch-floating-badge';
        badge.id = 'nexafetch-badge-btn';
        badge.title = count > 1 ? `Click to choose from ${count} downloads` : 'Download with NexaFetch';

        const iconSpan = document.createElement('span');
        iconSpan.className = 'nexafetch-badge-icon';
        iconSpan.innerHTML = ICON_SVG;

        const textSpan = document.createElement('span');
        textSpan.className = 'nexafetch-badge-text';
        textSpan.innerHTML = `Download With NexaFetch <span class="nexafetch-badge-count">( ${count} )</span>`;

        const closeBtn = document.createElement('button');
        closeBtn.type = 'button';
        closeBtn.className = 'nexafetch-badge-close';
        closeBtn.id = 'nexafetch-badge-close-btn';
        closeBtn.title = 'Dismiss for this session';
        closeBtn.innerHTML = '&times;';

        badge.appendChild(iconSpan);
        badge.appendChild(textSpan);
        badge.appendChild(closeBtn);
        badgeContainer.appendChild(badge);

        document.body.appendChild(badgeContainer);

        // Position cleanly: on YouTube, dock fixed bottom-right so YouTube's sticky 56px top header never covers it
        const primaryElement = detectedMedia[0].element;
        positionBadge(isYouTubeVideoPage() ? null : primaryElement);
        enableBadgeDrag(badge);

        // Click handler for badge
        badge.addEventListener('click', (e) => {
            if (suppressNextBadgeClick) {
                suppressNextBadgeClick = false;
                e.preventDefault();
                e.stopPropagation();
                return;
            }
            if (e.target.closest('#nexafetch-badge-close-btn')) return;
            e.preventDefault();
            e.stopPropagation();

            if (detectedMedia.length === 1) {
                triggerDownload(detectedMedia[0]);
            } else {
                toggleDropdownMenu();
            }
        });

        // Close button handler
        closeBtn.addEventListener('click', (e) => {
            e.stopPropagation();
            e.preventDefault();
            dismissedForSession = true;
            isUpdatingDOM = true;
            if (badgeContainer) badgeContainer.remove();
            badgeContainer = null;
            dropdownMenu = null;
            setTimeout(() => { isUpdatingDOM = false; }, 80);
        });

        // Close dropdown when clicking outside (registered once)
        if (!outsideListenerBound) {
            outsideListenerBound = true;
            document.addEventListener('click', (e) => {
                if (dropdownMenu && !e.target.closest('#nexafetch-sniffer-container')) {
                    dropdownMenu.remove();
                    dropdownMenu = null;
                }
            });
        }

        setTimeout(() => { isUpdatingDOM = false; }, 100);
    }

    function enableBadgeDrag(badgeEl) {
        if (!badgeEl || !badgeContainer) return;
        let dragging = false;
        let moved = false;
        let startX = 0;
        let startY = 0;
        let origLeft = 0;
        let origTop = 0;

        badgeEl.addEventListener('pointerdown', (e) => {
            if (e.button !== 0 || e.target.closest('#nexafetch-badge-close-btn')) return;
            const rect = badgeContainer.getBoundingClientRect();
            dragging = true;
            moved = false;
            startX = e.clientX;
            startY = e.clientY;
            origLeft = rect.left;
            origTop = rect.top;
        });

        const onPointerMove = (e) => {
            if (!dragging || !badgeContainer) return;
            const dx = e.clientX - startX;
            const dy = e.clientY - startY;
            if (!moved && Math.hypot(dx, dy) < 5) return;

            moved = true;
            suppressNextBadgeClick = true;
            badgeEl.classList.add('nexafetch-dragging');

            const rect = badgeContainer.getBoundingClientRect();
            const maxLeft = Math.max(8, window.innerWidth - rect.width - 8);
            const maxTop = Math.max(8, window.innerHeight - rect.height - 8);
            const nextLeft = Math.min(maxLeft, Math.max(8, origLeft + dx));
            const nextTop = Math.min(maxTop, Math.max(8, origTop + dy));

            badgeContainer.style.position = 'fixed';
            badgeContainer.style.left = `${nextLeft}px`;
            badgeContainer.style.top = `${nextTop}px`;
            badgeContainer.style.right = 'auto';
            badgeContainer.style.bottom = 'auto';
            badgeContainer.style.transform = 'none';
            customBadgePos = { left: nextLeft, top: nextTop };

            if (dropdownMenu) {
                positionDropdownMenu();
            }
        };

        const onPointerUp = () => {
            if (!dragging) return;
            dragging = false;
            badgeEl.classList.remove('nexafetch-dragging');
            if (moved) {
                setTimeout(() => { suppressNextBadgeClick = false; }, 120);
            }
        };

        window.addEventListener('pointermove', onPointerMove);
        window.addEventListener('pointerup', onPointerUp);
        window.addEventListener('pointercancel', onPointerUp);
    }

    function positionDropdownMenu() {
        if (!badgeContainer || !dropdownMenu) return;
        const rect = badgeContainer.getBoundingClientRect();
        const spaceAbove = rect.top - 12;
        const spaceBelow = window.innerHeight - rect.bottom - 12;

        if (spaceBelow < 240 && spaceAbove > spaceBelow) {
            dropdownMenu.style.top = 'auto';
            dropdownMenu.style.bottom = 'calc(100% + 8px)';
            dropdownMenu.style.maxHeight = `${Math.max(140, Math.min(340, Math.floor(spaceAbove)))}px`;
        } else {
            dropdownMenu.style.bottom = 'auto';
            dropdownMenu.style.top = 'calc(100% + 8px)';
            dropdownMenu.style.maxHeight = `${Math.max(140, Math.min(340, Math.floor(spaceBelow)))}px`;
        }

        if (rect.left + 320 > window.innerWidth - 12) {
            dropdownMenu.style.left = 'auto';
            dropdownMenu.style.right = '0';
        } else {
            dropdownMenu.style.right = 'auto';
            dropdownMenu.style.left = '0';
        }
        dropdownMenu.style.maxWidth = `${Math.max(220, Math.min(440, window.innerWidth - 24))}px`;
    }

    function toggleDropdownMenu() {
        if (!badgeContainer) return;

        if (dropdownMenu) {
            dropdownMenu.remove();
            dropdownMenu = null;
            return;
        }

        dropdownMenu = document.createElement('div');
        dropdownMenu.className = 'nexafetch-badge-dropdown';

        // "Download All" button
        if (detectedMedia.length > 1) {
            const allBtn = document.createElement('div');
            allBtn.className = 'nexafetch-menu-download-all';
            allBtn.textContent = `⚡ Download All (${detectedMedia.length} files)`;
            allBtn.addEventListener('click', (e) => {
                e.stopPropagation();
                detectedMedia.forEach(item => triggerDownload(item));
                dropdownMenu.remove();
                dropdownMenu = null;
            });
            dropdownMenu.appendChild(allBtn);
        }

        // List each file
        detectedMedia.forEach((item, idx) => {
            const itemEl = document.createElement('div');
            itemEl.className = 'nexafetch-menu-item';

            const titleEl = document.createElement('span');
            titleEl.className = 'nexafetch-menu-title';
            titleEl.textContent = item.filename || `File #${idx + 1}`;
            titleEl.title = item.url;

            const typeEl = document.createElement('span');
            typeEl.className = 'nexafetch-menu-type';
            typeEl.textContent = item.type || 'file';

            itemEl.appendChild(titleEl);
            itemEl.appendChild(typeEl);

            itemEl.addEventListener('click', (e) => {
                e.stopPropagation();
                triggerDownload(item);
                dropdownMenu.remove();
                dropdownMenu = null;
            });

            dropdownMenu.appendChild(itemEl);
        });

        badgeContainer.appendChild(dropdownMenu);
        positionDropdownMenu();
    }

    function positionBadge(targetElement) {
        if (!badgeContainer) return;

        if (customBadgePos) {
            const rect = badgeContainer.getBoundingClientRect();
            const maxLeft = Math.max(8, window.innerWidth - Math.max(rect.width, 180) - 8);
            const maxTop = Math.max(8, window.innerHeight - Math.max(rect.height, 36) - 8);
            badgeContainer.style.position = 'fixed';
            badgeContainer.style.left = `${Math.min(maxLeft, Math.max(8, customBadgePos.left))}px`;
            badgeContainer.style.top = `${Math.min(maxTop, Math.max(8, customBadgePos.top))}px`;
            badgeContainer.style.right = 'auto';
            badgeContainer.style.bottom = 'auto';
            badgeContainer.style.transform = 'none';
            return;
        }

        if (targetElement && targetElement.getBoundingClientRect) {
            const rect = targetElement.getBoundingClientRect();
            if (rect.width > 120 && rect.height > 60) {
                const scrollX = window.scrollX || window.pageXOffset;
                const scrollY = window.scrollY || window.pageYOffset;

                const top = Math.max(10, scrollY + rect.top - 46);
                const left = scrollX + rect.left + Math.max(16, (rect.width / 2) - 130);

                badgeContainer.style.position = 'absolute';
                badgeContainer.style.top = `${top}px`;
                badgeContainer.style.left = `${left}px`;
                badgeContainer.style.right = 'auto';
                badgeContainer.style.bottom = 'auto';
                return;
            }
        }

        // Clean unobtrusive default: dock fixed bottom-right of viewport
        badgeContainer.style.position = 'fixed';
        badgeContainer.style.bottom = '24px';
        badgeContainer.style.right = '24px';
        badgeContainer.style.top = 'auto';
        badgeContainer.style.left = 'auto';
        badgeContainer.style.transform = 'none';
    }

    let lastTriggerUrl = '';
    let lastTriggerTime = 0;

    function triggerDownload(item) {
        if (!isNexaDownEnabled() || dismissedForSession) return;
        if (!item || !item.url) return;

        // Suppress duplicate triggers within 2.5 seconds
        const now = Date.now();
        if (item.url === lastTriggerUrl && (now - lastTriggerTime) < 2500) {
            return;
        }
        lastTriggerUrl = item.url;
        lastTriggerTime = now;

        const textSpan = badgeContainer ? badgeContainer.querySelector('.nexafetch-badge-text') : null;
        const badgeBtn = document.getElementById('nexafetch-badge-btn');

        if (textSpan) {
            const safeName = (item.filename || 'file').substring(0, 18);
            textSpan.textContent = `✓ Sending: ${safeName}...`;
        }
        if (badgeBtn) {
            badgeBtn.classList.add('nexafetch-success');
        }

        extApi.runtime.sendMessage({
            action: 'add_download',
            url: item.url,
            filename: item.filename,
            referrer: window.location.href,
            cookies: extSettings.sendCookies ? (document.cookie || '') : ''
        }, (resp) => {
            if ((!resp || !resp.success) && item.type !== 'youtube') {
                // Fallback to built-in browser downloader if NexaFetch desktop app is offline
                const a = document.createElement('a');
                a.href = item.url;
                a.download = item.filename || '';
                a.setAttribute('data-adenix-native-download', 'true');
                a.style.display = 'none';
                document.body.appendChild(a);
                a.click();
                setTimeout(() => a.remove(), 500);
            }
            setTimeout(() => {
                if (textSpan) {
                    textSpan.innerHTML = `Download With NexaFetch <span class="nexafetch-badge-count">( ${detectedMedia.length} )</span>`;
                }
                if (badgeBtn) {
                    badgeBtn.classList.remove('nexafetch-success');
                }
            }, 2000);
        });
    }

    function isSensitiveSessionOrAuthUrl(urlStr) {
        if (!urlStr) return false;
        const u = urlStr.toLowerCase();
        return u.includes('myaccount.google.com') ||
               u.includes('accounts.google.com') ||
               u.includes('mail.google.com') ||
               u.includes('contribution.usercontent.google.com') ||
               u.includes('two-step-verification') ||
               u.includes('backupcodes') ||
               u.includes('backup-codes') ||
               u.includes('login.live.com') ||
               u.includes('account.microsoft.com') ||
               u.includes('appleid.apple.com') ||
               u.includes('icloud.com') ||
               u.includes('whatsapp.com') ||
               u.includes('whatsapp.net') ||
               u.includes('web.telegram.org') ||
               u.includes('chatgpt.com') ||
               u.includes('claude.ai') ||
               u.includes('/oauth') ||
               u.includes('/signin') ||
               u.includes('/login') ||
               u.includes('/auth');
    }

    let lastClickUrl = '';
    let lastClickTime = 0;

    document.addEventListener('click', (e) => {
        if (document.documentElement && document.documentElement.hasAttribute('data-nexadown-enabled')) {
            // Inside Adenix Browser, C++ HandleDownloadStarting handles link downloads natively
            // (including session cookies, popup focus, and built-in fallback when offline).
            return;
        }
        if (!isNexaDownEnabled() || dismissedForSession || extSettings.autoCaptureLinks === false) {
            return; // NexaDown or auto-capture is disabled -> Let browser handle download normally
        }

        const link = e.target.closest('a');
        if (!link || !link.href) return;

        // Skip anchors explicitly created for native browser download
        if (link.hasAttribute('data-adenix-native-download')) return;

        // Never hijack JS-triggered links, form buttons, or server-side dynamic scripts (.php/.aspx/.jsp)
        // like cPanel/phpMyAdmin export.php or CPNS/SSCASN portals; browser download hooks catch them cleanly.
        if (link.hasAttribute('onclick') || link.closest('form')) return;

        const href = link.href;
        if (!href.startsWith('http://') && !href.startsWith('https://')) return;

        // Never hijack downloads from authenticated account portals, sensitive session pages, or user-ignored patterns
        if (isSensitiveSessionOrAuthUrl(window.location.href) || isSensitiveSessionOrAuthUrl(href) ||
            isUrlIgnoredByUser(window.location.href) || isUrlIgnoredByUser(href)) {
            return;
        }

        try {
            const urlObj = new URL(href);
            const downloadAttr = link.getAttribute('download') || '';
            const lowerPath = urlObj.pathname.toLowerCase();
            const isPageScript = /\.(php|html?|aspx?|jsp|cgi|do|action)$/i.test(lowerPath);
            if (isPageScript) return;

            const hasExplicitTargetExt = dynamicExtRegex.test(lowerPath);
            if (hasExplicitTargetExt || (link.hasAttribute('download') && downloadAttr.includes('.'))) {
                if (!isBypassKeyPressed(e)) {
                    e.preventDefault();
                    e.stopPropagation();

                    // Debounce duplicate clicks on the same link within 2.5 seconds
                    const now = Date.now();
                    if (href === lastClickUrl && (now - lastClickTime) < 2500) {
                        return;
                    }
                    lastClickUrl = href;
                    lastClickTime = now;

                    const fname = downloadAttr || extractFilename(href, link);

                    extApi.runtime.sendMessage({
                        action: 'add_download',
                        url: href,
                        filename: fname,
                        referrer: window.location.href,
                        cookies: extSettings.sendCookies ? (document.cookie || '') : ''
                    }, (resp) => {
                        if (!resp || !resp.success) {
                            // NexaFetch daemon offline -> fall back seamlessly to built-in browser downloader
                            const fallbackA = document.createElement('a');
                            fallbackA.href = href;
                            if (link.hasAttribute('download')) fallbackA.setAttribute('download', downloadAttr);
                            fallbackA.setAttribute('data-adenix-native-download', 'true');
                            fallbackA.style.display = 'none';
                            document.body.appendChild(fallbackA);
                            fallbackA.click();
                            setTimeout(() => fallbackA.remove(), 500);
                        }
                    });
                }
            }
        } catch (_) {}
    }, true);

    // Initialize when page is ready
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', initSniffer);
    } else {
        initSniffer();
    }
})();
